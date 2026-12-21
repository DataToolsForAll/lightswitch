// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* lsw-sensors: the one part of Lightswitch that runs with administrator rights.
 *
 * It reads two things and publishes them in a 192-byte block that the tray program reads (layout:
 * common/MemorySensors.h):
 *   - the DDR5 memory modules' temperature sensors (SPD5118 hubs on the SMBus, through PawnIO with
 *     the SMBus module OpenRGB ships, SmbusPIIX4.bin);
 *   - the mainboard's ITE Super I/O chip at port 0x2E (through PawnIO with the LPC module,
 *     LpcIO.bin, also shipped by OpenRGB): its fan tachometers, the current value of its fan
 *     controls (each fan's PWM duty, as a percentage) and its temperature inputs, the CPU's among
 *     them. Finding the chip reads its identification and setup registers; after that only those
 *     readings are read. No fan control, PWM or configuration value is ever written: reading a
 *     control's value is a read like any other, and finding the chip writes only what finding it
 *     takes, as LibreHardwareMonitor does (its configuration key and exit, the logical device
 *     select, and register indexes), and the device select is put back.
 * Each holds the bus mutex the other monitoring programs use (SMBus and ISA bus), and either
 * works without the other.
 *
 * And it does one thing that is not a reading (screen-port.cpp): when this PC's Lian Li Universal
 * Screen drops off USB, it resets the one USB port the screen sits on, on a capped schedule. It
 * finds that port itself in Windows' device tree, tied to the screen's own hub; nothing anyone
 * sends it can name a device, and it never restarts a hub or a controller.
 *
 * Verbs (the whole command line is one of these words; anything else is refused):
 *   run        the reader; started by the scheduled task, as SYSTEM
 *   install    registers the task "Lightswitch memory sensors" (at every sign-in, as SYSTEM,
 *              highest rights), records it in HKLM\SOFTWARE\Lightswitch, starts it now
 *   uninstall  stops and removes the task, and once it is gone the HKLM value
 *   look       prints what the screen's port reset would act on now, and why; changes nothing
 *              and needs no administrator rights
 *
 * What it does not do, by design: read anything from HKEY_CURRENT_USER, from the environment
 * or from a folder a user can write (it reads the mainboard's name from HKLM\HARDWARE, which only
 * Windows writes); take any other input; write any file; change any fan's speed; open a window;
 * touch the network. COM is used only by install and uninstall, for the Task Scheduler, from
 * ole32.dll loaded by its System32 path (an elevated process ignores per-user COM
 * registrations); `run` loads no COM, no shell and nothing from a user profile.
 *
 * Before install and run it checks, from the permissions Windows enforces, that its own file and
 * every folder above it can be changed by administrators only (common/PathTrust.h), and refuses
 * otherwise. PawnIO's library and both modules are checked the same way before use. */

#include "MemorySensors.h"
#include "PathTrust.h"
#include "screen-port.h"

#ifdef _WIN32_WINNT
#undef _WIN32_WINNT
#endif
#define _WIN32_WINNT 0x0A00
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>

#include <initguid.h>
#include <taskschd.h>

#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <initializer_list>
#include <string>
#include <vector>

namespace {

/// Exit codes (the tray turns them into a sentence)
enum Exit : int
{
    exit_ok = 0,
    exit_usage = 2,           ///< not one of the four verbs
    exit_not_elevated = 3,    ///< install/uninstall/run without administrator rights
    exit_untrusted = 4,       ///< this program's folder can be changed by non-administrators
    exit_scheduler = 5,       ///< the Task Scheduler refused
    exit_running = 6,         ///< run: another copy holds the namespace and the section
    exit_section = 7,         ///< run: the namespace or the section couldn't be made
    exit_setting = 8,         ///< the HKLM value couldn't be written or deleted (install: the task is removed again)
    exit_setting_task = 9,    ///< install: the HKLM value couldn't be written, and the task couldn't be removed again
};

// ---------------------------------------------------------------------------
// Small helpers

/// The look's lines: to the standard output when it is a file or a pipe, else to the console
void Print(const std::wstring& text)
{
    std::wstring line = text + L"\r\n";
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD type = out && out != INVALID_HANDLE_VALUE ? GetFileType(out) : FILE_TYPE_UNKNOWN;
    if (type == FILE_TYPE_DISK || type == FILE_TYPE_PIPE) {
        int n = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), int(line.size()), nullptr, 0, nullptr, nullptr);
        if (n > 0) {
            std::string bytes(size_t(n), '\0');
            WideCharToMultiByte(CP_UTF8, 0, line.c_str(), int(line.size()), bytes.data(), n, nullptr, nullptr);
            DWORD written = 0;
            WriteFile(out, bytes.data(), DWORD(bytes.size()), &written, nullptr);
        }
        return;
    }
    if (!AttachConsole(ATTACH_PARENT_PROCESS))
        return;
    HANDLE con = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    DWORD written = 0;
    if (con != INVALID_HANDLE_VALUE) {
        WriteConsoleW(con, line.c_str(), DWORD(line.size()), &written, nullptr);
        CloseHandle(con);
    }
    FreeConsole();
}

void Say(const std::wstring& text)
{
    // Only when started from a console (an administrator's command prompt); never a window
    if (!AttachConsole(ATTACH_PARENT_PROCESS))
        return;
    HANDLE out = GetStdHandle(STD_ERROR_HANDLE);
    std::wstring line = L"lsw-sensors: " + text + L"\r\n";
    DWORD written = 0;
    if (out && out != INVALID_HANDLE_VALUE)
        WriteConsoleW(out, line.c_str(), DWORD(line.size()), &written, nullptr);
    FreeConsole();
}

bool IsElevated()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION elevation = {};
    DWORD size = sizeof(elevation);
    bool elevated = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) && elevation.TokenIsElevated;
    CloseHandle(token);
    return elevated;
}

std::wstring SystemDirectory()
{
    wchar_t sys[MAX_PATH] = {};
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    return n && n < MAX_PATH ? std::wstring(sys, n) : std::wstring();
}

/// Program Files (64-bit), from the machine's own registry (not from the environment)
std::wstring ProgramFiles()
{
    wchar_t buf[MAX_PATH] = {};
    DWORD size = sizeof(buf) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion", L"ProgramFilesDir",
                     RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, buf, &size)
        != ERROR_SUCCESS)
        return {};
    std::wstring p = buf;
    while (!p.empty() && p.back() == L'\\')
        p.pop_back();
    return p;
}

std::wstring DirectoryOf(const std::wstring& path)
{
    auto slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

/// Reads a whole small file (at most `limit` bytes)
bool ReadSmallFile(const std::wstring& path, std::vector<uint8_t>& out, size_t limit)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size {};
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart > 0 && uint64_t(size.QuadPart) <= limit;
    if (ok) {
        out.resize(size_t(size.QuadPart));
        DWORD read = 0;
        ok = ReadFile(h, out.data(), DWORD(out.size()), &read, nullptr) && read == out.size();
    }
    CloseHandle(h);
    return ok;
}

// ---------------------------------------------------------------------------
// install / uninstall: the Task Scheduler, through COM loaded from System32 for these verbs only

