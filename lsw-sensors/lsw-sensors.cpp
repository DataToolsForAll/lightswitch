// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* lsw-sensors: the one part of Lightswitch that runs with administrator rights.
 *
 * It reads the mainboard's sensors and publishes them in a 192-byte block that the tray program
 * reads (layout: common/MemorySensors.h):
 *   - the memory modules' temperature sensors on the SMBus (memory-temps.cpp: DDR5's, and DDR4's
 *     where a module has one);
 *   - the mainboard's Super I/O chip, an ITE or a Nuvoton one (superio.cpp): its fan tachometers, the
 *     current value of its fan controls (each fan's PWM duty, as a percentage) and its temperature
 *     inputs, the CPU's among them. No fan control, PWM or configuration value is written for a
 *     reading; finding the chip writes only what finding it takes, as LibreHardwareMonitor does
 *     (its configuration key and exit, the logical device select, and register indexes), and the
 *     device select is put back;
 *   - the CPU's own temperature, only where that chip doesn't have it and a module for it is there.
 * Everything goes through PawnIO and its signed modules (pawnio.cpp), holding the bus mutex the
 * other monitoring programs use, and each reading works without the others.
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
 *   fans-unlock, fans-lock                    let fan control be used, and take that back
 *   fans-board, fans-quieter, fans-cooler     who runs the fans; the last two only when unlocked
 *   fans-status                               what fan control does now (reads only, no rights needed)
 *   fans-service, fans-worker                 its processes; started by Windows and by the first one
 *
 * Fan control (fan-service.cpp, fan-process.h, fan-control.h) is locked until an administrator runs
 * fans-unlock: before that no value of the chip that sets a fan is ever written. Unlocked and switched on,
 * a service sets the case fans' and the CPU fan's speed on mainboards whose headers are known, never a
 * pump's, and gives them back to the board when it stops, crashes or is ended.
 *
 * What it does not do, by design: read anything from HKEY_CURRENT_USER, from the environment
 * or from a folder a user can write (it reads the mainboard's name from HKLM\HARDWARE, which only
 * Windows writes); take any other input; write any file; open a window; touch the network. COM is used only by install and uninstall, for the Task Scheduler, from
 * ole32.dll loaded by its System32 path (an elevated process ignores per-user COM
 * registrations); `run` loads no COM, no shell and nothing from a user profile.
 *
 * Before install and run it checks, from the permissions Windows enforces, that its own file and
 * every folder above it can be changed by administrators only (common/PathTrust.h), and refuses
 * otherwise. PawnIO's library and its modules are checked the same way before use. */

#include "MemorySensors.h"
#include "PathTrust.h"
#include "fan-service.h"
#include "memory-temps.h"
#include "pawnio.h"
#include "screen-port.h"
#include "superio.h"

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
#include <cstring>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace {

/// Exit codes (the tray turns them into a sentence)
enum Exit : int
{
    exit_ok = 0,
    exit_usage = 2,           ///< not one of the verbs
    exit_not_elevated = 3,    ///< install/uninstall/run without administrator rights
    exit_untrusted = 4,       ///< this program's folder can be changed by non-administrators
    exit_scheduler = 5,       ///< the Task Scheduler refused
    exit_running = 6,         ///< run: another copy holds the namespace and the section
    exit_section = 7,         ///< run: the namespace or the section couldn't be made
    exit_setting = 8,         ///< the HKLM value couldn't be written or deleted (install: the task is removed again)
    exit_setting_task = 9,    ///< install: the HKLM value couldn't be written, and the task couldn't be removed again
    exit_fans_locked = 10,    ///< fan control: "fans-unlock" first
    exit_fans_none = 11,      ///< fan control: no fan of this PC can be taken
    exit_fans_service = 12,   ///< fan control: its service couldn't be made, started or removed
    exit_fans_sensors = 13,   ///< fan control: "install" first
    exit_fans_kept = 14,      ///< fan control: the chip didn't answer, the fans may not be given back yet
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

/// Ends and deletes the task, whoever made it. True when none is left
bool TakeTaskAway(Com& com, Scheduler& ts)
{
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
    return (SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) && TaskGone(com, ts);
}

int ExitFor(fans::Outcome outcome)
{
    using fans::Outcome;
    switch (outcome) {
    case Outcome::Done: return exit_ok;
    case Outcome::Locked: Say(L"fan control is locked (lsw-sensors fans-unlock)"); return exit_fans_locked;
    case Outcome::SensorsOff: Say(L"switch on Memory temperatures and CPU fan in Lightswitch first (lsw-sensors install)"); return exit_fans_sensors;
    case Outcome::NothingToTake: return exit_fans_none;
    case Outcome::ServiceFailed: Say(L"the fans' service could not be made, started or removed"); return exit_fans_service;
    case Outcome::NotGivenBack: Say(L"the chip did not answer: the fans may still run as Lightswitch set them. Restart the PC to be sure."); return exit_fans_kept;
    case Outcome::NotSaved: Say(L"the setting could not be written"); return exit_setting;
    }
    return exit_setting;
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
        /* Made anew, never written over: anybody who may use the PC can make a task of this name beforehand,
         * and one that is only changed keeps its owner and their rights over it. */
        if (!TakeTaskAway(com, ts))
            Say(L"a task of this name is there and can't be removed");
        HRESULT hr = ts.root->RegisterTaskDefinition(name, def, TASK_CREATE, user, empty, TASK_LOGON_SERVICE_ACCOUNT,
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
    // Fan control, when it was in use before an upgrade took it away
    return ExitFor(fans::Resume(exe));
}

/// The task and its setting. The fans were given back before this.
int RemoveTask()
{
    Com com;
    Scheduler ts;
    int result = exit_ok;
    if (com.Load() && ts.Open(com)) {
        if (!TakeTaskAway(com, ts)) {
            Say(L"removing the task failed, or it is still there");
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

int Uninstall()
{
    // The fans first, while everything that could give them back is still there
    const fans::Outcome given_back = fans::Suspend();
    const int result = RemoveTask();
    return result != exit_ok ? result : ExitFor(given_back);
}

// ---------------------------------------------------------------------------
// run: the reader

/* Reads the sensors and publishes them, and looks after the Universal Screen's USB port. The
 * modules and the chip are found and read by memory-temps.cpp and superio.cpp, over the buses of
 * pawnio.cpp; each works without the other. */
class Reader
{
public:
    explicit Reader(memsensors::FullSection* out) : full(out), section(&out->sensors), amd(sensors::IsAmdCpu()) { }

    void Loop()
    {
        fan_tick = GetTickCount64();
        screen.Tick(GetTickCount64());
        PublishMemory(memsensors::Status::Starting, false);
        for (;;) {
            uint64_t now = GetTickCount64();
            // The memory modules, as they always were
            if (!smbus && now >= next_init) {
                next_init = now + 60000;
                memsensors::Status s = Init();
                if (s != memsensors::Status::Ok)
                    PublishMemory(s, false);
            }
            if (smbus && modules.empty() && now >= next_probe) {
                next_probe = now + 60000;
                Probe();
            }
            if (smbus && !modules.empty())
                ReadAll();
            else if (mem_status != memsensors::Status::BusBusy)
                PublishMemory(mem_status, false); // a state, kept fresh like the fans' below
            // The CPU, once a round, for as long as its sensor is needed
            cpu_degrees = cpu ? cpu->Read() : -1;
            // Then the fans, on their own PawnIO handle and their own bus: either works without the other
            now = GetTickCount64();
            if (!lpc && !fan_given_up && now >= next_fan_init) {
                next_fan_init = now + 60000;
                memsensors::FanStatus s = FanInit();
                if (s != memsensors::FanStatus::Ok)
                    PublishFans(s, false);
            }
            if (lpc && !chip_found && now >= next_detect)
                Detect();
            if (lpc && chip_found)
                ReadFans();
            else if (fan_status != memsensors::FanStatus::BusBusy)
                PublishFans(fan_status, false); // a state, kept fresh so the tray can tell it from a stopped helper
            // Fans that nobody looks after any more go back to the board (fan-process.h)
            fan_lookout.Round(*fan_host, chip_found ? lpc.get() : nullptr, &chip);
            // And the Universal Screen's USB port (screen-port.cpp)
            screen.Tick(GetTickCount64());
            Write();
            Sleep(5000);
        }
    }

private:
    memsensors::FullSection* full;
    memsensors::Section* section;
    screenport::Screens screen;
    const bool amd;
    const std::wstring maker = sensors::BoardName(L"BaseBoardManufacturer"), product = sensors::BoardName(L"BaseBoardProduct");

    // The memory modules
    std::unique_ptr<sensors::Smbus> smbus;
    std::vector<sensors::MemoryModule> modules;
    int16_t tenths[memsensors::max_modules] = {};
    memsensors::Status mem_status = memsensors::Status::Starting;
    uint64_t last_tick = 0;
    uint64_t next_init = 0, next_probe = 0;

    // The fans
    std::unique_ptr<sensors::Lpc> lpc;
    sensors::SuperIo chip;
    sensors::Readings readings;
    bool chip_found = false, ever_found = false, fan_given_up = false;
    int misses = 0;
    bool fans_read = false; ///< `readings` holds a full read of the chip found
    memsensors::FanStatus fan_status = memsensors::FanStatus::Starting;
    uint64_t fan_tick = 0;
    uint64_t next_fan_init = 0, next_detect = 0;
    const std::unique_ptr<fans::Host> fan_host = fans::RealHost({});
    fans::Lookout fan_lookout;

    // The CPU's own sensor, asked only where the mainboard's chip doesn't have the CPU's temperature
    std::unique_ptr<sensors::CpuSensor> cpu;
    bool cpu_looked_for = false;
    int cpu_degrees = -1;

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
            block->address[i] = i < count ? modules[i].address : 0;
        }
        block->status = uint32_t(mem_status);
        block->fan_layout = memsensors::fan_layout;
        block->fan_size = sizeof(memsensors::FanBlock);
        block->screen_layout = memsensors::screen_layout;
        block->screen_size = sizeof(memsensors::PortBlock);
        memset(block->reserved, 0, sizeof(block->reserved));

        memsensors::FanBlock* fans = &section->fans;
        fans->magic = memsensors::fan_magic;
        fans->chip = chip.id;
        fans->port = chip.port;
        fans->tick = fan_tick;
        fans->status = uint32_t(fan_status);
        // Speeds only once they have been read in full: a busy bus before the first read publishes
        // none, and neither does any other state (the CPU's own sensor needs no chip)
        const bool read = chip_found && fans_read
            && (fan_status == memsensors::FanStatus::Ok || fan_status == memsensors::FanStatus::BusBusy);
        sensors::Readings r = read ? readings : sensors::Readings();
        sensors::AddCpu(r, cpu_degrees);
        fans->count = r.fans;
        fans->cpu = r.cpu;
        fans->extras = memsensors::fan_extras;
        fans->pump = r.pump;
        memcpy(fans->rpm, r.rpm, sizeof(fans->rpm));
        memcpy(fans->percent, r.percent, sizeof(fans->percent));
        fans->temps = r.temps;
        fans->cpu_temp = r.cpu_temp;
        memcpy(fans->temp, r.temp, sizeof(fans->temp));
        fans->temp_enable = r.temp_enable;
        fans->temp_ifsel = r.temp_ifsel;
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

    /// PawnIO's library, the SMBus module and the bus mutex; all from administrators-only places
    memsensors::Status Init()
    {
        sensors::Opened opened;
        smbus = sensors::OpenSmbus(opened);
        next_probe = 0;
        switch (opened) {
        case sensors::Opened::Ok: return memsensors::Status::Ok;
        case sensors::Opened::NoPawnIO: return memsensors::Status::NoPawnIO;
        case sensors::Opened::PawnIORefused: return memsensors::Status::PawnIORefused;
        case sensors::Opened::NoMutex: return memsensors::Status::NoMutex;
        default: return memsensors::Status::NoModule;
        }
    }

    /// Looks for the modules' temperature sensors
    void Probe()
    {
        {
            sensors::Hold bus(*smbus, 500);
            if (bus)
                modules = sensors::FindModules(*smbus);
            else
                next_probe = 0;
        }
        if (!next_probe) {
            PublishMemory(memsensors::Status::BusBusy, false);
            next_probe = GetTickCount64() + 5000;
            return;
        }
        for (auto& t : tenths)
            t = memsensors::no_reading;
        PublishMemory(modules.empty() ? memsensors::Status::NoSensors : memsensors::Status::Ok, false);
    }

    /// Every module's temperature
    void ReadAll()
    {
        bool read = false;
        {
            sensors::Hold bus(*smbus, 500);
            if (bus) {
                for (size_t i = 0; i < modules.size() && i < memsensors::max_modules; i++)
                    tenths[i] = sensors::ReadModule(*smbus, modules[i]);
                read = true;
            }
        }
        // (busy: the last readings stand until they go stale)
        PublishMemory(read ? memsensors::Status::Ok : memsensors::Status::BusBusy, read);
    }

    // ---- The fans ----

    /// PawnIO's library, the LPC module and the ISA bus mutex; all from administrators-only places
    memsensors::FanStatus FanInit()
    {
        sensors::Opened opened;
        lpc = sensors::OpenLpc(opened);
        next_detect = 0;
        switch (opened) {
        case sensors::Opened::Ok: return memsensors::FanStatus::Ok;
        case sensors::Opened::NoPawnIO: return memsensors::FanStatus::NoPawnIO;
        case sensors::Opened::PawnIORefused: return memsensors::FanStatus::PawnIORefused;
        case sensors::Opened::NoModule: return memsensors::FanStatus::NoModule;
        case sensors::Opened::ModuleRefused: return memsensors::FanStatus::ModuleRefused;
        default: return memsensors::FanStatus::NoMutex;
        }
    }

    void Detect()
    {
        memsensors::FanStatus status = memsensors::FanStatus::BusBusy;
        {
            sensors::Hold bus(*lpc, 100);
            if (bus)
                status = chip.Detect(*lpc, maker, product, amd);
        }
        misses = 0;
        fans_read = false; // nothing is published as a speed before the first full read
        chip_found = status == memsensors::FanStatus::Ok;
        ever_found = ever_found || chip_found;
        if (chip_found)
            return;
        next_detect = GetTickCount64() + (status == memsensors::FanStatus::BusBusy ? 5000 : 60000);
        if (status != memsensors::FanStatus::BusBusy && !ever_found) {
            // Nothing to read on this PC: the chip is not looked at again until the helper starts
            // again (the next start of Windows, or switching the setting off and on)
            lpc.reset();
            fan_given_up = true;
            LookForCpu();
        }
        PublishFans(status, false);
    }

    void LookForCpu()
    {
        if (!cpu_looked_for)
            cpu = sensors::OpenCpuSensor(amd);
        cpu_looked_for = true;
        if (cpu && cpu_degrees < 0)
            cpu_degrees = cpu->Read();
    }

    /// Every tachometer of the chip found, the fan controls' values and the temperature inputs
    void ReadFans()
    {
        sensors::Readings now;
        bool held = false, read = false;
        {
            sensors::Hold bus(*lpc, 50);
            held = bool(bus);
            if (held)
                read = chip.Read(*lpc, now);
        }
        if (!held) {
            PublishFans(memsensors::FanStatus::BusBusy, false);
            return;
        }
        if (!read) {
            // Not itself this time: the last speeds stand until they go stale; after three misses it is
            // looked for afresh (a sleep can shut its ports again)
            if (++misses >= 3) {
                chip_found = false;
                next_detect = 0;
                fan_status = memsensors::FanStatus::NoController;
            }
            return;
        }
        misses = 0;
        if (now.cpu_temp == memsensors::no_index)
            LookForCpu();
        readings = now;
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
int LookAtScreenPort(const screenport::Look& look);
int LookAtScreenPort()
{
    Print(L"Universal Screen USB port reset: a look at Windows' device tree (nothing is changed)");
    screenport::Look look = screenport::Find(true);
    const std::vector<std::wstring> pair = screenport::ReadPair();
    if (!screenport::BothKnown(pair, look))
        return LookAtScreenPort(look);
    for (const std::wstring& hub : pair) {
        Print(L"One of this PC's two screens, on the hub " + hub);
        LookAtScreenPort(screenport::Find(true, hub));
    }
    return exit_ok;
}

int LookAtScreenPort(const screenport::Look& look)
{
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

    // The command line is exactly one of these fixed words
    std::wstring verb = command_line ? command_line : L"";
    while (!verb.empty() && (verb.back() == L' ' || verb.back() == L'\t'))
        verb.pop_back();
    while (!verb.empty() && (verb.front() == L' ' || verb.front() == L'\t'))
        verb.erase(0, 1);
    bool known = false;
    for (const wchar_t* word : { L"run", L"install", L"uninstall", L"look", L"fans-unlock", L"fans-lock", L"fans-board", L"fans-quieter", L"fans-cooler", L"fans-status",
                                 L"fans-service", L"fans-worker" })
        known = known || verb == word;
    if (!known) {
        Say(L"usage: lsw-sensors run | install | uninstall | look | fans-unlock | fans-lock | fans-board | fans-quieter | fans-cooler | fans-status");
        return exit_usage;
    }
    if (verb == L"look")
        return LookAtScreenPort(); // reads only: no rights needed
    if (verb == L"fans-status") {
        fans::Status(Print); // the same
        return exit_ok;
    }
    if (!IsElevated()) {
        Say(L"needs administrator rights");
        return exit_not_elevated;
    }
    if (verb == L"uninstall")
        return Uninstall(); // removing needs no trust in this copy's folder
    if (verb == L"fans-board" || verb == L"fans-lock") // nor does giving the fans back
        return ExitFor(verb == L"fans-lock" ? fans::Lock() : fans::Choose(fans::Profile::Board, {}));
    pathtrust::Result trust = pathtrust::CheckOwnImage();
    if (verb == L"fans-service" || verb == L"fans-worker") {
        // A crash ends them at once, without Windows' error report holding them open: the next one gives back
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX | SEM_NOGPFAULTERRORBOX);
        const std::wstring program = trust.ok ? trust.final_path : std::wstring(); // (without: only gives back)
        return verb == L"fans-service" ? fans::RunService(program) : fans::RunWorker(*fans::RealHost(program));
    }
    if (!trust.ok) {
        Say(L"refused: " + trust.problem);
        return exit_untrusted;
    }
    if (verb == L"install")
        return Install(trust.final_path);
    if (verb == L"fans-unlock")
        return ExitFor(fans::Unlock(Print));
    if (verb == L"fans-quieter" || verb == L"fans-cooler") {
        const fans::Outcome outcome = fans::Choose(verb == L"fans-cooler" ? fans::Profile::Cooler : fans::Profile::Quieter, trust.final_path);
        if (outcome == fans::Outcome::NothingToTake)
            Say(L"no fan can be taken now: close other fan programs and try again (fans-unlock says why, fan by fan)");
        return ExitFor(outcome);
    }
    return Run();
}
