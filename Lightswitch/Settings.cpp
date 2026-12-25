// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Settings.hpp"
#include "SignInEntry.hpp"

#include "WinSdk.h"

#include "AppIds.h"
#include "FanSettings.h"
#include "LangFile.hpp"
#include "MemorySensors.h"
#include "MicMute.hpp"
#include "PathTrust.h"
#include "lighting/Log.hpp"

#include <algorithm>

#include <aclapi.h>
#include <sddl.h>

#include <string>
#include <vector>

static const wchar_t* const kSettingsKey = app_ids::settings_key;
static const wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
/// Where Task Manager and Settings > Apps > Startup mark a Run entry as switched off
static const wchar_t kStartupApprovedPath[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
static const wchar_t* const kRunValueName = app_ids::run_value;
/// What autostart passes, so a start at sign-in never asks for anything or opens the flyout
static const wchar_t kSignInArgument[] = L"--autostart";

static DWORD ReadDword(const wchar_t* name, DWORD default_value)
{
    DWORD value = 0;
    DWORD size = sizeof(value);
    if (RegGetValueW(settings::UserHive(), kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size)
        != ERROR_SUCCESS)
        return default_value;
    return value;
}

static void WriteDword(const wchar_t* name, DWORD value)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(settings::UserHive(), kSettingsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr)
        != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
}

/// Full, long form of a path, for comparing
static std::wstring Normalized(const std::wstring& path)
{
    if (path.empty())
        return {};
    std::vector<wchar_t> full(MAX_PATH * 2);
    DWORD n = GetFullPathNameW(path.c_str(), DWORD(full.size()), full.data(), nullptr);
    if (n >= full.size()) {
        full.resize(n + 1);
        n = GetFullPathNameW(path.c_str(), DWORD(full.size()), full.data(), nullptr);
    }
    if (!n || n >= full.size())
        return path;
    std::wstring result(full.data(), n);
    std::vector<wchar_t> long_path(MAX_PATH * 2);
    n = GetLongPathNameW(result.c_str(), long_path.data(), DWORD(long_path.size()));
    if (n && n < long_path.size())
        result.assign(long_path.data(), n);
    return result;
}

static bool SamePath(const std::wstring& a, const std::wstring& b)
{
    return !a.empty() && !b.empty() && _wcsicmp(Normalized(a).c_str(), Normalized(b).c_str()) == 0;
}

