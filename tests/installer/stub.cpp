// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Stands in for every program the installer starts or replaces, while tools/Test-Installer.ps1
// runs test variants of the installer: one executable, copied under each program's name, that
// does what its file name says. It shows nothing, touches nothing outside the test folder
// (LSTEST_ROOT) and the test's registry branch, and ends by itself after two minutes at most.
//
//   Lightswitch.exe   a hidden window of the test's class that ends on the Quit command
//   lsw-sensors.exe   install, uninstall: a "task" (the file task.txt), the setting in the
//                     registry, and a running copy of itself, as the real helper has them
//   lsw.exe           runs for a minute when asked for the HDR status
//   stand-in-icacls, -schtasks, -sc, -explorer, and msgbox (.exe, in the folder that stands for System32)
//
// Every start is one line in log.txt. Files in the folder "behavior" make it act up:
//   program-stays           Lightswitch.exe ignores Quit
//   program-slow            ... takes 2 s to end
//   helper-install-code     what "install" returns (and nothing is installed)
//   helper-uninstall-hangs  "uninstall" waits, as long as the file is there, before it does anything
//   helper-uninstall-ends-late  ... after it has done everything
//   helper-lingers          the running helper's file stays in use 2 s after "uninstall"
//   icacls-code             what icacls returns
//   task-stays              neither the helper nor schtasks can delete the task
//   answers                 what msgbox answers, one number (IDOK 1, IDCANCEL 2, IDRETRY 4) a line
#include <windows.h>

#include <shellapi.h>

#include <cwchar>
#include <string>
#include <vector>

static const wchar_t kWindowClass[] = L"LightswitchInstallerTestWindow";
static const wchar_t kMachineKey[] = L"Software\\LightswitchInstallerTest\\HKLM\\SOFTWARE\\Lightswitch";
static const wchar_t kStopHelper[] = L"Local\\LightswitchInstallerTest.StopHelper";
static const UINT kQuit = 0x4001;

static std::wstring g_root;

static std::string ReadText(const std::wstring& path)
{
    std::string text;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, 7, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return text;
    char buffer[4096];
    DWORD n = 0;
    while (ReadFile(f, buffer, sizeof(buffer), &n, nullptr) && n)
        text.append(buffer, n);
    CloseHandle(f);
    return text;
}

static void WriteText(const std::wstring& path, const std::string& text, bool append)
{
    // (another program of the test may be writing its line now)
    for (int i = 0; i < 100; i++) {
        HANDLE f = CreateFileW(path.c_str(), append ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                               append ? OPEN_ALWAYS : CREATE_ALWAYS, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD n = 0;
            WriteFile(f, text.data(), DWORD(text.size()), &n, nullptr);
            CloseHandle(f);
            return;
        }
        Sleep(10);
    }
}