struct Com
{
    HMODULE ole32 = nullptr, oleaut32 = nullptr;
    HRESULT(WINAPI* CoInitializeEx_)(LPVOID, DWORD) = nullptr;
    void(WINAPI* CoUninitialize_)() = nullptr;
    HRESULT(WINAPI* CoCreateInstance_)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID*) = nullptr;
    BSTR(WINAPI* SysAllocString_)(const OLECHAR*) = nullptr;
    void(WINAPI* SysFreeString_)(BSTR) = nullptr;
    bool initialised = false;

    bool Load()
    {
        std::wstring sys = SystemDirectory();
        if (sys.empty())
            return false;
        ole32 = LoadLibraryExW((sys + L"\\ole32.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        oleaut32 = LoadLibraryExW((sys + L"\\oleaut32.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!ole32 || !oleaut32)
            return false;
        CoInitializeEx_ = reinterpret_cast<decltype(CoInitializeEx_)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoInitializeEx")));
        CoUninitialize_ = reinterpret_cast<decltype(CoUninitialize_)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoUninitialize")));
        CoCreateInstance_ = reinterpret_cast<decltype(CoCreateInstance_)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoCreateInstance")));
        SysAllocString_ = reinterpret_cast<decltype(SysAllocString_)>(reinterpret_cast<void*>(GetProcAddress(oleaut32, "SysAllocString")));
        SysFreeString_ = reinterpret_cast<decltype(SysFreeString_)>(reinterpret_cast<void*>(GetProcAddress(oleaut32, "SysFreeString")));
        if (!CoInitializeEx_ || !CoUninitialize_ || !CoCreateInstance_ || !SysAllocString_ || !SysFreeString_)
            return false;
        initialised = SUCCEEDED(CoInitializeEx_(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
        return true;
    }
    ~Com()
    {
        if (initialised)
            CoUninitialize_();
        // The libraries stay loaded until the process ends (a few lines later)
    }

    /// A BSTR that frees itself
    struct Str
    {
        const Com& com;
        BSTR s;
        Str(const Com& c, const std::wstring& text) : com(c), s(c.SysAllocString_(text.c_str())) { }
        ~Str()
        {
            if (s)
                com.SysFreeString_(s);
        }
        operator BSTR() const { return s; }
    };
    VARIANT Variant(BSTR s) const
    {
        VARIANT v;
        memset(&v, 0, sizeof(v));
        if (s) {
            v.vt = VT_BSTR;
            v.bstrVal = s;
        }
        return v;
    }
};

template<typename T> void Release(T*& p)
{
    if (p)
        p->Release();
    p = nullptr;
}

/// The Task Scheduler's root folder
struct Scheduler
{
    ITaskService* service = nullptr;
    ITaskFolder* root = nullptr;

    bool Open(Com& com)
    {
        if (FAILED(com.CoCreateInstance_(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskService,
                                         reinterpret_cast<void**>(&service))))
            return false;
        VARIANT empty;
        memset(&empty, 0, sizeof(empty));
        if (FAILED(service->Connect(empty, empty, empty, empty)))
            return false;
        Com::Str path(com, L"\\");
        return SUCCEEDED(service->GetFolder(path, &root)) && root;
    }
    ~Scheduler()
    {
        Release(root);
        Release(service);
    }
};

/// The task is gone: the Task Scheduler answers that it has no such task (any other answer
/// counts as still there)
bool TaskGone(Com& com, Scheduler& ts)
{
    Com::Str name(com, memsensors::task_name);
    IRegisteredTask* task = nullptr;
    HRESULT hr = ts.root->GetTask(name, &task);
    Release(task);
    return hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

int Install(const std::wstring& exe)
{
    Com com;
    Scheduler ts;
    if (!com.Load() || !ts.Open(com)) {
        Say(L"the Task Scheduler is not available");
        return exit_scheduler;
    }
    ITaskDefinition* def = nullptr;
    if (FAILED(ts.service->NewTask(0, &def)) || !def)
        return exit_scheduler;
    bool ok = true;
    IRegistrationInfo* reg = nullptr;
    if (SUCCEEDED(def->get_RegistrationInfo(&reg)) && reg) {
        Com::Str author(com, L"Lightswitch");
        Com::Str text(com, L"Reads the memory modules' temperatures and the CPU fan's speed for Lightswitch's stats page, "
                           L"and resets the Lian Li Universal Screen's USB port when the screen drops off USB (lsw-sensors.exe). "
                           L"Made by Lightswitch's \"Memory temperatures and CPU fan\" setting; switching that off removes this task.");
        reg->put_Author(author);
        reg->put_Description(text);
        Release(reg);
    }
    // As SYSTEM, with the highest rights: no user's profile, registry or environment is involved
    IPrincipal* principal = nullptr;
    if (SUCCEEDED(def->get_Principal(&principal)) && principal) {
        Com::Str system(com, L"S-1-5-18");
        ok = ok && SUCCEEDED(principal->put_UserId(system));
        ok = ok && SUCCEEDED(principal->put_LogonType(TASK_LOGON_SERVICE_ACCOUNT));
        ok = ok && SUCCEEDED(principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST));
        Release(principal);
    } else {
        ok = false;
    }
    ITaskSettings* settings = nullptr;
    if (SUCCEEDED(def->get_Settings(&settings)) && settings) {
        settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
        settings->put_StopIfGoingOnBatteries(VARIANT_FALSE);
        settings->put_StartWhenAvailable(VARIANT_TRUE);
        settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
        Com::Str unlimited(com, L"PT0S");
        settings->put_ExecutionTimeLimit(unlimited);
        Release(settings);
    }
    // At anyone's sign-in (the readings are the machine's, not a user's)
    ITriggerCollection* triggers = nullptr;
    if (SUCCEEDED(def->get_Triggers(&triggers)) && triggers) {
        ITrigger* trigger = nullptr;
        ok = ok && SUCCEEDED(triggers->Create(TASK_TRIGGER_LOGON, &trigger)) && trigger;
        Release(trigger);
        Release(triggers);
    } else {
        ok = false;
    }
    IActionCollection* actions = nullptr;
    if (SUCCEEDED(def->get_Actions(&actions)) && actions) {
        IAction* action = nullptr;
        IExecAction* exec = nullptr;
        if (SUCCEEDED(actions->Create(TASK_ACTION_EXEC, &action)) && action
            && SUCCEEDED(action->QueryInterface(IID_IExecAction, reinterpret_cast<void**>(&exec))) && exec) {
            Com::Str path(com, exe), args(com, L"run"), dir(com, SystemDirectory());
            ok = ok && SUCCEEDED(exec->put_Path(path)) && SUCCEEDED(exec->put_Arguments(args)) && SUCCEEDED(exec->put_WorkingDirectory(dir));
        } else {
            ok = false;
        }
        Release(exec);
        Release(action);
        Release(actions);
    } else {
        ok = false;
    }
    IRegisteredTask* task = nullptr;
    if (ok) {
        Com::Str name(com, memsensors::task_name), system(com, L"S-1-5-18");
        VARIANT user = com.Variant(system), empty;
        memset(&empty, 0, sizeof(empty));
        HRESULT hr = ts.root->RegisterTaskDefinition(name, def, TASK_CREATE_OR_UPDATE, user, empty, TASK_LOGON_SERVICE_ACCOUNT,
                                                     empty, &task);
        ok = SUCCEEDED(hr) && task;
        if (!ok) {
            wchar_t code[16];
            swprintf(code, 16, L"0x%08lx", static_cast<unsigned long>(hr));
            Say(std::wstring(L"registering the task failed (") + code + L")");
        }
    }
    Release(def);
    if (!ok) {
        Release(task);
        return exit_scheduler;
    }
    // The opt-in, where only administrators can write it (the tray shows it as ticked)
    HKEY key = nullptr;
    bool stored = false;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Lightswitch", 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key,
                        nullptr)
        == ERROR_SUCCESS) {
        DWORD one = 1;
        stored = RegSetValueExW(key, memsensors::machine_value, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one))
            == ERROR_SUCCESS;
        RegCloseKey(key);
    }
    if (!stored) {
        // Without it the tray shows the setting as off and would never remove the task: the task
        // goes again, before it has run
        Release(task);
        Com::Str name(com, memsensors::task_name);
        HRESULT hr = ts.root->DeleteTask(name, 0);
        if ((SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) && TaskGone(com, ts)) {
            Say(L"the HKLM value could not be written; the task is removed again");
            return exit_setting;
        }
        Say(L"the HKLM value could not be written, and the task could not be removed again");
        return exit_setting_task;
    }
    // And now, rather than at the next sign-in
    VARIANT empty;
    memset(&empty, 0, sizeof(empty));
    IRunningTask* running = nullptr;
    task->Run(empty, &running);
    Release(running);
    Release(task);
    Say(L"installed; the readings start in a few seconds");
    return exit_ok;
}

