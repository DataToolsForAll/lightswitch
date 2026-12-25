// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Start-up of the tray program, in this order:
//   1. process-wide setup (DLL search, COM) and the Windows build check;
//   2. a copy started with administrator rights hands over to an ordinary one and leaves;
//   3. the diagnostic modes (--selftest, --render-flyout, --render-stats), which change nothing;
//   4. a copy that is already running gets the start (it opens its flyout) and this one leaves;
//      a copy started by "Import settings…" first waits for the old one to end, then imports;
//   5. the program runs.

#include "WinSdk.h"

#include "App.hpp"
#include "AppIds.h"
#include "InfoWindow.hpp"
#include "LimitedStart.hpp"
#include "Modal.hpp"
#include "ResourceIds.h"
#include "SelfTest.hpp"
#include "Settings.hpp"
#include "SettingsFile.hpp"
#include "ShellRun.hpp"
#include "UiText.h"
#include "WinBuild.h"
#include "Lang.hpp"
#include "LangUse.hpp"
#include "LightingSetup.hpp"
#include "SmartLightsWindow.hpp"
#include "lighting/Log.hpp"
#include "lighting/ScreenPanel.hpp"
#include "lighting/Timing.hpp"

#include <cwctype>
#include <optional>
#include <string>
#include <string_view>

#include <commctrl.h>
#include <objbase.h>
#include <tlhelp32.h>

HINSTANCE g_module = nullptr;

namespace {

/// The command line Windows passed (without the program's own name)
class CommandLine
{
public:
    explicit CommandLine(const wchar_t* text)
        : all(text ? text : L"")
    {
    }

    const std::wstring& Text() const { return all; }

    /// The switch is there as a word of its own (between spaces or quotes)
    bool Has(std::wstring_view word) const
    {
        for (size_t at = all.find(word); at != std::wstring::npos; at = all.find(word, at + 1)) {
            size_t end = at + word.size();
            bool starts_word = at == 0 || all[at - 1] == L' ' || all[at - 1] == L'"';
            bool ends_word = end == all.size() || all[end] == L' ' || all[end] == L'"';
            if (starts_word && ends_word)
                return true;
        }
        return false;
    }

    /// The text is anywhere in the command line (for switches followed directly by a path)
    bool Mentions(std::wstring_view text) const { return all.find(text) != std::wstring::npos; }