static bool Exists(const std::wstring& path)
{
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static std::wstring Behavior(const wchar_t* name) { return g_root + L"\\behavior\\" + name; }

/// Waits as long as the behavior is asked for, two minutes at most
static void WaitWhile(const wchar_t* behavior)
{
    for (int i = 0; i < 1200 && Exists(Behavior(behavior)); i++)
        Sleep(100);
}

static int NumberIn(const wchar_t* behavior, int otherwise)
{
    std::string text = ReadText(Behavior(behavior));
    return text.empty() ? otherwise : atoi(text.c_str());
}

static void Log(const std::wstring& line)
{
    std::wstring flat = line;
    for (wchar_t& c : flat)
        if (c == L'\r' || c == L'\n')
            c = L' ';
    flat += L"\r\n";
    int n = WideCharToMultiByte(CP_UTF8, 0, flat.data(), int(flat.size()), nullptr, 0, nullptr, nullptr);
    std::string bytes(size_t(n), 0);
    WideCharToMultiByte(CP_UTF8, 0, flat.data(), int(flat.size()), bytes.data(), n, nullptr, nullptr);
    WriteText(g_root + L"\\log.txt", bytes, true);
}

static bool Start(const std::wstring& exe, const std::wstring& args)
{
    std::wstring line = L"\"" + exe + L"\"" + (args.empty() ? L"" : L" " + args);
    STARTUPINFOW si {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi {};
    if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

static LRESULT CALLBACK WindowProc(HWND window, UINT msg, WPARAM wp, LPARAM lp)
{
    if ((msg == WM_COMMAND && LOWORD(wp) == kQuit) || msg == WM_TIMER) {
        if (msg == WM_COMMAND && Exists(Behavior(L"program-stays"))) {
            Log(L"Lightswitch.exe: asked to quit, stays");
            return 0;
        }
        if (msg == WM_COMMAND)
            Log(L"Lightswitch.exe: asked to quit");
        if (Exists(Behavior(L"program-slow")))
            Sleep(2000);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

static int Program(const std::wstring& path)
{
    if (FindWindowW(kWindowClass, nullptr)) {
        Log(L"Lightswitch.exe: already running, leaving: " + path);
        return 0;
    }
    WNDCLASSW wc {};
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kWindowClass;
    RegisterClassW(&wc);
    HWND window = CreateWindowExW(0, kWindowClass, L"", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
    SetTimer(window, 1, 120000, nullptr);
    Log(L"Lightswitch.exe: running: " + path);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        DispatchMessageW(&msg);
    return 0;
}

static int Helper(const std::wstring& path, const std::wstring& verb)
{
    std::wstring task = g_root + L"\\task.txt";
    if (verb == L"run") {
        HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, kStopHelper);
        WaitForSingleObject(stop, 120000);
        if (Exists(Behavior(L"helper-lingers")))
            Sleep(2000);
        return 0;
    }
    if (verb == L"install") {
        if (int code = NumberIn(L"helper-install-code", 0)) {
            if (code == 9) // (the task is left behind: see lsw-sensors.cpp)
                WriteText(task, "left behind", false);
            return code;
        }
        WriteText(task, "installed", false);
        HKEY key = nullptr;
        RegCreateKeyExW(HKEY_CURRENT_USER, kMachineKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
        DWORD one = 1;
        RegSetValueExW(key, L"MemorySensors", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one));
        RegCloseKey(key);
        return Start(path, L"run") ? 0 : 3;
    }
    if (verb == L"uninstall") {
        WaitWhile(L"helper-uninstall-hangs");
        if (HANDLE stop = OpenEventW(EVENT_MODIFY_STATE, FALSE, kStopHelper)) {
            SetEvent(stop);
            Sleep(200);
            CloseHandle(stop);
        }
        if (Exists(Behavior(L"task-stays")))
            return 4;
        DeleteFileW(task.c_str());
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kMachineKey, L"MemorySensors");
        if (Exists(Behavior(L"helper-uninstall-ends-late")))
            Log(L"lsw-sensors.exe: all removed");
        WaitWhile(L"helper-uninstall-ends-late");
        return 0;
    }
    return 2;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR command_line, int)
{
    wchar_t text[1024] = {};
    DWORD n = GetEnvironmentVariableW(L"LSTEST_ROOT", text, 1024);
    if (!n || n >= 1024)
        return 99; // (started by hand: there is nothing to do)
    g_root = text;
    n = GetModuleFileNameW(nullptr, text, 1024);
    std::wstring path(text, n), name = path.substr(path.find_last_of(L'\\') + 1), args = command_line;
    // (those that stand for Windows' tools say so in their names: tools/Test-Installer.ps1)
    if (const std::wstring stand_in = L"stand-in-"; name.compare(0, stand_in.size(), stand_in) == 0)
        name.erase(0, stand_in.size());
    int count = 0;
    std::vector<std::wstring> arg;
    if (PWSTR* v = CommandLineToArgvW(GetCommandLineW(), &count)) {
        arg.assign(v + 1, v + count);
        LocalFree(v);
    }
    if (args != L"run")
        Log(name + L" " + args);
    if (name == L"Lightswitch.exe")
        return Program(path);
    if (name == L"lsw-sensors.exe")
        return Helper(path, args);
    if (name == L"lsw.exe") {
        Sleep(args == L"hdr status" ? 60000 : 0); // (in use, while a test needs it to be)
        return 0;
    }
    if (name == L"icacls.exe")
        return NumberIn(L"icacls-code", 0);
    if (name == L"sc.exe")
        return 1060; // there is no such service
    if (name == L"schtasks.exe") {
        std::wstring task = g_root + L"\\task.txt";
        if (args.find(L"/Delete") != std::wstring::npos && !Exists(Behavior(L"task-stays")))
            DeleteFileW(task.c_str());
        return args.find(L"/Query") == std::wstring::npos || Exists(task) ? 0 : 1;
    }
    if (name == L"explorer.exe")
        return !arg.empty() && Start(arg[0], L"") ? 0 : 1;
    if (name == L"msgbox.exe") {
        std::string answers = ReadText(Behavior(L"answers"));
        if (!answers.empty()) {
            size_t end = answers.find('\n');
            WriteText(Behavior(L"answers"), end == std::string::npos ? "" : answers.substr(end + 1), false);
            return atoi(answers.c_str());
        }
        return args.find(L"CANCEL") == std::wstring::npos ? IDOK : IDCANCEL;
    }
    return 98;
}