int Uninstall()
{
    Com com;
    Scheduler ts;
    int result = exit_ok;
    if (com.Load() && ts.Open(com)) {
        Com::Str name(com, memsensors::task_name);
        IRegisteredTask* task = nullptr;
        if (SUCCEEDED(ts.root->GetTask(name, &task)) && task) {
            task->Stop(0);
            // Stop doesn't wait for the running copy to end; until it has, its file is in use
            // and the uninstaller or an upgrade could not replace or delete it. At most 5 s.
            for (int i = 0; i < 50; i++) {
                TASK_STATE state = TASK_STATE_UNKNOWN;
                if (FAILED(task->get_State(&state)) || state != TASK_STATE_RUNNING)
                    break;
                Sleep(100);
            }
            Release(task);
        }
        HRESULT hr = ts.root->DeleteTask(name, 0);
        if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) {
            Say(L"removing the task failed");
            result = exit_scheduler;
        } else if (!TaskGone(com, ts)) {
            Say(L"the task is still there");
            result = exit_scheduler;
        }
    } else {
        Say(L"the Task Scheduler is not available");
        result = exit_scheduler;
    }
    // The opt-in goes only with the task: while the task may still be there, the tray keeps
    // showing the setting as on, and unticking it tries again
    if (result != exit_ok)
        return result;
    HKEY key = nullptr;
    LSTATUS opened = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Lightswitch", 0, KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (opened == ERROR_SUCCESS) {
        LSTATUS deleted = RegDeleteValueW(key, memsensors::machine_value);
        if (deleted != ERROR_SUCCESS && deleted != ERROR_FILE_NOT_FOUND)
            result = exit_setting;
        DWORD subkeys = 1, values = 1;
        RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, &values, nullptr, nullptr, nullptr, nullptr);
        RegCloseKey(key);
        if (!subkeys && !values)
            RegDeleteKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Lightswitch", KEY_WOW64_64KEY, 0);
    } else if (opened != ERROR_FILE_NOT_FOUND) {
        result = exit_setting;
    }
    if (result == exit_setting)
        Say(L"the task is removed, but the HKLM value could not be deleted");
    if (result == exit_ok)
        Say(L"removed");
    return result;
}

// ---------------------------------------------------------------------------
// run: the reader

/// The shared bus mutexes every sensor program on Windows honours. WAIT_ABANDONED (its last owner
/// died holding it) grants ownership just as WAIT_OBJECT_0 does: taken, and released after.
bool TakeBusMutex(HANDLE mutex, DWORD ms)
{
    if (!mutex)
        return false;
    DWORD w = WaitForSingleObject(mutex, ms);
    return w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
}

/* One burst on the ISA bus: its mutex taken, and this thread at time-critical priority for exactly
 * as long as it holds it. The helper otherwise runs below normal priority, and Windows does not
 * raise a thread for holding a mutex, so under load the burst could be preempted while FanControl
 * or LibreHardwareMonitor, which wait only 10 ms for this mutex, skip a reading or a fan-speed
 * write. The priority goes back on every path: when the mutex isn't had, on Release, and when the
 * holder goes out of scope. */
class IsaBurst
{
public:
    IsaBurst(HANDLE m, DWORD ms) : mutex(m), previous(GetThreadPriority(GetCurrentThread()))
    {
        if (previous == THREAD_PRIORITY_ERROR_RETURN)
            previous = THREAD_PRIORITY_NORMAL;
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        held = TakeBusMutex(mutex, ms);
        if (!held)
            SetThreadPriority(GetCurrentThread(), previous);
    }
    ~IsaBurst() { Release(); }
    IsaBurst(const IsaBurst&) = delete;
    IsaBurst& operator=(const IsaBurst&) = delete;

    explicit operator bool() const { return held; }

    void Release()
    {
        if (!held)
            return;
        ReleaseMutex(mutex);
        held = false;
        SetThreadPriority(GetCurrentThread(), previous);
    }

private:
    HANDLE mutex;
    int previous;
    bool held = false;
};

/* A bus is shared with the other monitoring programs through a mutex of a fixed name. If none of
 * them has made it yet, it is made here for SYSTEM and administrators only, so an elevated OpenRGB,
 * LibreHardwareMonitor or FanControl can still open it while unprivileged users cannot modify or hold it. */
HANDLE OpenSharedMutex(const wchar_t* name)
{
    HANDLE m = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, name);
    if (!m) {
        PSECURITY_DESCRIPTOR sd = nullptr;
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &sd, nullptr)) {
            SECURITY_ATTRIBUTES sa = { sizeof(sa), sd, FALSE };
            m = CreateMutexW(&sa, FALSE, name);
            LocalFree(sd);
        }
        if (!m)
            m = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, name);
    }
    return m;
}

/// One of the mainboard's names as Windows recorded them at start-up, from HKLM\HARDWARE (which
/// only the system writes), upper-cased; empty when it isn't there
std::wstring BoardName(const wchar_t* value)
{
    wchar_t buf[128] = {};
    DWORD size = sizeof(buf) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", value, RRF_RT_REG_SZ, nullptr, buf, &size)
        != ERROR_SUCCESS)
        return {};
    std::wstring s = buf;
    for (auto& c : s)
        c = wchar_t(towupper(c));
    while (!s.empty() && s.back() == L' ')
        s.pop_back();
    return s;
}

/* The ITE Super I/O chips whose fan tachometers this helper reads, as LibreHardwareMonitor reads
 * them (its IT87XX.cs): 16-bit counters, and no bank switch needed before a reading (IT8655E and
 * IT8665E need one, a write on every round, so they are left out). Only the chip at 0x2E, the
 * mainboard's first: that is where the CPU fan header is wired. */
struct ItePart
{
    uint16_t id;
    uint8_t fans;
    bool alt_regs;  ///< IT8625E: the sixth tachometer at 0x93/0x94 rather than 0x4C/0x4D, and the
                    ///< fan controls at 0x15, 0x16, 0x17, 0x1E, 0x1F, 0x92
    uint8_t controls;
    bool duty_regs; ///< 8-bit duty registers (0x63...); else the 7-bit value in the control register
    uint8_t temps;
    bool on_off;    ///< fan outputs 1-3 have an ON/OFF mode (register 0x13): Linux's FEAT_FANCTL_ONOFF
};
/* Per chip, LibreHardwareMonitor's IT87XX.cs constructor: Fans, Controls and Temperatures arrays,
 * _hasExtReg (the duty registers), _hasAlt6thFanReg and FAN_PWM_CTRL_REG; the ON/OFF mode from
 * Linux's it87.c chip table. The IT8771E publishes no fan control values (controls 0): where its
 * duty is held, LibreHardwareMonitor (the 7-bit value in the control register) and Linux (the
 * 8-bit duty register, FEAT_NEWER_AUTOPWM) disagree, and an unknown value beats a wrong one. */
