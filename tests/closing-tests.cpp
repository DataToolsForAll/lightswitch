// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* "Close them" (Lightswitch/lighting/ClosePrograms.cpp) with stand-ins: this test program, copied
 * under L-Connect's and SignalRGB's file names into a folder of its own in %TEMP%, run on a desktop
 * of its own that is never shown. The services and the step with administrator rights are made up.
 * Only what this test started is ever asked or ended: the list of processes it is given has
 * nothing else in it, and Windows' prompt can't come up (RunElevated is not in this program). */
#include "ShellRun.hpp"
#include "lighting/ClosePrograms.hpp"

#include "WinSdk.h"

#include <aclapi.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <map>
#include <thread>

using namespace close_programs;
using vendor_programs::Home;

static int failures = 0;

static void Expect(bool ok, const char* what, const std::wstring& detail = {})
{
    if (!ok) {
        failures++;
        std::printf("FAIL: Close them: %s%s%ls\n", what, detail.empty() ? "" : ": ", detail.c_str());
    }
}

/// The real one is not linked in: this test must not be able to ask for rights
bool shell_run::RunElevated(const std::wstring&, const std::wstring&, const std::wstring&, bool, bool, uint32_t, unsigned long*,
                            unsigned long*)
{
    failures++;
    std::printf("FAIL: Close them: the real step with administrator rights was called\n");
    return false;
}

//---------------------------------------------------------------------------
// The stand-in: what the copy does

static constexpr UINT exit_polite = 7;
static bool stubborn;

static LRESULT CALLBACK StandInProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CLOSE) {
        if (!stubborn)
            PostQuitMessage(exit_polite);
        return 0;
    }
    if (msg == WM_TIMER)
        PostQuitMessage(1); // (should the test itself have died)
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/// `kind`: "polite" ends when it is asked to close, "stubborn" doesn't, "elevated" can't be ended by
/// a program that opens it (as one with administrator rights can't)
int StandIn(const wchar_t* kind)
{
    stubborn = wcscmp(kind, L"polite") != 0;
    if (wcscmp(kind, L"elevated") == 0) {
        // Everyone may ask what it is, nobody may end it
        EXPLICIT_ACCESSW look {};
        look.grfAccessPermissions = PROCESS_QUERY_LIMITED_INFORMATION;
        look.grfAccessMode = SET_ACCESS;
        look.Trustee.TrusteeForm = TRUSTEE_IS_NAME;
        look.Trustee.ptstrName = const_cast<wchar_t*>(L"CURRENT_USER");
        PACL acl = nullptr;
        if (SetEntriesInAclW(1, &look, nullptr, &acl) == ERROR_SUCCESS) {
            SetSecurityInfo(GetCurrentProcess(), SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, acl, nullptr);
            LocalFree(acl);
        }
    }
    WNDCLASSW wc {};
    wc.lpfnWndProc = StandInProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LightswitchStandIn";
    RegisterClassW(&wc);
    // (never shown, as the window of a program in the notification area)
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd)
        return 1;
    SetTimer(hwnd, 1, 60000, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        DispatchMessageW(&msg);
    return int(msg.wParam);
}

//---------------------------------------------------------------------------

namespace { // (another test file has a type of the same name)

struct Copy
{
    std::wstring path;
    HANDLE process = nullptr;
    DWORD pid = 0;
    bool Runs() const { return process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT; }
    DWORD ExitCode() const
    {
        DWORD code = 0;
        return GetExitCodeProcess(process, &code) ? code : 0;
    }
};

struct Pc
{
    std::wstring root, desktop;
    std::vector<Copy> copies;
    std::map<std::wstring, ServiceNow> services;
    unsigned prompts = 0;
    std::wstring command;
    std::function<bool(unsigned long& error)> step; ///< what the elevated step does

    ~Pc()
    {
        for (auto& c : copies) {
            if (c.Runs())
                TerminateProcess(c.process, 1);
            WaitForSingleObject(c.process, 5000);
            CloseHandle(c.process);
        }
    }