static bool FileExists(const std::wstring& path)
{
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static std::wstring DirectoryOf(const std::wstring& path)
{
    auto slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

/// The program a command line starts: the quoted first part, or everything before " --"
static std::wstring ProgramOf(const std::wstring& command)
{
    if (command.size() >= 2 && command.front() == L'"') {
        auto end = command.find(L'"', 1);
        return command.substr(1, end == std::wstring::npos ? std::wstring::npos : end - 1);
    }
    auto args = command.find(L" --");
    return command.substr(0, args);
}

namespace settings {
bool GetLinkDisplays()
{
    return ReadDword(L"LinkDisplays", 0) != 0;
}

void SetLinkDisplays(bool link)
{
    WriteDword(L"LinkDisplays", link ? 1 : 0);
}

bool GetBacklightInHdr()
{
    return ReadDword(L"BacklightInHdr", 0) != 0;
}

void SetBacklightInHdr(bool on)
{
    WriteDword(L"BacklightInHdr", on ? 1 : 0);
}

bool GetAutoDark()
{
    return ReadDword(L"AutoDark", 1) != 0;
}

void SetAutoDark(bool on)
{
    // (from now on the two are apart: this one doesn't change the other)
    SetMonitorDark(GetMonitorDark());
    WriteDword(L"AutoDark", on ? 1 : 0);
}

bool GetMonitorDark()
{
    return ReadDword(L"AutoDarkMonitors", GetAutoDark() ? 1 : 0) != 0;
}

void SetMonitorDark(bool on)
{
    WriteDword(L"AutoDarkMonitors", on ? 1 : 0);
}

bool GetAudioTray()
{
    return ReadDword(L"AudioTray", 0) != 0;
}

void SetAudioTray(bool on)
{
    WriteDword(L"AudioTray", on ? 1 : 0);
}

bool GetAudioRemember()
{
    return ReadDword(L"AudioRemember", 1) != 0;
}

void SetAudioRemember(bool on)
{
    WriteDword(L"AudioRemember", on ? 1 : 0);
}

int GetMicMuteLight()
{
    constexpr int keyboard = 7; // (lighting::Group::Keyboard + 1)
    DWORD v = ReadDword(L"MicMuteLight", 0xFFFFFFFF), key = ReadDword(L"HotkeyMicMute", 0);
    unsigned stored = v;
    return mic_mute::LightChoice(v == 0xFFFFFFFF ? nullptr : &stored, key != 0, keyboard, mic_light_everything);
}

std::string GetLanguage()
{
    wchar_t text[16] = {};
    DWORD size = sizeof(text);
    if (RegGetValueW(UserHive(), kSettingsKey, L"Language", RRF_RT_REG_SZ, nullptr, text, &size) != ERROR_SUCCESS)
        return {};
    std::string code;
    for (const wchar_t* c = text; *c; c++)
        code += *c < 0x80 ? char(*c) : '?';
    return lang_file::ValidCode(code) ? lang_file::UsualCode(code) : std::string();
}

void SetLanguage(const std::string& code)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(UserHive(), kSettingsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    std::wstring text(code.begin(), code.end());
    if (text.empty())
        RegDeleteValueW(key, L"Language");
    else
        RegSetValueExW(key, L"Language", 0, REG_SZ, reinterpret_cast<const BYTE*>(text.c_str()), DWORD((text.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
}

void SetMicMuteLight(int value)
{
    WriteDword(L"MicMuteLight", DWORD(std::clamp(value, 0, mic_light_everything)));
}

static const wchar_t* AudioChoicesName(int flow, int role)
{
    static const wchar_t* const names[2][2] = { { L"AudioChosenOutput", L"AudioChosenOutputCalls" },
                                                { L"AudioChosenInput", L"AudioChosenInputCalls" } };
    return names[flow ? 1 : 0][role ? 1 : 0];
}

/// A REG_MULTI_SZ value's texts (at most `most`); empty when there is none
static std::vector<std::wstring> ReadList(const wchar_t* name, size_t most, const wchar_t* in = kSettingsKey)
{
    DWORD bytes = 0;
    if (RegGetValueW(UserHive(), in, name, RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS
        || bytes > 64 * 1024)
        return {};
    // (two terminators more than asked for: a value written without its own still ends)
    std::vector<wchar_t> text(bytes / sizeof(wchar_t) + 2, L'\0');
    bytes = DWORD((text.size() - 2) * sizeof(wchar_t));
    if (RegGetValueW(UserHive(), in, name, RRF_RT_REG_MULTI_SZ, nullptr, text.data(), &bytes) != ERROR_SUCCESS)
        return {};
    std::vector<std::wstring> texts;
    for (const wchar_t* at = text.data(); *at && texts.size() < most; at += wcslen(at) + 1)
        texts.emplace_back(at);
    return texts;
}

static void WriteList(const wchar_t* name, const std::vector<std::wstring>& texts, const wchar_t* in = kSettingsKey)
{
    std::wstring data;
    for (const auto& t : texts)
        if (!t.empty())
            data += t + L'\0';
    data += L'\0';
    HKEY key = nullptr;
    if (RegCreateKeyExW(UserHive(), in, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, name, 0, REG_MULTI_SZ, reinterpret_cast<const BYTE*>(data.c_str()), DWORD(data.size() * sizeof(wchar_t)));
    RegCloseKey(key);
}

std::vector<std::wstring> GetSceneHotkeys()
{
    return ReadList(L"SceneHotkeys", 32);
}

void SetSceneHotkeys(const std::vector<std::wstring>& texts)
{
    WriteList(L"SceneHotkeys", texts);
}

std::vector<std::wstring> GetAudioChoices(int flow, int role)
{
    return ReadList(AudioChoicesName(flow, role), 16);
}

void SetAudioChoices(int flow, int role, const std::vector<std::wstring>& ids)
{
    WriteList(AudioChoicesName(flow, role), ids);
}

std::vector<std::pair<std::wstring, int>> GetAudioVolumes()
{
    std::vector<std::pair<std::wstring, int>> volumes;
    for (const auto& line : ReadList(L"AudioVolumes", 32)) {
        size_t tab = line.rfind(L'\t');
        if (tab == std::wstring::npos || tab == 0)
            continue;
        int percent = _wtoi(line.c_str() + tab + 1);
        if (percent >= 0 && percent <= 100)
            volumes.emplace_back(line.substr(0, tab), percent);
    }
    return volumes;
}

void SetAudioVolumes(const std::vector<std::pair<std::wstring, int>>& volumes)
{
    std::vector<std::wstring> lines;
    for (const auto& [id, percent] : volumes)
        lines.push_back(id + L'\t' + std::to_wstring(percent));
    WriteList(L"AudioVolumes", lines);
}

/// Each line of AudioPicked starts with one of these and a tab
static const wchar_t* const kPickedRoles[2][2] = { { L"output", L"output calls" }, { L"input", L"input calls" } };

bool GetAudioPicked(std::wstring (&picked)[2][2])
{
    if (RegGetValueW(UserHive(), kSettingsKey, L"AudioPicked", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
        return false;
    for (const auto& line : ReadList(L"AudioPicked", 4)) {
        size_t tab = line.find(L'\t');
        if (tab == std::wstring::npos)
            continue;
        for (int f = 0; f < 2; ++f)
            for (int r = 0; r < 2; ++r)
                if (line.compare(0, tab, kPickedRoles[f][r]) == 0)
                    picked[f][r] = line.substr(tab + 1);
    }
    return true;
}

void SetAudioPicked(const std::wstring (&picked)[2][2])
{
    std::vector<std::wstring> lines;
    for (int f = 0; f < 2; ++f)
        for (int r = 0; r < 2; ++r)
            if (!picked[f][r].empty())
                lines.push_back(std::wstring(kPickedRoles[f][r]) + L'\t' + picked[f][r]);
    WriteList(L"AudioPicked", lines);
}

unsigned GetAudioFolded()
{
    return ReadDword(L"AudioFolded", 0) & 7u;
}

void SetAudioFolded(unsigned sections)
{
    WriteDword(L"AudioFolded", sections & 7u);
}

bool GetLightingTray()
{
    return ReadDword(L"LightingTray", 0) != 0;
}

void SetLightingTray(bool on)
{
    WriteDword(L"LightingTray", on ? 1 : 0);
}

bool GetGuideShown()
{
    return ReadDword(L"GuideShown", 0) != 0;
}

void SetGuideShown()
{
    WriteDword(L"GuideShown", 1);
}

/// (a note, not a setting: in the key that export and import leave out, in every version that has it)
static const std::wstring kNotesKey = std::wstring(kSettingsKey) + L"\\Brightness";

bool GetHdrOwed()
{
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(UserHive(), kNotesKey.c_str(), L"HdrOwed", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS
        && value != 0;
}

void SetHdrOwed(bool owed)
{
    if (!owed) {
        RegDeleteKeyValueW(UserHive(), kNotesKey.c_str(), L"HdrOwed");
        return;
    }
    DWORD value = 1;
    RegSetKeyValueW(UserHive(), kNotesKey.c_str(), L"HdrOwed", REG_DWORD, &value, sizeof(value));
}

bool GetMonitorSwitch()
{
    return ReadDword(L"ExperimentalMonitors", 0) != 0;
}

void SetMonitorSwitch(bool on)
{
    WriteDword(L"ExperimentalMonitors", on ? 1 : 0);
}

bool GetMonitorsUnasked()
{
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(UserHive(), kNotesKey.c_str(), L"MonitorsUnasked", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS && value;
}

void SetMonitorsUnasked(bool on)
{
    const DWORD value = on ? 1 : 0;
    RegSetKeyValueW(UserHive(), kNotesKey.c_str(), L"MonitorsUnasked", REG_DWORD, &value, sizeof(value));
}

bool GetMonitorsLeftOff()
{
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(UserHive(), kNotesKey.c_str(), L"MonitorsLeftOff", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS && value;
}

void SetMonitorsLeftOff(bool off)
{
    const DWORD value = 1;
    if (off)
        RegSetKeyValueW(UserHive(), kNotesKey.c_str(), L"MonitorsLeftOff", REG_DWORD, &value, sizeof(value));
    else
        RegDeleteKeyValueW(UserHive(), kNotesKey.c_str(), L"MonitorsLeftOff");
}

bool GetTellVersions()
{
    return ReadDword(L"UpdateTell", 0) != 0;
}

void SetTellVersions(bool on)
{
    WriteDword(L"UpdateTell", on ? 1 : 0);
}

/// A short REG_SZ value; empty when there is none
static std::wstring ReadShortText(const wchar_t* in, const wchar_t* name)
{
    wchar_t text[64] = {};
    DWORD bytes = sizeof(text);
    return RegGetValueW(UserHive(), in, name, RRF_RT_REG_SZ, nullptr, text, &bytes) == ERROR_SUCCESS ? std::wstring(text) : std::wstring();
}

static void WriteShortText(const wchar_t* in, const wchar_t* name, const std::wstring& text)
{
    if (text.empty())
        RegDeleteKeyValueW(UserHive(), in, name);
    else
        RegSetKeyValueW(UserHive(), in, name, REG_SZ, text.c_str(), DWORD((text.size() + 1) * sizeof(wchar_t)));
}

std::wstring GetSkippedVersion()
{
    return ReadShortText(kSettingsKey, L"UpdateSkipped");
}

void SetSkippedVersion(const std::wstring& version)
{
    WriteShortText(kSettingsKey, L"UpdateSkipped", version);
}

static const wchar_t* VersionNoteName(VersionNote note)
{
    switch (note) {
    case VersionNote::Found:
        return L"UpdateFound";
    case VersionNote::Told:
        return L"UpdateTold";
    case VersionNote::Looked:
        return L"UpdateLooked";
    case VersionNote::Running:
        break;
    }
    return L"UpdateRunning";
}

std::wstring GetVersionNote(VersionNote note)
{
    return ReadShortText(kNotesKey.c_str(), VersionNoteName(note));
}

void SetVersionNote(VersionNote note, const std::wstring& text)
{
    WriteShortText(kNotesKey.c_str(), VersionNoteName(note), text);
}

bool GetAudioThere(std::vector<std::wstring>& ids)
{
    if (RegGetValueW(UserHive(), kNotesKey.c_str(), L"AudioThere", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
        return false;
    ids = ReadList(L"AudioThere", 32, kNotesKey.c_str());
    return true;
}

void SetAudioThere(const std::vector<std::wstring>& ids)
{
    WriteList(L"AudioThere", ids, kNotesKey.c_str());
}

std::vector<std::wstring> GetMicsMuted()
{
    return ReadList(L"MicsMuted", 64, kNotesKey.c_str());
}

void SetMicsMuted(const std::vector<std::wstring>& ids)
{
    if (ids.empty())
        RegDeleteKeyValueW(UserHive(), kNotesKey.c_str(), L"MicsMuted");
    else
        WriteList(L"MicsMuted", ids, kNotesKey.c_str());
}

std::wstring ExePath()
{
    std::wstring path(MAX_PATH, 0);
    for (;;) {
        DWORD len = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (len == 0)
            return {};
        if (len < path.size()) {
            path.resize(len);
            break;
        }
        path.resize(path.size() * 2);
    }
    return path;
}

std::wstring SensorHelperPath()
{
    std::wstring exe = ExePath();
    return DirectoryOf(exe) + L"\\" + memsensors::helper_exe;
}

SensorHelper SensorHelperAvailability(std::wstring* problem, std::wstring* checked_path)
{
    std::wstring helper = SensorHelperPath();
    if (!FileExists(helper))
        return SensorHelper::Missing;
    // Its rights come from a UAC prompt for this very file: it must be one only administrators
    // can change (decided from the permissions, not from the path; see PathTrust.h)
    pathtrust::Result trust = pathtrust::CheckFile(helper);
    if (!trust.ok || trust.final_path.empty()) {
        if (problem)
            *problem = trust.problem;
        return SensorHelper::Untrusted;
    }
    /* The check follows links to the real file and judges that, so the caller must start that
     * final path: this program may have been started through a junction its user owns, and the
     * path built from it (SensorHelperPath) could be pointed elsewhere between the check and the
     * UAC prompt. The final path has no link on the way and only administrators can change it. */
    if (checked_path)
        *checked_path = trust.final_path;
    return SensorHelper::Available;
}

/// The boundary of the helper's private namespace: its name and the SYSTEM SID, as the helper builds it
static HANDLE SensorBoundary()
{
    BYTE sid[SECURITY_MAX_SID_SIZE];
    DWORD sid_size = sizeof(sid);
    if (!CreateWellKnownSid(WinLocalSystemSid, nullptr, sid, &sid_size))
        return nullptr;
    HANDLE boundary = CreateBoundaryDescriptorW(memsensors::boundary_name, 0);
    if (boundary && !AddSIDToBoundaryDescriptor(&boundary, sid)) {
        DeleteBoundaryDescriptor(boundary);
        return nullptr;
    }
    return boundary;
}

HANDLE OpenSensorSection(DWORD access)
{
    /* Only SYSTEM can create a namespace with this boundary, so whatever opens here was made by
     * the helper (the reader still checks the section's owner and every field). The namespace is
     * needed only to look the name up: it is closed again at once, so this program never keeps
     * an ended helper's namespace around. */
    HANDLE boundary = SensorBoundary();
    if (!boundary)
        return nullptr;
    HANDLE ns = OpenPrivateNamespaceW(boundary, memsensors::namespace_prefix);
    DeleteBoundaryDescriptor(boundary);
    if (!ns)
        return nullptr; // the helper isn't running (not installed, or not started yet)
    HANDLE section = OpenFileMappingW(access, FALSE, memsensors::section_name);
    ClosePrivateNamespace(ns, 0);
    return section;
}

memsensors::PortReading ReadScreenPort(bool& running)
{
    running = false;
    memsensors::PortReading r;
    HANDLE section = OpenSensorSection(FILE_MAP_READ | READ_CONTROL);
    if (!section)
        return r;
    // Made by SYSTEM or Administrators only, as the stats page's reader checks too
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    bool trusted = GetSecurityInfo(section, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &sd)
            == ERROR_SUCCESS
        && owner && IsValidSid(owner) && (IsWellKnownSid(owner, WinLocalSystemSid) || IsWellKnownSid(owner, WinBuiltinAdministratorsSid));
    if (sd)
        LocalFree(sd);
    if (!trusted) {
        CloseHandle(section);
        return r;
    }
    running = true;
    // An older helper's section is smaller than the whole of it and can't be mapped this big
    const auto* view = static_cast<const uint8_t*>(MapViewOfFile(section, FILE_MAP_READ, 0, 0, sizeof(memsensors::FullSection)));
    CloseHandle(section);
    if (!view)
        return r;
    MEMORY_BASIC_INFORMATION mbi {};
    if (VirtualQuery(view, &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))
        && mbi.RegionSize >= sizeof(memsensors::FullSection)) {
        // A consistent copy: the helper makes the sequence odd while it writes
        for (int attempt = 0; attempt < 4; attempt++) {
            memsensors::FullSection s {};
            uint32_t before = 0, after = 0;
            memcpy(&before, view + offsetof(memsensors::Block, sequence), 4);
            MemoryBarrier();
            memcpy(&s, view, sizeof(s));
            MemoryBarrier();
            memcpy(&after, view + offsetof(memsensors::Block, sequence), 4);
            if (before == after && !(before & 1)) {
                r = memsensors::ValidatePort(s, GetTickCount64());
                break;
            }
            Sleep(1);
        }
    }
    UnmapViewOfFile(view);
    return r;
}

bool MemorySensorsInstalled()
{
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(HKEY_LOCAL_MACHINE, app_ids::machine_key, memsensors::machine_value, RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY,
                        nullptr, &value, &size)
        == ERROR_SUCCESS
        && value == 1;
}

FanControl GetFanControl(bool with_history)
{
    auto number = [](const wchar_t* key, const wchar_t* name) {
        DWORD value = 0, size = sizeof(value);
        return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, nullptr, &value, &size) == ERROR_SUCCESS ? value : 0;
    };
    FanControl f;
    f.unlocked = number(fansettings::key, fansettings::unlocked) == 1;
    if (!f.unlocked)
        return f;
    const DWORD profile = number(fansettings::key, fansettings::profile);
    f.profile = profile <= 2 ? int(profile) : 0;
    f.other_program = number(fansettings::key, fansettings::other_program) != 0;
    f.driving = number(fansettings::now_key, fansettings::driving) == 1;
    if (!with_history)
        return f;
    wchar_t text[8192] = {};
    DWORD size = sizeof(text) - 2 * sizeof(wchar_t);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, fansettings::now_key, fansettings::state, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, text, &size) == ERROR_SUCCESS)
        f.state = text;
    memset(text, 0, sizeof(text));
    size = sizeof(text) - 2 * sizeof(wchar_t);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, fansettings::now_key, fansettings::history, RRF_RT_REG_MULTI_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, text, &size)
        == ERROR_SUCCESS)
        for (const wchar_t* line = text; *line; line += wcslen(line) + 1)
            f.history.push_back(line);
    return f;
}

// "<exe>" --autostart
static std::wstring SignInCommand()
{
    return L"\"" + ExePath() + L"\" " + kSignInArgument;
}

static std::wstring ReadRunEntry()
{
    DWORD size = 0;
    if (RegGetValueW(UserHive(), kRunKeyPath, kRunValueName, RRF_RT_REG_SZ, nullptr, nullptr, &size)
        != ERROR_SUCCESS)
        return {};
    std::wstring value(size / sizeof(wchar_t) + 1, 0);
    size = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    if (RegGetValueW(UserHive(), kRunKeyPath, kRunValueName, RRF_RT_REG_SZ, nullptr, value.data(), &size)
        != ERROR_SUCCESS)
        return {};
    value.resize(wcslen(value.c_str()));
    return value;
}

static void WriteRunEntry(bool enable)
{
    if (!enable) {
        RegDeleteKeyValueW(UserHive(), kRunKeyPath, kRunValueName);
        return;
    }
    const std::wstring command = SignInCommand();
    const auto bytes = static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)); // with the terminator
    RegSetKeyValueW(UserHive(), kRunKeyPath, kRunValueName, REG_SZ, command.c_str(), bytes);
}

bool StartsAtSignIn()
{
    // Switched off in Windows' Startup apps: the first byte of its mark is odd
    BYTE mark[12] = {};
    DWORD size = sizeof(mark);
    if (RegGetValueW(UserHive(), kStartupApprovedPath, kRunValueName, RRF_RT_REG_BINARY, nullptr, mark, &size)
            == ERROR_SUCCESS
        && size > 0 && (mark[0] & 1))
        return false;
    return SamePath(ProgramOf(ReadRunEntry()), ExePath());
}

void SetStartAtSignIn(bool enable)
{
    WriteRunEntry(enable);
    if (enable) // on again in Windows' Startup apps too
        RegDeleteKeyValueW(UserHive(), kStartupApprovedPath, kRunValueName);
    hdrlog::Write("Autostart: %s (Run entry)", enable ? "on" : "off");
}

/// This copy is the one the installer put there
static bool IsInstalledCopy()
{
    wchar_t folder[MAX_PATH + 1] = {};
    DWORD size = sizeof(folder);
    return RegGetValueW(HKEY_LOCAL_MACHINE, app_ids::uninstall_key, L"InstallLocation", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr,
                        folder, &size)
        == ERROR_SUCCESS
        && folder[0] && SamePath(std::wstring(folder) + L"\\Lightswitch.exe", ExePath());
}

void RepairSignInEntry()
{
    std::wstring exe = ExePath();
    std::wstring run_value = ReadRunEntry();
    std::wstring run_exe = ProgramOf(run_value);
    if (run_value.empty())
        return;
    if (!FileExists(run_exe)) {
        // The program has moved since (a new version extracted elsewhere): this copy takes over,
        // unless it runs from the temporary folder, as a copy tried once and thrown away does
        wchar_t temp[MAX_PATH + 1] = {};
        DWORD n = GetTempPathW(MAX_PATH + 1, temp);
        std::wstring temp_folder = n && n <= MAX_PATH ? Normalized(temp) : std::wstring();
        if (!temp_folder.empty() && _wcsnicmp(Normalized(exe).c_str(), temp_folder.c_str(), temp_folder.size()) == 0) {
            hdrlog::Write("Autostart: the Run entry points at a program that's gone; left as it is for a copy in the temporary folder");
            return;
        }
        hdrlog::Write("Autostart: the Run entry pointed at a program that's gone; now this one");
        WriteRunEntry(true);
        return;
    }
    if (!SamePath(run_exe, exe)) { // another copy's entry
        if (TakesOverSignIn(run_exe, IsInstalledCopy())) {
            hdrlog::Write("Autostart: the Run entry started another copy; now the installed one");
            WriteRunEntry(true);
        }
        return;
    }
    if (run_value != SignInCommand())
        WriteRunEntry(true); // older form, without --autostart
}

std::wstring UserSid()
{
    static const std::wstring sid = [] {
        std::wstring result;
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
            return result;
        BYTE buffer[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)] = {};
        DWORD size = 0;
        bool ok = GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size);
        CloseHandle(token);
        LPWSTR text = nullptr;
        if (ok && ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &text)) {
            result = text;
            LocalFree(text);
        }
        return result;
    }();
    return sid;
}

HKEY UserHive()
{
    static HKEY hive = [] {
        std::wstring sid = UserSid();
        if (sid.empty())
            return HKEY_CURRENT_USER;
        HKEY key = nullptr;
        LSTATUS status = RegOpenKeyExW(HKEY_USERS, sid.c_str(), 0, KEY_READ | KEY_WRITE, &key);
        // Not the SID itself: users attach this log to public issues
        if (status == ERROR_SUCCESS)
            hdrlog::Write("Settings: user hive HKEY_USERS\\<account SID>");
        else
            hdrlog::Write("Settings: user hive HKEY_CURRENT_USER (HKEY_USERS\\<account SID>: error %ld)", static_cast<long>(status));
        return status == ERROR_SUCCESS ? key : HKEY_CURRENT_USER;
    }();
    return hive;
}

} // namespace settings