constexpr ItePart kIteParts[] = {
    { 0x8613, 5, false, 4, true, 4, false }, { 0x8620, 5, false, 5, true, 3, true },  { 0x8625, 6, true, 6, true, 3, false },
    { 0x8628, 6, false, 6, true, 6, true },  { 0x8631, 2, false, 2, true, 2, false }, { 0x8638, 2, false, 2, true, 2, false },
    { 0x8686, 6, false, 5, true, 7, false }, { 0x8688, 6, false, 5, true, 6, false }, { 0x8689, 6, false, 6, true, 6, true },
    { 0x8696, 6, false, 6, true, 6, false }, { 0x8721, 5, false, 3, true, 3, true },  { 0x8728, 5, false, 3, true, 3, true },
    { 0x8771, 5, false, 0, false, 3, true }, { 0x8772, 5, false, 3, true, 3, true },
};
// The tachometers' count registers, low byte and high byte, in LibreHardwareMonitor's order
constexpr uint8_t kTachLow[6] = { 0x0D, 0x0E, 0x0F, 0x80, 0x82, 0x4C };
constexpr uint8_t kTachHigh[6] = { 0x18, 0x19, 0x1A, 0x81, 0x83, 0x4D };
// The fan controls (IT87XX.cs FAN_PWM_CTRL_REG and FAN_PWM_CTRL_EXT_REG; the same in Linux's it87.c,
// IT87_REG_PWM, IT87_REG_PWM_8665 and IT87_REG_PWM_DUTY). Bit 7 of a control register set means
// the chip's own automatic control runs that fan; the helper, like LibreHardwareMonitor, reports
// no value then. On the chips with an ON/OFF mode, a clear bit 0-2 in register 0x13 means fan
// output 1-3 runs at full speed whatever the PWM registers hold (Linux's pwm_mode): no value either.
constexpr uint8_t kFanMainControl = 0x13;
constexpr uint8_t kControl[6] = { 0x15, 0x16, 0x17, 0x7F, 0xA7, 0xAF };
constexpr uint8_t kControlAlt[6] = { 0x15, 0x16, 0x17, 0x1E, 0x1F, 0x92 };
constexpr uint8_t kDuty[6] = { 0x63, 0x6B, 0x73, 0x7B, 0xA3, 0xAB };
// The temperature inputs: 0x29 onwards, one signed byte each (IT87XX.cs TEMPERATURE_BASE_REG)
constexpr uint8_t kTempBase = 0x29;

/* Which header and which input is what, by mainboard, from LibreHardwareMonitor's board table
 * for these chips (SuperIOHardware.cs, GetIteConfigurationsB, at its master of 2026-11-11, commit
 * 9e2d677), matched as it matches them (Identification.cs: the maker by the start of its name, the
 * board by its whole name, ignoring case): the input it names "CPU" (or "CPU Package"), the fan
 * it names "CPU Fan", and the CPU's second header, the first of "CPU Optional Fan", "AIO Pump"
 * or "Water Pump" it names (a system header that may also drive a pump, "System Fan #3 / Pump",
 * is not the CPU's). A board missing from the table has no known CPU input and no known second
 * header; its CPU fan is taken as the first header. On one board (B75M-D3H) the table pairs the
 * fan controls with other headers than their own numbers, so no percentage is published there. */
enum class Maker : uint8_t { ASUS, ECS, Gigabyte, Biostar, Shuttle };
struct BoardEntry
{
    Maker maker;
    const wchar_t* product; ///< upper case
    int8_t cpu_temp, cpu_fan, pump;
    bool controls_unpaired;
};
constexpr BoardEntry kBoards[] = {
#include "boards.inc"
};

/// The maker as LibreHardwareMonitor's Identification.GetManufacturer tells it (upper-cased name)
bool IsMaker(const std::wstring& name, Maker maker)
{
    auto starts = [&](const wchar_t* p) { return name.rfind(p, 0) == 0; };
    switch (maker) {
    case Maker::ASUS: return starts(L"ASUSTEK") || starts(L"ASUS ");
    case Maker::ECS: return name == L"ECS" || starts(L"ELITEGROUP");
    case Maker::Gigabyte: return starts(L"GIGABYTE");
    case Maker::Biostar: return starts(L"BIOSTAR");
    case Maker::Shuttle: return starts(L"SHUTTLE");
    }
    return false;
}

class Reader
{
public:
    explicit Reader(memsensors::FullSection* out) : full(out), section(&out->sensors) { }

    ~Reader()
    {
        if (pawn)
            CloseHandle(pawn);
        if (bus_mutex)
            CloseHandle(bus_mutex);
        if (fan_pawn)
            CloseHandle(fan_pawn);
        if (isa_mutex)
            CloseHandle(isa_mutex);
        // PawnIOLib stays loaded until the process ends
    }

    void Loop()
    {
        fan_tick = GetTickCount64();
        screen.Tick(GetTickCount64());
        PublishMemory(memsensors::Status::Starting, false);
        for (;;) {
            uint64_t now = GetTickCount64();
            // The memory modules, as they always were
            if (!pawn && now >= next_init) {
                next_init = now + 60000;
                memsensors::Status s = Init();
                if (s != memsensors::Status::Ok)
                    PublishMemory(s, false);
            }
            if (pawn && modules.empty() && now >= next_probe) {
                next_probe = now + 60000;
                Probe();
            }
            if (pawn && !modules.empty())
                ReadAll();
            else if (mem_status != memsensors::Status::BusBusy)
                PublishMemory(mem_status, false); // a state, kept fresh like the fans' below
            // Then the fans, on their own PawnIO handle and their own bus: either works without the other
            now = GetTickCount64();
            if (!fan_pawn && !fan_given_up && now >= next_fan_init) {
                next_fan_init = now + 60000;
                memsensors::FanStatus s = FanInit();
                if (s != memsensors::FanStatus::Ok)
                    PublishFans(s, false);
            }
            if (fan_pawn && !chip_found && now >= next_detect)
                Detect();
            if (fan_pawn && chip_found)
                ReadFans();
            else if (fan_status != memsensors::FanStatus::BusBusy)
                PublishFans(fan_status, false); // a state, kept fresh so the tray can tell it from a stopped helper
            // And the Universal Screen's USB port (screen-port.cpp)
            screen.Tick(GetTickCount64());
            Write();
            Sleep(5000);
        }
    }

private:
    typedef HRESULT(STDAPICALLTYPE* open_t)(PHANDLE);
    typedef HRESULT(STDAPICALLTYPE* load_t)(HANDLE, const UCHAR*, SIZE_T);
    typedef HRESULT(STDAPICALLTYPE* exec_t)(HANDLE, PCSTR, const ULONG64*, SIZE_T, PULONG64, SIZE_T, PSIZE_T);

    memsensors::FullSection* full;
    memsensors::Section* section;
    screenport::Watch screen;
    HMODULE lib = nullptr;
    open_t open = nullptr;
    load_t load = nullptr;
    exec_t execute = nullptr;

    // The memory modules (SMBus, module SmbusPIIX4.bin)
    HANDLE pawn = nullptr;
    HANDLE bus_mutex = nullptr;
    std::vector<uint8_t> modules; // SMBus addresses of the SPD5118 hubs found
    int16_t tenths[memsensors::max_modules] = {};
    memsensors::Status mem_status = memsensors::Status::Starting;
    uint64_t last_tick = 0;
    uint64_t next_init = 0, next_probe = 0;

    // The fans (the Super I/O chip at 0x2E, module LpcIO.bin)
    HANDLE fan_pawn = nullptr;
    HANDLE isa_mutex = nullptr;
    bool chip_found = false, fan_given_up = false;
    const ItePart* part = nullptr;
    uint16_t chip_id = 0, ec_port = 0;
    bool fan_off[6] = {};
    uint8_t cpu_index = 0;
    uint8_t pump_index = memsensors::no_index, cpu_temp_index = memsensors::no_index;
    bool controls_unpaired = false;
    uint8_t temp_enable = 0, temp_ifsel = 0;
    uint16_t rpm[memsensors::max_fans] = {};
    uint8_t percent[memsensors::max_fans] = {};
    int8_t temp[memsensors::max_temps] = {};
    bool fans_read = false; ///< rpm[] holds a full read of the chip found
    memsensors::FanStatus fan_status = memsensors::FanStatus::Starting;
    uint64_t fan_tick = 0;
    uint64_t next_fan_init = 0, next_detect = 0;