    /// Everything after the first occurrence of `text`, or nothing when it isn't there
    std::optional<std::wstring> After(std::wstring_view text) const
    {
        size_t at = all.find(text);
        if (at == std::wstring::npos)
            return std::nullopt;
        return all.substr(at + text.size());
    }

private:
    std::wstring all;
};

/// Removes leading spaces; then takes a "quoted part" or, failing that, what `plain` cuts off.
/// `rest` keeps whatever follows the part taken.
template<typename Cut>
std::wstring TakeArgument(std::wstring& rest, Cut plain)
{
    rest.erase(0, rest.find_first_not_of(L' '));
    if (!rest.empty() && rest.front() == L'"') {
        size_t close = rest.find(L'"', 1);
        std::wstring part = rest.substr(1, close == std::wstring::npos ? std::wstring::npos : close - 1);
        rest = close == std::wstring::npos ? std::wstring() : rest.substr(close + 1);
        return part;
    }
    return plain(rest);
}

/// Whether a process has administrator rights (assumed so when it can't be told)
bool ProcessIsElevated(DWORD pid)
{
    bool elevated = true;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return elevated;
    HANDLE token = nullptr;
    if (OpenProcessToken(process, TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION answer {};
        DWORD size = sizeof(answer);
        if (GetTokenInformation(token, TokenElevation, &answer, sizeof(answer), &size))
            elevated = answer.TokenIsElevated != 0;
        CloseHandle(token);
    }
    CloseHandle(process);
    return elevated;
}

/**
 * This program never runs with administrator rights ("Run as administrator", or started by a
 * program that has them). It starts itself again through the desktop shell, which runs as the
 * plain user, and leaves; only a plain start or a start at sign-in is passed on, nothing else
 * of the command line. When the shell has administrator rights too (User Account Control
 * switched off, the built-in Administrator), it starts itself with the rights taken out (see
 * LimitedStart.hpp). Where neither works it says so and leaves.
 */
int HandOverFromElevated(const CommandLine& args, bool diagnostic_mode)
{
    std::wstring exe = settings::ExePath();
    DWORD shell_pid = 0;
    if (HWND shell = GetShellWindow())
        GetWindowThreadProcessId(shell, &shell_pid);
    bool shell_is_plain = shell_pid != 0 && !ProcessIsElevated(shell_pid);
    std::wstring folder = exe.substr(0, exe.find_last_of(L'\\'));
    std::wstring plain_args = args.Has(L"--autostart") ? L"--autostart" : L"";
    switch (limited_start::Decide(limited_start::OwnRights(), args.Has(limited_start::kSwitch), shell_is_plain, diagnostic_mode)) {
    case limited_start::Way::ThroughShell:
        if (shell_run::RestartThroughDesktop(exe, plain_args, folder))
            return 0;
        break;
    case limited_start::Way::Limited:
        // (the switch goes first: what follows a diagnostic mode's own is read to the end)
        if (limited_start::Start(exe, std::wstring(limited_start::kSwitch) + L" " + (diagnostic_mode ? args.Text() : plain_args), folder))
            return 0;
        break;
    case limited_start::Way::Run:
    case limited_start::Way::Refuse:
        break;
    }
    // lang: "Run as administrator" and User Account Control as Windows calls them
    const wchar_t* text = shell_is_plain
        ? T(L"Lightswitch doesn't run with administrator rights. Start it normally, not with \"Run as administrator\".")
        : T(L"Lightswitch doesn't run with administrator rights. Start it normally, not with \"Run as administrator\". User Account "
            L"Control is off on this account, so every program gets administrator rights."); // lang: User Account Control as Windows calls it
    MessageBoxW(nullptr, text, app_ids::product, MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
    return 1;
}

/// --selftest[-full] [folder], or an executable renamed to contain "selftest"; else nothing
std::optional<int> RunSelfTestIfAsked(const CommandLine& args)
{
    std::wstring name = settings::ExePath();
    name.erase(0, name.find_last_of(L'\\') + 1);
    for (wchar_t& c : name)
        c = wchar_t(std::towlower(c));
    bool full = args.Has(L"--selftest-full");
    bool by_switch = full || args.Has(L"--selftest");
    if (!by_switch && name.find(L"selftest") == std::wstring::npos)
        return std::nullopt;

    // An explicit folder for the report, for when the log folder can't be written
    std::wstring folder;
    if (by_switch) {
        std::wstring rest = args.After(full ? L"--selftest-full" : L"--selftest").value_or(L"");
        folder = TakeArgument(rest, [](const std::wstring& r) {
            return r.empty() || r.rfind(L"--", 0) == 0 ? std::wstring() : r.substr(0, r.find(L' '));
        });
        while (folder.size() > 3 && (folder.back() == L'\\' || folder.back() == L'/'))
            folder.pop_back();
    }
    hdrlog::BeginRun(full ? "self-test (full)" : "self-test");
    return RunSelfTest(full, folder, by_switch);
}

/// Design aid: --render-flyout <folder> draws the flyout's pages into PNG files
std::optional<int> RenderFlyoutIfAsked(const CommandLine& args)
{
    std::optional<std::wstring> rest = args.After(L"--render-flyout");
    if (!rest)
        return std::nullopt;
    std::wstring folder = *rest;
    folder.erase(0, folder.find_first_not_of(L" \""));
    folder.erase(folder.find_last_not_of(L" \"\\") + 1);
    hdrlog::BeginRun("flyout render");
    return RenderFlyoutPreviews(folder);
}

/**
 * Design aid: --render-stats <file.jpg> draws one stats page (nothing is driven, no sensors).
 * Options after the file: --vertical, --tiles clock,cpu,gpu,ram,net, --fahrenheit,
 * --clock 12|24, --accent RRGGBB. The stored settings are not read.
 */
std::optional<int> RenderStatsIfAsked(const CommandLine& args)
{
    std::optional<std::wstring> after = args.After(L"--render-stats");
    if (!after)
        return std::nullopt;
    hdrlog::BeginRun("stats render");
    std::wstring rest = *after;
    std::wstring file = TakeArgument(rest, [&rest](const std::wstring& r) {
        size_t options = r.find(L" --");
        std::wstring part = r.substr(0, options);
        part.erase(part.find_last_not_of(L' ') + 1);
        rest = options == std::wstring::npos ? std::wstring() : r.substr(options);
        return part;
    });
    auto option = [&rest](std::wstring_view name) {
        size_t at = rest.find(name);
        if (at == std::wstring::npos)
            return std::wstring();
        std::wstring value = rest.substr(at + name.size());
        value.erase(0, value.find_first_not_of(L' '));
        return value.substr(0, value.find(L' '));
    };
    screen::StatsOptions look;
    if (std::wstring tiles = option(L"--tiles"); !tiles.empty())
        look.tiles = screen::StatsOptions::DecodeTiles(tiles);
    look.fahrenheit = rest.find(L"--fahrenheit") != std::wstring::npos;
    std::wstring clock = option(L"--clock");
    if (clock == L"12")
        look.clock = screen::ClockFormat::Hours12;
    else if (clock == L"24")
        look.clock = screen::ClockFormat::Hours24;
    if (std::wstring accent = option(L"--accent"); accent.size() == 6)
        look.accent = uint32_t(wcstoul(accent.c_str(), nullptr, 16));
    auto turn = rest.find(L"--vertical") != std::wstring::npos ? screen::Rotation::Upright : screen::Rotation::Right;
    return screen::Panel::RenderToFile(file, turn, look) ? 0 : 1;
}

/// Into the log: who started this process and with what token, and what the registry looks
/// like from it. (A start that finds an empty registry shows here.) No user name: the log ends
/// up in self-test reports, which people post publicly.
void LogWhoStartedUs()
{
    DWORD parent_pid = 0;
    wchar_t parent_name[MAX_PATH] = L"?";
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry {};
        entry.dwSize = sizeof(entry);
        DWORD self = GetCurrentProcessId();
        for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
            if (entry.th32ProcessID == self)
                parent_pid = entry.th32ParentProcessID;
        for (BOOL more = Process32FirstW(snapshot, &entry); more && parent_pid; more = Process32NextW(snapshot, &entry))
            if (entry.th32ProcessID == parent_pid)
                wcsncpy(parent_name, entry.szExeFile, MAX_PATH - 1);
        CloseHandle(snapshot);
    }

    DWORD session = 0, integrity = 0, virtualized = 0, app_container = 0;
    TOKEN_ELEVATION_TYPE elevation = TokenElevationTypeDefault;
    bool restricted = false;
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        DWORD size = 0;
        GetTokenInformation(token, TokenSessionId, &session, sizeof(session), &size);
        GetTokenInformation(token, TokenElevationType, &elevation, sizeof(elevation), &size);
        GetTokenInformation(token, TokenVirtualizationEnabled, &virtualized, sizeof(virtualized), &size);
        GetTokenInformation(token, TokenIsAppContainer, &app_container, sizeof(app_container), &size);
        alignas(TOKEN_MANDATORY_LABEL) BYTE label_buffer[64] = {};
        if (GetTokenInformation(token, TokenIntegrityLevel, label_buffer, sizeof(label_buffer), &size)) {
            PSID sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(label_buffer)->Label.Sid;
            integrity = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
        }
        restricted = IsTokenRestricted(token) != 0;
        CloseHandle(token);
    }
    wchar_t session_name[64] = L"?";
    GetEnvironmentVariableW(L"SESSIONNAME", session_name, 64);
    hdrlog::Write("Start: parent %ls (pid %lu); session %lu (%ls), integrity 0x%lx, elevation type %d%s%s%s", parent_name, parent_pid,
                  session, session_name, integrity, int(elevation), restricted ? ", restricted token" : "",
                  virtualized ? ", registry virtualization on" : "", app_container ? ", app container" : "");

    std::wstring lighting_key = std::wstring(app_ids::settings_key) + L"\\Lighting";
    for (HKEY root : { settings::UserHive(), HKEY_CURRENT_USER }) {
        HKEY software = nullptr;
        LSTATUS opened = RegOpenKeyExW(root, L"Software", 0, KEY_READ, &software);
        DWORD subkeys = 0;
        if (opened == ERROR_SUCCESS) {
            RegQueryInfoKeyW(software, nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
            RegCloseKey(software);
        }
        DWORD screen_mode = 0, size = sizeof(screen_mode);
        LSTATUS read = RegGetValueW(root, lighting_key.c_str(), L"ScreenMode", RRF_RT_REG_DWORD, nullptr, &screen_mode, &size);
        hdrlog::Write("Start: %s\\Software: open %ld, %lu subkeys; ScreenMode read %ld, value %lu",
                      root == HKEY_CURRENT_USER ? "HKCU" : "user hive", long(opened), subkeys, long(read), screen_mode);
    }
}

/**
 * Another copy holds the single-instance mutex. A second start is nearly always someone looking
 * for the program, so the running copy opens its flyout (a start at sign-in just leaves). True
 * when this copy should go on starting anyway: the mutex is held, but no window turns up within
 * 5 s (a copy that hangs, or something else squatting the name).
 */
bool OtherCopyAbsent(bool at_sign_in)
{
    HWND other = FindWindowW(app_ids::window_class, nullptr);
    // A copy that has only just started may not have its window yet
    for (int tries = 0; tries < 50 && !other; tries++) {
        Sleep(100);
        other = FindWindowW(app_ids::window_class, nullptr);
    }
    if (!other) {
        hdrlog::Write("Single instance: the mutex is held but no window turned up in 5 s; starting anyway");
        return true;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(other, &pid);
    hdrlog::Write("Already running (pid %lu): %s", pid, at_sign_in ? "leaving (started at sign-in)" : "opening its flyout and leaving");
    if (!at_sign_in) {
        AllowSetForegroundWindow(pid);
        PostMessageW(other, RegisterWindowMessageW(app_ids::show_flyout_message), 0, 0);
    }
    return false;
}

/// --import-settings <pid> "<file>": started by "Import settings…" in the copy with that process id
struct SettingsImport
{
    DWORD old_copy = 0;
    std::wstring file;
};

std::optional<SettingsImport> SettingsImportAsked(const CommandLine& args)
{
    std::optional<std::wstring> rest = args.After(L"--import-settings ");
    if (!rest)
        return std::nullopt;
    SettingsImport asked;
    wchar_t* end = nullptr;
    asked.old_copy = DWORD(wcstoul(rest->c_str(), &end, 10));
    std::wstring after = end ? std::wstring(end) : std::wstring();
    asked.file = TakeArgument(after, [](const std::wstring& r) { return r; });
    if (asked.file.empty())
        return std::nullopt;
    return asked;
}

/// The command line for the log: the path of a settings file left out (it holds the user's
/// name, and the log ends up in public issues)
std::wstring LoggedCommandLine(const CommandLine& args)
{
    std::wstring text = args.Text();
    size_t at = text.find(L"--import-settings");
    return at == std::wstring::npos ? text : text.substr(0, at) + L"--import-settings <file>";
}

/// --updated <pid>: started by a portable copy that has just replaced its files with this version's
/// (UpdateWindow.cpp); that copy is quitting. 0 when it wasn't.
DWORD UpdatedCopyAsked(const CommandLine& args)
{
    std::optional<std::wstring> rest = args.After(L"--updated ");
    return rest ? DWORD(wcstoul(rest->c_str(), nullptr, 10)) : 0;
}

/// COM for the UI thread, released when start-up returns
struct ComApartment
{
    // A single-threaded apartment: the shell, file pickers, task dialogs and WIC all need one
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~ComApartment()
    {
        if (SUCCEEDED(result))
            CoUninitialize();
    }
};

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command_line, int)
{
    g_module = instance;
    /* No DLL is ever loaded from the current folder, nor by its bare name from beside the program: a portable
     * copy may lie among other downloads, and parts of Windows (its picture codecs, for one) are looked for there
     * first. This also goes for what such parts load themselves. Our own calls name the place each time. */
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS);
    SetDllDirectoryW(L"");
    // DPI awareness (per monitor, version 2 where Windows has it) is declared in the manifest
    ComApartment com;
    CommandLine args(command_line);

    if (!winbuild::AtLeast(winbuild::Minimum)) {
        lang::Init();
        MessageBoxW(nullptr, ui_text::Get(TXT_WINDOWS_TOO_OLD).c_str(), ui_text::Get(TXT_PRODUCT).c_str(), MB_OK | MB_ICONERROR);
        return 1;
    }

    // The one feature that needs administrator rights lives in lsw-sensors.exe; this never has them
    if (limited_start::HasAdministratorRights(limited_start::OwnRights())) {
        bool diagnostic = args.Has(L"--selftest") || args.Has(L"--selftest-full") || args.Mentions(L"--render-flyout")
            || args.Mentions(L"--render-stats");
        lang::Init();
        return HandOverFromElevated(args, diagnostic);
    }

    // Diagnostic modes: a report or pictures, then leave; they change nothing
    if (std::optional<int> done = RunSelfTestIfAsked(args))
        return *done;
    if (std::optional<int> done = RenderFlyoutIfAsked(args))
        return *done;
    if (std::optional<int> done = RenderStatsIfAsked(args))
        return *done;

    bool at_sign_in = args.Has(L"--autostart");
    hdrlog::Write("%ls " VERSION_STR " launched, command line \"%ls\"", app_ids::product, LoggedCommandLine(args).c_str());
    LogWhoStartedUs();
    // (not for the diagnostic modes: a report is read by whoever helps)
    lang::Init();

    /* A restart after "Import settings…": the old copy is quitting, and it is let finish first.
     * Until its process has ended it may still store its own state (it hands the lights back as
     * it goes), so the file is written only after that, and before anything here reads it. */
    std::optional<SettingsImport> settings_import = SettingsImportAsked(args);
    settings_file::say = [](HWND owner, const std::wstring& caption, const std::wstring& text, bool question) {
        using Buttons = std::vector<info_window::Page::Button>;
        const int no = question ? IDCANCEL : IDOK; // (Enter and Escape change nothing)
        return info_window::Ask(owner, caption, text,
                                question ? Buttons { { IDOK, T(L"&Replace settings") }, { IDCANCEL, T(L"Cancel") } } // lang: a button
                                         : Buttons { { IDOK, T(L"Close") } },
                                no, no)
            == IDOK;
    };
    if (settings_import)
        settings_file::WaitForOldCopy(settings_import->old_copy);
    // The same after a portable copy's update: it hands the devices back first
    else if (DWORD old_copy = UpdatedCopyAsked(args))
        settings_file::WaitForOldCopy(old_copy);

    // Before anything that reads settings or touches a device: is a copy running already?
    HANDLE one_copy = CreateMutexW(nullptr, TRUE, app_ids::instance_mutex);
    bool other_copy = one_copy && GetLastError() == ERROR_ALREADY_EXISTS;
    if (other_copy && !OtherCopyAbsent(at_sign_in)) {
        if (settings_import)
            settings_file::ImportNotDone();
        CloseHandle(one_copy);
        return 0;
    }
    // From here on this copy is the tray program; its lines above carry its process id
    hdrlog::BeginTray();
    if (!other_copy)
        settings_file::FinishImport();
    if (settings_import) {
        // A copy that holds the mutex but shows no window may still be writing: nothing goes in then
        if (other_copy)
            settings_file::ImportNotDone();
        else
            settings_file::ImportAtStart(settings_import->file);
        lang::Init(); // (the file may have brought another)
    }

    // Before any device thread starts: they pace their USB traffic with millisecond pauses
    timing::Init();
    INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&controls);

    int exit_code = 2;
    modal::SetDialogKeys([](HWND w) { return lighting_setup::TakesDialogKeys(w) || smart_lights_window::TakesDialogKeys(w); });
    if (app::CreateMainWindow()) {
        MSG msg {};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            // Lighting setup's windows have no loop of their own: their keys go as in a dialog
            if (modal::DialogKey(msg))
                continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        exit_code = int(msg.wParam);
    }

    if (one_copy) {
        ReleaseMutex(one_copy);
        CloseHandle(one_copy);
    }
    return exit_code;
}