    /// Starts a copy of this program as `file` (under the root) and waits for its window
    Copy& Start(const wchar_t* file, const wchar_t* kind)
    {
        namespace fs = std::filesystem;
        Copy c;
        c.path = root + L"\\" + file;
        std::error_code error;
        fs::create_directories(fs::path(c.path).parent_path(), error);
        wchar_t self[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        // (another name of the same file, where %TEMP% is on its drive: quicker than a copy)
        if (!CreateHardLinkW(c.path.c_str(), self, nullptr))
            fs::copy_file(self, c.path, fs::copy_options::overwrite_existing, error);
        std::wstring line = L"\"" + c.path + L"\" --stand-in " + kind;
        STARTUPINFOW si {};
        si.cb = sizeof(si);
        si.lpDesktop = desktop.data();
        PROCESS_INFORMATION pi {};
        if (CreateProcessW(c.path.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            c.process = pi.hProcess;
            c.pid = pi.dwProcessId;
        }
        bool window = false;
        for (int i = 0; i < 1000 && !window && c.process && WaitForSingleObject(c.process, 10) == WAIT_TIMEOUT; i++)
            for (HWND w = nullptr; !window && (w = FindWindowExW(nullptr, w, L"LightswitchStandIn", nullptr));) {
                DWORD pid = 0;
                GetWindowThreadProcessId(w, &pid);
                window = pid == c.pid;
            }
        Expect(window, "a stand-in runs", c.path);
        copies.push_back(c);
        return copies.back();
    }

    std::vector<vendor_programs::Process> Processes() const
    {
        std::vector<vendor_programs::Process> list { { L"explorer.exe", 4, true } };
        for (const auto& c : copies)
            if (c.Runs())
                list.push_back({ c.path.substr(c.path.find_last_of(L'\\') + 1), c.pid, true });
        return list;
    }

    Host AsHost()
    {
        Host h;
        h.processes = [this] { return Processes(); };
        h.apps = [this] {
            std::vector<std::wstring> running;
            for (const auto& [name, s] : services)
                if (s.running)
                    running.push_back(name);
            return environment::VendorApps(Processes(), running);
        };
        h.folder = [this](Home home) { return root + (home == Home::ProgramFiles ? L"\\Program Files" : L"\\Local"); };
        h.service = [this](const wchar_t* name) {
            auto it = services.find(name);
            return it == services.end() ? ServiceNow {} : it->second;
        };
        h.elevated = [this](const std::wstring& exe, const std::wstring& params, const std::wstring&, unsigned long& error) {
            prompts++;
            command = params;
            Expect(exe.size() > 8 && exe.substr(exe.size() - 8) == L"\\cmd.exe", "the step is Windows' own tool", exe);
            return step ? step(error) : false;
        };
        return h;
    }

    /// Everything of a program that "Close them" would close
    Plan Look(const wchar_t* program)
    {
        std::set<size_t> wanted;
        for (size_t i = 0; i < vendor_programs::Table().size(); i++)
            if (std::wstring(vendor_programs::Table()[i].name) == program)
                wanted.insert(i);
        return Make(wanted, AsHost());
    }

    void HasLConnectServices()
    {
        std::wstring folder = root + L"\\Program Files\\Lian-Li\\L-Connect 3\\";
        services[L"LConnectServiceWatcher"] = { true, 101, L"\"" + folder + L"L-Connect-Service-Watcher.exe\" -run" };
        services[L"LConnectService"] = { true, 102, folder + L"L-Connect-Service.exe" };
    }
    void StopServices()
    {
        for (auto& [name, s] : services)
            s.running = false;
    }
};

} // namespace

/// Waiting goes thirty times as fast
static bool Quick(unsigned ms)
{
    Sleep(ms / 30);
    return true;
}

static constexpr const wchar_t* lconnect = L"Lian Li L-Connect";
#define LCONNECT L"Program Files\\Lian-Li\\L-Connect 3\\"

static bool Has(const std::wstring& text, const wchar_t* part)
{
    return text.find(part) != std::wstring::npos;
}

static void LConnect(Pc& pc)
{
    pc.HasLConnectServices();
    size_t polite = pc.copies.size();
    pc.Start(LCONNECT L"L-Connect 3.exe", L"polite");
    pc.Start(LCONNECT L"L-Connect Editor.exe", L"stubborn");
    pc.Start(L"Elsewhere\\L-Connect 3.exe", L"polite"); // the same file name, not L-Connect
    Plan plan = pc.Look(lconnect);
    Expect(plan.items.size() == 4 && plan.NeedsAdmin(), "L-Connect: two windows and two services are found, and nothing else",
           std::to_wstring(plan.items.size()));
    std::wstring text = ConfirmText(plan);
    Expect(Has(text, L"L-Connect 3.exe") && Has(text, L"L-Connect Editor.exe") && Has(text, L"L-Connect Service Watcher (background service)")
               && Has(text, L"fan and pump curves"),
           "the question names each, and what else stops", text);

    pc.step = [&](unsigned long&) {
        pc.StopServices();
        return true;
    };
    bool first = true;
    std::wstring said = Run(plan, [&](unsigned ms) {
        // (the polite one gets the time it needs, on a busy PC too)
        if (std::exchange(first, false))
            WaitForSingleObject(pc.copies[polite].process, 60000);
        return Quick(ms);
    }, pc.AsHost());
    // (ended by force it is gone in a moment, a longer one on a busy PC)
    WaitForSingleObject(pc.copies[polite + 1].process, 60000);
    Expect(!pc.copies[polite].Runs() && pc.copies[polite].ExitCode() == exit_polite, "one that closes when asked is not ended by force");
    Expect(!pc.copies[polite + 1].Runs() && pc.copies[polite + 1].ExitCode() == 1, "one that doesn't is ended after its 5 s");
    Expect(pc.copies[polite + 2].Runs(), "a program of the same file name in another folder is left alone");
    size_t watcher = pc.command.find(L"stop \"LConnectServiceWatcher\""), service = pc.command.find(L"stop \"LConnectService\"");
    Expect(pc.prompts == 1 && watcher != std::wstring::npos && service != std::wstring::npos && watcher < service,
           "one prompt, and the watcher stops before what it watches", pc.command);
    Expect(Has(pc.command, L"/PID 101") && Has(pc.command, L"/PID 102"), "a service that hangs is ended by its process id", pc.command);
    Expect(said == L"Closed: Lian Li L-Connect. It stays closed until you open it again. Stopped until Windows restarts: L-Connect "
                   L"Service Watcher and L-Connect Service.",
           "what it says", said);
    Expect(pc.Look(lconnect).items.empty(), "nothing is left to close");
}

static void Refused(Pc& pc)
{
    pc.HasLConnectServices();
    size_t at = pc.copies.size();
    pc.Start(LCONNECT L"L-Connect 3.exe", L"elevated");
    Plan plan = pc.Look(lconnect);
    Expect(plan.items.size() == 3 && plan.items[0].needs_admin, "a window with administrator rights is found, as one that needs them");
    Expect(Has(ConfirmText(plan), L"L-Connect 3.exe (runs with administrator rights)"), "and named as such");
    unsigned before = pc.prompts;
    pc.step = [](unsigned long& error) {
        error = ERROR_CANCELLED;
        return false;
    };
    std::wstring said = Run(plan, Quick, pc.AsHost());
    Expect(pc.prompts == before + 1 && pc.copies[at].Runs(), "the prompt answered No: asked once, and all of it keeps running");
    Expect(Has(said, L"The administrator prompt was declined, so Lian Li L-Connect, L-Connect Service Watcher and L-Connect Service keep"),
           "and said", said);

    // Yes, but a service won't stop
    pc.step = [&](unsigned long&) {
        TerminateProcess(pc.copies[at].process, 1);
        WaitForSingleObject(pc.copies[at].process, 60000);
        pc.services[L"LConnectServiceWatcher"].running = false;
        return true;
    };
    said = Run(plan, Quick, pc.AsHost());
    wchar_t id[32];
    swprintf(id, 32, L"/PID %lu ", pc.copies[at].pid);
    Expect(Has(pc.command, id) && !Has(pc.command, L"/IM "), "that window is closed by its process id", pc.command);
    Expect(Has(said, L"Closed: Lian Li L-Connect.") && Has(said, L"L-Connect Service did not stop."), "a service that stays is said", said);
    pc.StopServices();
}

static void ComesBack(Pc& pc)
{
    // A service whose file is not in L-Connect's folder is not L-Connect's
    pc.services[L"LConnectService"] = { true, 102, L"C:\\Other\\L-Connect-Service.exe" };
    pc.services[L"LConnectServiceWatcher"].running = false;
    Expect(pc.Look(lconnect).items.empty(), "a service started from elsewhere is left alone");

    // Stopped, and started again by itself
    pc.HasLConnectServices();
    pc.services[L"LConnectServiceWatcher"].running = false;
    pc.step = [&](unsigned long&) {
        pc.StopServices();
        return true;
    };
    std::wstring said = Run(pc.Look(lconnect), [&](unsigned ms) {
        pc.services[L"LConnectService"].running = true;
        return Quick(ms);
    }, pc.AsHost());
    Expect(said == L"L-Connect Service started again by itself.", "one that comes back is said, not fought", said);
    pc.StopServices();
}

static void SignalRgb(Pc& pc)
{
    pc.services[L"SignalRgbService"] = { true, 201, L"\"" + pc.root + L"\\Local\\WhirlwindFX\\SignalRgb\\service\\SignalRgbService.exe\"" };
    Expect(pc.Look(L"SignalRGB").items.empty(), "SignalRGB's service alone is nothing to close");
    size_t at = pc.copies.size();
    pc.Start(L"Local\\VortxEngine\\app-2.5.1\\SignalRgb.exe", L"stubborn");
    pc.Start(L"Local\\VortxEngine\\app-2.5.1\\SignalRgb.exe", L"polite"); // (a second process of the same file)
    Plan plan = pc.Look(L"SignalRGB");
    Expect(plan.items.size() == 3, "SignalRGB: both processes and its service", std::to_wstring(plan.items.size()));

    // Lightswitch quits meanwhile: what was asked is not ended
    unsigned before = pc.prompts;
    std::wstring said = Run(plan, [](unsigned) { return false; }, pc.AsHost());
    Expect(pc.copies[at].Runs() && pc.prompts == before && Has(said, L"quit before"), "on the way out nothing is ended by force", said);

    pc.step = [&](unsigned long&) {
        pc.StopServices();
        return true;
    };
    said = Run(plan, Quick, pc.AsHost());
    for (size_t i : { at, at + 1 })
        WaitForSingleObject(pc.copies[i].process, 60000);
    Expect(!pc.copies[at].Runs() && !pc.copies[at + 1].Runs() && Has(pc.command, L"stop \"SignalRgbService\"")
               && Has(said, L"Closed: SignalRGB.") && Has(said, L"SignalRGB service"),
           "SignalRGB is closed, its service too", said);
}

int ClosingTests()
{
    /* A shell with administrator rights (a build server's) hands its privileges down, and with the one
     * for debugging any process can be ended, whatever that one allows: the "elevated" stand-in too. */
    if (HANDLE token = nullptr; OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        AdjustTokenPrivileges(token, TRUE, nullptr, 0, nullptr, nullptr);
        CloseHandle(token);
    }
    // A desktop of the test's own, never switched to: the stand-ins' windows are on no screen
    HDESK own = CreateDesktopW(L"LightswitchTests", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!own) {
        std::printf("Close them: no desktop of its own here (error %lu), so it was not tried\n", GetLastError());
        return 0;
    }
    std::thread([own] {
        if (!SetThreadDesktop(own)) {
            Expect(false, "the test's own desktop");
            return;
        }
        wchar_t station[128] = {}, local[MAX_PATH] = {};
        GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, station, sizeof(station), nullptr);
        GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH); // (a folder in %TEMP%: lianli-tests.cpp)
        Pc pc;
        pc.root = std::wstring(local) + L"\\closing";
        pc.desktop = std::wstring(station) + L"\\LightswitchTests";
        LConnect(pc);
        Refused(pc);
        ComesBack(pc);
        SignalRgb(pc);
    }).join();
    CloseDesktop(own);
    return failures;
}