    /// Writes the whole section from the state above: odd sequence while writing, even when complete
    void Write()
    {
        memsensors::Block* block = &section->memory;
        volatile LONG* seq = reinterpret_cast<volatile LONG*>(&block->sequence);
        InterlockedIncrement(seq); // odd
        MemoryBarrier();
        block->magic = memsensors::magic;
        block->version = memsensors::version;
        block->size = sizeof(memsensors::Block);
        uint32_t count = mem_status == memsensors::Status::Ok || mem_status == memsensors::Status::BusBusy ? uint32_t(modules.size()) : 0;
        if (count > memsensors::max_modules)
            count = memsensors::max_modules;
        block->count = count;
        block->tick = last_tick;
        for (uint32_t i = 0; i < memsensors::max_modules; i++) {
            block->tenths[i] = i < count ? tenths[i] : memsensors::no_reading;
            block->address[i] = i < count ? modules[i] : 0;
        }
        block->status = uint32_t(mem_status);
        block->fan_layout = memsensors::fan_layout;
        block->fan_size = sizeof(memsensors::FanBlock);
        block->screen_layout = memsensors::screen_layout;
        block->screen_size = sizeof(memsensors::PortBlock);
        memset(block->reserved, 0, sizeof(block->reserved));

        memsensors::FanBlock* fans = &section->fans;
        fans->magic = memsensors::fan_magic;
        fans->chip = chip_id;
        fans->port = ec_port;
        fans->tick = fan_tick;
        fans->status = uint32_t(fan_status);
        // Speeds only once they have been read in full: a busy bus before the first read publishes none
        uint32_t n = chip_found && part
                && (fan_status == memsensors::FanStatus::Ok || (fan_status == memsensors::FanStatus::BusBusy && fans_read))
            ? part->fans : 0;
        if (n > memsensors::max_fans)
            n = memsensors::max_fans;
        fans->count = uint8_t(n);
        fans->cpu = cpu_index < n ? cpu_index : memsensors::no_cpu_fan;
        fans->extras = memsensors::fan_extras;
        fans->pump = pump_index < n ? pump_index : memsensors::no_index;
        for (uint32_t i = 0; i < memsensors::max_fans; i++) {
            fans->rpm[i] = i < n ? rpm[i] : memsensors::no_rpm;
            fans->percent[i] = i < n ? percent[i] : memsensors::no_percent;
        }
        // The temperature inputs come in the same burst as the speeds, so they stand and fall with them
        uint32_t t = n && part->temps <= memsensors::max_temps ? part->temps : 0;
        fans->temps = uint8_t(t);
        fans->cpu_temp = cpu_temp_index < t ? cpu_temp_index : memsensors::no_index;
        for (uint32_t i = 0; i < memsensors::max_temps; i++)
            fans->temp[i] = i < t ? temp[i] : memsensors::no_temp;
        fans->temp_enable = temp_enable;
        fans->temp_ifsel = temp_ifsel;
        memset(fans->reserved, 0, sizeof(fans->reserved));
        full->port = screen.Block();
        MemoryBarrier();
        InterlockedIncrement(seq); // even
    }

    void PublishMemory(memsensors::Status status, bool fresh)
    {
        mem_status = status;
        if (fresh)
            last_tick = GetTickCount64();
        else if (status != memsensors::Status::BusBusy)
            last_tick = GetTickCount64(); // a state, not a reading: the count says there's nothing
        Write();
    }

    void PublishFans(memsensors::FanStatus status, bool fresh)
    {
        fan_status = status;
        if (fresh || status != memsensors::FanStatus::BusBusy)
            fan_tick = GetTickCount64(); // when busy, the last speeds stand until they go stale
        Write();
    }

    /// PawnIO's library, from its administrators-only folder; shared by both readings
    bool LoadPawnIO(const std::wstring& pf)
    {
        if (!lib) {
            std::wstring path = pf + L"\\PawnIO\\PawnIOLib.dll";
            if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
                return false;
            // Loaded by the final path the check judged, never by the path it started from
            pathtrust::Result trust = pathtrust::CheckFile(path);
            if (!trust.ok || trust.final_path.empty())
                return false;
            lib = LoadLibraryExW(trust.final_path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!lib)
                return false;
        }
        open = reinterpret_cast<open_t>(reinterpret_cast<void*>(GetProcAddress(lib, "pawnio_open")));
        load = reinterpret_cast<load_t>(reinterpret_cast<void*>(GetProcAddress(lib, "pawnio_load")));
        execute = reinterpret_cast<exec_t>(reinterpret_cast<void*>(GetProcAddress(lib, "pawnio_execute")));
        return open && load && execute;
    }

    /// A PawnIO module by file name: beside this program, else OpenRGB's copy; each only from a
    /// place that administrators alone can change, read by the final path the check judged
    static std::vector<uint8_t> ReadModule(const std::wstring& pf, const wchar_t* file)
    {
        std::vector<uint8_t> blob;
        wchar_t own[MAX_PATH] = {};
        DWORD n = GetModuleFileNameW(nullptr, own, MAX_PATH);
        std::wstring own_dir = n && n < MAX_PATH ? DirectoryOf(own) : std::wstring();
        for (const std::wstring& path : { own_dir.empty() ? std::wstring() : own_dir + L"\\" + file, pf + L"\\OpenRGB\\" + file }) {
            if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
                continue;
            pathtrust::Result trust = pathtrust::CheckFile(path);
            if (!trust.ok || trust.final_path.empty())
                continue;
            if (ReadSmallFile(trust.final_path, blob, 1 << 20))
                break;
            blob.clear();
        }
        return blob;
    }

    /// PawnIO's library, the SMBus module and the bus mutex; all from administrators-only places
    memsensors::Status Init()
    {
        std::wstring pf = ProgramFiles();
        if (pf.empty() || !LoadPawnIO(pf))
            return memsensors::Status::NoPawnIO;
        // The SMBus module (AMD chipsets)
        std::vector<uint8_t> blob = ReadModule(pf, L"SmbusPIIX4.bin");
        if (blob.empty())
            return memsensors::Status::NoModule;
        HANDLE h = nullptr;
        if (FAILED(open(&h)) || !h)
            return memsensors::Status::PawnIORefused;
        if (FAILED(load(h, blob.data(), blob.size()))) {
            CloseHandle(h);
            return memsensors::Status::NoModule;
        }
        HANDLE m = OpenSharedMutex(L"Global\\Access_SMBUS.HTP.Method");
        if (!m) {
            // Never touch the bus without it: another program may be mid-transaction
            CloseHandle(h);
            return memsensors::Status::NoMutex;
        }
        pawn = h;
        bus_mutex = m;
        next_probe = 0;
        return memsensors::Status::Ok;
    }

    bool ReadByte(unsigned addr, unsigned reg, unsigned& value)
    {
        ULONG64 in[4] = { addr, 1 /* read */, reg, 2 /* byte data */ };
        ULONG64 out[2] = {};
        SIZE_T ret = 0;
        if (FAILED(execute(pawn, "ioctl_smbus_xfer", in, 4, out, 2, &ret)))
            return false;
        value = unsigned(out[0] & 0xFF);
        return true;
    }

    /// Looks for the modules' temperature sensors (holding the bus mutex)
    void Probe()
    {
        if (!TakeBusMutex(bus_mutex, 500)) {
            PublishMemory(memsensors::Status::BusBusy, false);
            next_probe = GetTickCount64() + 5000;
            return;
        }
        modules.clear();
        for (unsigned addr = 0x50; addr <= 0x57; addr++) {
            unsigned mr0 = 0, mr1 = 0;
            if (ReadByte(addr, 0x00, mr0) && ReadByte(addr, 0x01, mr1) && mr0 == 0x51 && mr1 == 0x18)
                modules.push_back(uint8_t(addr));
        }
        ReleaseMutex(bus_mutex);
        for (auto& t : tenths)
            t = memsensors::no_reading;
        PublishMemory(modules.empty() ? memsensors::Status::NoSensors : memsensors::Status::Ok, false);
    }

    /// Every module's temperature (holding the bus mutex)
    void ReadAll()
    {
        if (!TakeBusMutex(bus_mutex, 500)) {
            PublishMemory(memsensors::Status::BusBusy, false); // the last readings stand until they go stale
            return;
        }
        for (size_t i = 0; i < modules.size() && i < memsensors::max_modules; i++) {
            unsigned lo = 0, hi = 0;
            if (!ReadByte(modules[i], 0x31, lo) || !ReadByte(modules[i], 0x32, hi)) {
                tenths[i] = memsensors::no_reading;
                continue;
            }
            int raw = int(((hi & 0x1F) << 8 | lo) >> 2); // 11-bit two's complement, quarter degrees
            if (raw & 0x400)
                raw -= 0x800;
            int t = raw >= 0 ? (raw * 10 + 2) / 4 : -((-raw * 10 + 2) / 4);
            tenths[i] = t < memsensors::min_tenths || t > memsensors::max_tenths ? memsensors::no_reading : int16_t(t);
        }
        ReleaseMutex(bus_mutex);
        PublishMemory(memsensors::Status::Ok, true);
    }

    // ---- The fans ----

    /// PawnIO's library, the LPC module and the ISA bus mutex; all from administrators-only places
    memsensors::FanStatus FanInit()
    {
        std::wstring pf = ProgramFiles();
        if (pf.empty() || !LoadPawnIO(pf))
            return memsensors::FanStatus::NoPawnIO;
        std::vector<uint8_t> blob = ReadModule(pf, L"LpcIO.bin");
        if (blob.empty())
            return memsensors::FanStatus::NoModule;
        HANDLE h = nullptr;
        if (FAILED(open(&h)) || !h)
            return memsensors::FanStatus::PawnIORefused;
        if (FAILED(load(h, blob.data(), blob.size()))) {
            CloseHandle(h);
            return memsensors::FanStatus::ModuleRefused;
        }
        // The Super I/O chip is shared through this mutex (LibreHardwareMonitor's Mutexes.cs, and
        // the one LpcIO's own comments name); never touched without it
        HANDLE m = OpenSharedMutex(L"Global\\Access_ISABUS.HTP.Method");
        if (!m) {
            CloseHandle(h);
            return memsensors::FanStatus::NoMutex;
        }
        fan_pawn = h;
        isa_mutex = m;
        next_detect = 0;
        return memsensors::FanStatus::Ok;
    }

    bool Lpc(const char* ioctl, std::initializer_list<ULONG64> in, ULONG64* out = nullptr)
    {
        ULONG64 args[2] = {};
        size_t n = 0;
        for (ULONG64 v : in)
            if (n < 2)
                args[n++] = v;
        ULONG64 result[1] = {};
        SIZE_T ret = 0;
        if (FAILED(execute(fan_pawn, ioctl, n ? args : nullptr, n, out ? result : nullptr, out ? 1 : 0, &ret)))
            return false;
        if (out)
            *out = result[0];
        return true;
    }
    bool PortOut(unsigned port, unsigned value) { return Lpc("ioctl_pio_outb", { port, value }); }
    bool PortIn(unsigned port, unsigned& value)
    {
        ULONG64 v = 0;
        if (!Lpc("ioctl_pio_inb", { port }, &v))
            return false;
        value = unsigned(v & 0xFF);
        return true;
    }
    bool ConfigIn(unsigned reg, unsigned& value)
    {
        ULONG64 v = 0;
        if (!Lpc("ioctl_superio_inb", { reg }, &v))
            return false;
        value = unsigned(v & 0xFF);
        return true;
    }
    bool ConfigInWord(unsigned reg, unsigned& value)
    {
        ULONG64 v = 0;
        if (!Lpc("ioctl_superio_inw", { reg }, &v))
            return false;
        value = unsigned(v & 0xFFFF);
        return true;
    }
    /// The one configuration register written: 0x07, which logical device the next reads address
    bool SelectDevice(unsigned ldn) { return Lpc("ioctl_superio_outb", { 0x07, ldn }); }

    /// ITE's configuration mode on 0x2E, entered with its key and left through its configuration
    /// control register (LibreHardwareMonitor's IT87Enter / IT87Exit). `sent` says whether any
    /// byte of the key reached the chip, so that a key cut short is still followed by the exit.
    bool EnterConfig(bool& sent)
    {
        sent = PortOut(0x2E, 0x87);
        return sent && PortOut(0x2E, 0x01) && PortOut(0x2E, 0x55) && PortOut(0x2E, 0x55);
    }
    void ExitConfig()
    {
        PortOut(0x2E, 0x02);
        PortOut(0x2F, 0x02);
    }

    /// One environment controller register: its index to base+5, the value from base+6, and the
    /// index read back to see that the controller really answered (the IT8688E doesn't echo it)
    bool ControllerIn(unsigned reg, unsigned& value)
    {
        unsigned echo = 0;
        if (!PortOut(ec_port + 5u, reg) || !PortIn(ec_port + 6u, value) || !PortIn(ec_port + 5u, echo))
            return false;
        return echo == reg || chip_id == 0x8688;
    }

    void GiveUp(memsensors::FanStatus status)
    {
        // Nothing to read on this PC: the chip is not looked at again until the helper starts
        // again (the next start of Windows, or switching the setting off and on)
        CloseHandle(fan_pawn);
        fan_pawn = nullptr;
        fan_given_up = true;
        PublishFans(status, false);
    }

    /* Finds the chip at 0x2E and its environment controller, holding the ISA bus mutex. The only
     * writes are the ones finding it takes, as LibreHardwareMonitor makes them: the configuration
     * key, the logical device select (by this code and by the module's ioctl_find_bars, which
     * also tells the module which ports it may let through), the exit (0xAA for another maker's
     * chip, see below), and register indexes. The device select is put back to what it was. */
    void Detect()
    {
        IsaBurst bus(isa_mutex, 100);
        if (!bus) {
            next_detect = GetTickCount64() + 5000;
            PublishFans(memsensors::FanStatus::BusBusy, false);
            return;
        }
        unsigned id = 0;
        bool key_sent = false;
        bool entered = Lpc("ioctl_select_slot", { 0 }) && EnterConfig(key_sent);
        bool ok = entered && ConfigInWord(0x20, id);
        chip_id = ok ? uint16_t(id) : 0;
        part = nullptr;
        for (const ItePart& p : kIteParts)
            if (ok && p.id == id)
                part = &p;
        if (!part) {
            /* Configuration mode is left on every path. Another maker's chip that answered gets
             * 0xAA, the exit of SMSC/Microchip, Winbond, Nuvoton and Fintek parts: the ITE key's
             * 0x55 bytes are the SMSC enter key, and LibreHardwareMonitor's own detection ends with
             * that byte too; ITE's exit (register 0x02) would mean something else to it. Otherwise,
             * once any byte of the key was sent (an ITE chip this helper doesn't read, nothing
             * answering, or an id read that failed), ITE's exit, as LibreHardwareMonitor leaves an
             * ITE chip; a chip the key did not put into configuration mode ignores it. */
            bool other_maker = ok && id != 0 && id != 0xFFFF && id >> 8 != 0x86 && id >> 8 != 0x87;
            if (other_maker)
                PortOut(0x2E, 0xAA);
            else if (key_sent)
                ExitConfig();
            bus.Release();
            GiveUp(ok && id != 0 && id != 0xFFFF ? memsensors::FanStatus::UnknownChip : memsensors::FanStatus::NoChip);
            return;
        }
        unsigned ldn = 0, base = 0, verify = 0;
        bool have_ldn = ConfigIn(0x07, ldn);
        ok = Lpc("ioctl_find_bars", {}) && SelectDevice(0x04) && ConfigInWord(0x60, base);
        /* LibreHardwareMonitor reads the base again 1 ms later. Spun on the performance counter,
         * not slept: Sleep(1) can last a whole timer tick (about 15 ms), longer than the 10 ms
         * FanControl waits for this bus; and the bus can't be let go for the wait, because the
         * chip is in configuration mode until the exit below. */
        LARGE_INTEGER freq {}, start {}, now {};
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
        do
            QueryPerformanceCounter(&now);
        while (now.QuadPart - start.QuadPart < freq.QuadPart / 1000);
        ok = ok && ConfigInWord(0x60, verify);
        if (have_ldn)
            SelectDevice(ldn);
        ExitConfig();
        ok = ok && base == verify && base >= 0x100 && (base & 0xF007) == 0;
        ec_port = ok ? uint16_t(base) : 0;
        // The controller's own checks (IT87XX.cs): ITE's vendor id, and bit 4 of its configuration
        unsigned vendor = 0, config = 0, modes = 0;
        ok = ok && ControllerIn(0x58, vendor) && (vendor == 0x90 || vendor == 0x7F) && ControllerIn(0x00, config) && (config & 0x10)
            && ControllerIn(0x0C, modes);
        /* Which kind of sensor feeds each temperature input, for the log: register 0x51 (thermal
         * diode, thermistor, or which input takes PECI / AMD SB-TSI) and register 0x0A (PECI or
         * SB-TSI), as Linux's it87 driver reads them (get_temp_type). Read once; nothing hangs on them. */
        unsigned enable = 0, ifsel = 0;
        if (ok && ControllerIn(0x51, enable) && ControllerIn(0x0A, ifsel)) {
            temp_enable = uint8_t(enable);
            temp_ifsel = uint8_t(ifsel);
        }
        bus.Release();
        if (!ok) {
            GiveUp(memsensors::FanStatus::NoController);
            return;
        }
        // Tachometers 4 to 6 count only when their 16-bit mode is on (register 0x0C)
        for (auto& off : fan_off)
            off = false;
        if (part->fans >= 5) {
            fan_off[3] = !(modes & 0x10);
            fan_off[4] = !(modes & 0x20);
        }
        if (part->fans >= 6)
            fan_off[5] = !(modes & 0x04);
        /* Which header and input is what (kBoards). The CPU fan header is the first tachometer on
         * every ITE board LibreHardwareMonitor names but two, so a board missing from the table
         * gets that; its CPU input and second CPU header stay unknown. */
        std::wstring maker = BoardName(L"BaseBoardManufacturer"), board = BoardName(L"BaseBoardProduct");
        cpu_index = 0;
        pump_index = cpu_temp_index = memsensors::no_index;
        controls_unpaired = false;
        for (const BoardEntry& e : kBoards)
            if (!board.empty() && board == e.product && IsMaker(maker, e.maker)) {
                cpu_index = uint8_t(e.cpu_fan);
                pump_index = e.pump >= 0 ? uint8_t(e.pump) : memsensors::no_index;
                cpu_temp_index = e.cpu_temp >= 0 ? uint8_t(e.cpu_temp) : memsensors::no_index;
                controls_unpaired = e.controls_unpaired;
                break;
            }
        chip_found = true;
        fans_read = false; // nothing is published as a speed before the first full read
    }

    /// A fan control's current value in percent, or no_percent: what LibreHardwareMonitor's
    /// IT87XX.Update reads for its Controls. Reads only.
    uint8_t ControlPercent(uint32_t i)
    {
        unsigned control = 0, duty = 0;
        if (!ControllerIn(part->alt_regs ? kControlAlt[i] : kControl[i], control))
            return memsensors::no_percent;
        if (control & 0x80)
            return memsensors::no_percent; // the chip's own automatic control: not reported (as in LibreHardwareMonitor)
        if (!part->duty_regs)
            return uint8_t(((control & 0x7F) * 100 + 63) / 127); // 7-bit value, rounded
        if (!ControllerIn(kDuty[i], duty))
            return memsensors::no_percent;
        return uint8_t((duty * 100 + 127) / 255); // 8-bit duty, rounded
    }

    /// Every tachometer of the chip found, the fan controls' values and the temperature inputs
    /// (holding the ISA bus mutex): reads only
    void ReadFans()
    {
        IsaBurst bus(isa_mutex, 50);
        if (!bus) {
            PublishFans(memsensors::FanStatus::BusBusy, false);
            return;
        }
        // On the chips with an ON/OFF mode, which of fan outputs 1-3 are in it (once a burst)
        unsigned main_control = 0;
        bool main_control_read = !part->on_off || ControllerIn(kFanMainControl, main_control);
        for (uint32_t i = 0; i < memsensors::max_fans; i++) {
            rpm[i] = memsensors::no_rpm;
            percent[i] = memsensors::no_percent;
            if (i >= part->fans || fan_off[i])
                continue;
            unsigned lo = 0, hi = 0;
            uint8_t low_reg = i == 5 && part->alt_regs ? 0x93 : kTachLow[i];
            uint8_t high_reg = i == 5 && part->alt_regs ? 0x94 : kTachHigh[i];
            if (!ControllerIn(low_reg, lo) || !ControllerIn(high_reg, hi))
                continue;
            // LibreHardwareMonitor's formula: 1.35 MHz over twice the count; all ones is a stopped
            // fan, a count this small is no fan at all
            unsigned count = lo | hi << 8;
            if (count == 0xFFFF)
                rpm[i] = 0;
            else if (count > 0x3F)
                rpm[i] = uint16_t((1350000u + count) / (2u * count));
            // Its control, numbered as the tachometer is (as the board table pairs them); none for
            // an output in ON/OFF mode (full speed), or when register 0x13 couldn't be read
            bool full_speed = part->on_off && i < 3 && (!main_control_read || !(main_control & (1u << i)));
            if (i < part->controls && !controls_unpaired && !full_speed)
                percent[i] = ControlPercent(i);
        }
        // Each input a signed byte in degrees; above 0 and below 127 counts (IT87XX.Update)
        for (uint32_t i = 0; i < memsensors::max_temps; i++) {
            temp[i] = memsensors::no_temp;
            unsigned v = 0;
            if (i < part->temps && ControllerIn(kTempBase + i, v)) {
                int t = int8_t(uint8_t(v));
                if (t >= memsensors::min_temp && t <= memsensors::max_temp)
                    temp[i] = int8_t(t);
            }
        }
        bus.Release();
        fans_read = true;
        PublishFans(memsensors::FanStatus::Ok, true);
    }
};

/// The boundary of the private namespace (see MemorySensors.h): its name and the SYSTEM SID
HANDLE MakeBoundary()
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

int Run()
{
    /* The section goes in a private namespace that only SYSTEM can create (its boundary holds
     * the SYSTEM SID, and Windows creates a namespace only for a caller whose token holds every
     * boundary SID), so no user can squat its names. Interactive users may only look names up
     * in the namespace (query and traverse), never create anything in it; the section is for
     * SYSTEM and administrators only, readable by the signed-in users. Objects made by SYSTEM
     * without a label count as medium integrity with no write-up, which still lets the tray
     * (medium, in its own session) open both for reading; the access lists give no user write.
     * The namespace is not tied to a session: its boundary holds no session SID. */
    PSECURITY_DESCRIPTOR namespace_sd = nullptr, section_sd = nullptr, instance_sd = nullptr;
    auto free_sds = [&] {
        LocalFree(namespace_sd);
        LocalFree(section_sd);
        LocalFree(instance_sd);
    };
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;0x00020003;;;BA)(A;;0x00020003;;;IU)",
                                                              SDDL_REVISION_1, &namespace_sd, nullptr)
        || !ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x00020004;;;IU)", SDDL_REVISION_1,
                                                                 &section_sd, nullptr)
        || !ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)", SDDL_REVISION_1, &instance_sd, nullptr)) {
        free_sds();
        return exit_section;
    }
    HANDLE boundary = MakeBoundary();
    if (!boundary) {
        free_sds();
        return exit_section;
    }
    /* One copy at a time. The namespace alone can't be the lock: the task's Stop ends a copy
     * without closing anything, and the namespace stays openable for as long as anyone holds a
     * handle to it or to the section in it (the tray, until the block goes stale, or any user,
     * who may open it at leisure and never close it). So each copy also holds the mutex
     * `Instance` in the namespace for as long as it runs; only SYSTEM may open it, so no user
     * can hold it or make it. A copy that finds the namespace already there checks that mutex:
     * held, another copy is running and this one leaves; free or abandoned (or never made), the
     * old copy is gone, so this one destroys the old namespace, which takes it out of Windows'
     * table even while others still hold handles to it, and makes a fresh one. A namespace that
     * exists but can't be opened is on its way out: tried again for up to two minutes. */
    static const wchar_t instance_name[] = L"Lightswitch.MemorySensors\\Instance";
    SECURITY_ATTRIBUTES namespace_sa = { sizeof(namespace_sa), namespace_sd, FALSE };
    HANDLE ns = nullptr;
    for (int attempt = 0;; attempt++) {
        ns = CreatePrivateNamespaceW(&namespace_sa, boundary, memsensors::namespace_prefix);
        if (ns)
            break;
        bool exists = GetLastError() == ERROR_ALREADY_EXISTS;
        if (!exists || attempt >= 24) {
            DeleteBoundaryDescriptor(boundary);
            free_sds();
            return exists ? exit_running : exit_section;
        }
        HANDLE other = OpenPrivateNamespaceW(boundary, memsensors::namespace_prefix);
        if (other) {
            // Only SYSTEM can have made it: is the copy that made it still alive?
            HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, instance_name);
            DWORD w = m ? WaitForSingleObject(m, 0) : WAIT_ABANDONED;
            if (m) {
                if (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED)
                    ReleaseMutex(m);
                CloseHandle(m);
            }
            if (w == WAIT_TIMEOUT) { // a live copy holds it
                ClosePrivateNamespace(other, 0);
                DeleteBoundaryDescriptor(boundary);
                free_sds();
                return exit_running;
            }
            if (!m && attempt == 0) {
                // No mutex yet: a copy may be starting this very moment; look once more shortly
                ClosePrivateNamespace(other, 0);
                Sleep(1000);
                continue;
            }
            ClosePrivateNamespace(other, PRIVATE_NAMESPACE_FLAG_DESTROY);
            continue;
        }
        Sleep(5000);
    }
    // ns and instance stay open for the life of the process (never closed, also on the error
    // returns below): closing ns would let no reader open the namespace, and instance is how a
    // later copy tells that this one is still running
    DeleteBoundaryDescriptor(boundary);
    SECURITY_ATTRIBUTES instance_sa = { sizeof(instance_sa), instance_sd, FALSE };
    HANDLE instance = CreateMutexW(&instance_sa, TRUE, instance_name);
    if (!instance || GetLastError() == ERROR_ALREADY_EXISTS) {
        free_sds();
        return exit_running;
    }
    SECURITY_ATTRIBUTES section_sa = { sizeof(section_sa), section_sd, FALSE };
    // The whole section (memory block, fan block, screen port block); a tray from before the fan
    // block maps only the first 64 bytes of it, one from before the port block the first 128, and
    // those are laid out as they always were
    HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, &section_sa, PAGE_READWRITE, 0, sizeof(memsensors::FullSection),
                                        memsensors::section_name);
    DWORD err = GetLastError();
    free_sds();
    if (!section)
        return exit_section;
    if (err == ERROR_ALREADY_EXISTS) {
        CloseHandle(section);
        return exit_running;
    }
    auto* view = static_cast<memsensors::FullSection*>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, sizeof(memsensors::FullSection)));
    if (!view)
        return exit_section;
    memset(view, 0, sizeof(*view));
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    Reader reader(view);
    reader.Loop(); // until the task is stopped
    return exit_ok;
}

/// look: what the screen's port reset would act on right now, and why. Reads the device tree only.
int LookAtScreenPort()
{
    screenport::Look look = screenport::Find(true);
    Print(L"Universal Screen USB port reset: a look at Windows' device tree (nothing is changed)");
    for (const std::wstring& line : look.notes)
        Print(L"  " + line);
    if (!look.target) {
        Print(look.back ? L"Would do: nothing (the screen is on USB)" : L"Would do: nothing (no port of the screen to reset)");
        return exit_ok;
    }
    // (from the helper's memory: Windows no longer lists the screen, only what is on its last port)
    const wchar_t* kind = look.from_memory
        ? (look.target.kind == memsensors::PortCase::FailedOnPort
               ? L"case A, a failed device on the port where the screen's hub was last seen; Windows no longer lists the screen itself"
               : L"case A, a failed hub with the screen's hub's ids on the port where it was last seen; Windows no longer lists the screen itself")
        : look.target.kind == memsensors::PortCase::FailedOnPort ? L"case A, a failed device on the screen's port"
        : look.target.kind == memsensors::PortCase::FailedHub    ? L"case A, the screen's hub failed"
                                                                 : L"case B, the LCD gone from the screen's running hub";
    const wchar_t* hub = look.target.hub_kind == memsensors::PortHub::RootHub ? L"root hub"
        : look.target.hub_kind == memsensors::PortHub::ScreenHub             ? L"the screen's hub"
                                                                             : L"hub";
    Print(std::wstring(L"Would reset: port ") + std::to_wstring(look.target.port) + L" of " + hub + L" " + look.target.hub + L" for "
          + look.target.device + L" (" + kind + L")");
    Print(std::wstring(L"  Windows re-enumerated that hub or its controller in the last two minutes: ")
          + (screenport::RecentlyReset(look.target, 2 * 60 * 1000) ? L"yes (it would wait)" : L"no"));
    Print(look.target.kind == memsensors::PortCase::LcdGone
              ? L"  When: once the LCD has been gone 60 s; then 1, 5 and 15 min and hourly after the first, at most 27 in 24 h"
              : L"  When: once it has been failed 15 s; then 1, 5 and 15 min and hourly after the first, at most 27 in 24 h");
    return exit_ok;
}

} // namespace

int APIENTRY wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ LPWSTR command_line, _In_ int)
{
    // Before anything can load a DLL: System32 only, and no current-folder searches
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetDllDirectoryW(L"");
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    std::wstring sys = SystemDirectory();
    if (!sys.empty())
        SetCurrentDirectoryW(sys.c_str());

    // The command line is exactly one of four fixed words
    std::wstring verb = command_line ? command_line : L"";
    while (!verb.empty() && (verb.back() == L' ' || verb.back() == L'\t'))
        verb.pop_back();
    while (!verb.empty() && (verb.front() == L' ' || verb.front() == L'\t'))
        verb.erase(0, 1);
    if (verb != L"run" && verb != L"install" && verb != L"uninstall" && verb != L"look") {
        Say(L"usage: lsw-sensors run | install | uninstall | look");
        return exit_usage;
    }
    if (verb == L"look")
        return LookAtScreenPort(); // reads only: no rights needed
    if (!IsElevated()) {
        Say(L"needs administrator rights");
        return exit_not_elevated;
    }
    if (verb == L"uninstall")
        return Uninstall(); // removing needs no trust in this copy's folder
    pathtrust::Result trust = pathtrust::CheckOwnImage();
    if (!trust.ok) {
        Say(L"refused: " + trust.problem);
        return exit_untrusted;
    }
    if (verb == L"install")
        return Install(trust.final_path);
    return Run();
}
