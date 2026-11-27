// SPDX-License-Identifier: GPL-3.0-or-later
/* lsw-sensors: the one part of Lightswitch that runs with administrator rights.
 *
 * It reads the DDR5 memory modules' temperature sensors (SPD5118 hubs on the SMBus, through
 * PawnIO with the SMBus module OpenRGB ships) and publishes them in a 64-byte block that the tray
 * program reads (layout: common/MemorySensors.h). Nothing else.
 *
 * Verbs (the whole command line is one of these words; anything else is refused):
 *   run        the reader; started by the scheduled task, as SYSTEM
 *   install    registers the task "Lightswitch memory sensors" (at every sign-in, as SYSTEM,
 *              highest rights), records it in HKLM\SOFTWARE\Lightswitch, starts it now
 *   uninstall  stops and removes the task and the HKLM value
 *
 * What it does not do, by design: read anything from HKEY_CURRENT_USER, from the environment
 * or from a folder a user can write; take any other input; write any file; open a window;
 * touch the network. COM is used only by install and uninstall, for the Task Scheduler, from
 * ole32.dll loaded by its System32 path (an elevated process ignores per-user COM
 * registrations); `run` loads no COM, no shell and nothing from a user profile.
 *
 * Before install and run it checks, from the permissions Windows enforces, that its own file and
 * every folder above it can be changed by administrators only (common/PathTrust.h), and refuses
 * otherwise. PawnIO's library and the SMBus module are checked the same way before use. */

#include "MemorySensors.h"
#include "PathTrust.h"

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
#include <string>
#include <vector>

namespace {

/// Exit codes (the tray turns them into a sentence)
enum Exit : int
{
    exit_ok = 0,
    exit_usage = 2,           ///< not one of the three verbs
    exit_not_elevated = 3,    ///< install/uninstall/run without administrator rights
    exit_untrusted = 4,       ///< this program's folder can be changed by non-administrators
    exit_scheduler = 5,       ///< the Task Scheduler refused
    exit_running = 6,         ///< run: another copy holds the namespace and the section
    exit_section = 7,         ///< run: the namespace or the section couldn't be made
};

// ---------------------------------------------------------------------------
// Small helpers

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
        Com::Str text(com, L"Reads the memory modules' temperatures for Lightswitch's stats page (lsw-sensors.exe). Made by "
                           L"Lightswitch's \"Memory temperatures\" setting; switching that off removes this task.");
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
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Lightswitch", 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key,
                        nullptr)
        == ERROR_SUCCESS) {
        DWORD one = 1;
        RegSetValueExW(key, memsensors::machine_value, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one));
        RegCloseKey(key);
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
        }
    } else {
        result = exit_scheduler;
    }
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Lightswitch", 0, KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key)
        == ERROR_SUCCESS) {
        RegDeleteValueW(key, memsensors::machine_value);
        DWORD subkeys = 1, values = 1;
        RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, &values, nullptr, nullptr, nullptr, nullptr);
        RegCloseKey(key);
        if (!subkeys && !values)
            RegDeleteKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Lightswitch", KEY_WOW64_64KEY, 0);
    }
    if (result == exit_ok)
        Say(L"removed");
    return result;
}

// ---------------------------------------------------------------------------
// run: the reader

/// The shared bus mutex every sensor program on Windows honours. WAIT_ABANDONED (its last owner
/// died holding it) grants ownership just as WAIT_OBJECT_0 does: taken, and released after.
bool TakeBusMutex(HANDLE mutex, DWORD ms)
{
    if (!mutex)
        return false;
    DWORD w = WaitForSingleObject(mutex, ms);
    return w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
}

class Reader
{
public:
    explicit Reader(memsensors::Block* out) : block(out) { }

    ~Reader()
    {
        if (pawn)
            CloseHandle(pawn);
        if (bus_mutex)
            CloseHandle(bus_mutex);
        // PawnIOLib stays loaded until the process ends
    }

    void Loop()
    {
        Publish(memsensors::Status::Starting, false);
        for (;;) {
            uint64_t now = GetTickCount64();
            if (!pawn && now >= next_init) {
                next_init = now + 60000;
                memsensors::Status s = Init();
                if (s != memsensors::Status::Ok)
                    Publish(s, false);
            }
            if (pawn && modules.empty() && now >= next_probe) {
                next_probe = now + 60000;
                Probe();
            }
            if (pawn && !modules.empty())
                ReadAll();
            Sleep(5000);
        }
    }

private:
    typedef HRESULT(STDAPICALLTYPE* open_t)(PHANDLE);
    typedef HRESULT(STDAPICALLTYPE* load_t)(HANDLE, const UCHAR*, SIZE_T);
    typedef HRESULT(STDAPICALLTYPE* exec_t)(HANDLE, PCSTR, const ULONG64*, SIZE_T, PULONG64, SIZE_T, PSIZE_T);

    memsensors::Block* block;
    HMODULE lib = nullptr;
    exec_t execute = nullptr;
    HANDLE pawn = nullptr;
    HANDLE bus_mutex = nullptr;
    std::vector<uint8_t> modules; // SMBus addresses of the SPD5118 hubs found
    int16_t tenths[memsensors::max_modules] = {};
    uint64_t last_tick = 0;
    uint64_t next_init = 0, next_probe = 0;

    /// Writes the block: odd sequence while writing, even when complete
    void Publish(memsensors::Status status, bool fresh)
    {
        volatile LONG* seq = reinterpret_cast<volatile LONG*>(&block->sequence);
        InterlockedIncrement(seq); // odd
        MemoryBarrier();
        block->magic = memsensors::magic;
        block->version = memsensors::version;
        block->size = sizeof(memsensors::Block);
        if (fresh)
            last_tick = GetTickCount64();
        else if (status != memsensors::Status::BusBusy)
            last_tick = GetTickCount64(); // a state, not a reading: the count says there's nothing
        uint32_t count = status == memsensors::Status::Ok || status == memsensors::Status::BusBusy ? uint32_t(modules.size()) : 0;
        if (count > memsensors::max_modules)
            count = memsensors::max_modules;
        block->count = count;
        block->tick = last_tick;
        for (uint32_t i = 0; i < memsensors::max_modules; i++) {
            block->tenths[i] = i < count ? tenths[i] : memsensors::no_reading;
            block->address[i] = i < count ? modules[i] : 0;
        }
        block->status = uint32_t(status);
        memset(block->reserved, 0, sizeof(block->reserved));
        MemoryBarrier();
        InterlockedIncrement(seq); // even
    }

    /// PawnIO's library, the SMBus module and the bus mutex; all from administrators-only places
    memsensors::Status Init()
    {
        std::wstring pf = ProgramFiles();
        if (pf.empty())
            return memsensors::Status::NoPawnIO;
        if (!lib) {
            std::wstring path = pf + L"\\PawnIO\\PawnIOLib.dll";
            if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
                return memsensors::Status::NoPawnIO;
            // Loaded by the final path the check judged, never by the path it started from
            pathtrust::Result trust = pathtrust::CheckFile(path);
            if (!trust.ok || trust.final_path.empty())
                return memsensors::Status::NoPawnIO;
            lib = LoadLibraryExW(trust.final_path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!lib)
                return memsensors::Status::NoPawnIO;
        }
        auto open = reinterpret_cast<open_t>(reinterpret_cast<void*>(GetProcAddress(lib, "pawnio_open")));
        auto load = reinterpret_cast<load_t>(reinterpret_cast<void*>(GetProcAddress(lib, "pawnio_load")));
        execute = reinterpret_cast<exec_t>(reinterpret_cast<void*>(GetProcAddress(lib, "pawnio_execute")));
        if (!open || !load || !execute)
            return memsensors::Status::NoPawnIO;
        // The SMBus module (AMD chipsets): beside this program, else OpenRGB's copy
        std::vector<uint8_t> blob;
        wchar_t own[MAX_PATH] = {};
        DWORD n = GetModuleFileNameW(nullptr, own, MAX_PATH);
        std::wstring own_dir = n && n < MAX_PATH ? DirectoryOf(own) : std::wstring();
        for (const std::wstring& path : { own_dir.empty() ? std::wstring() : own_dir + L"\\SmbusPIIX4.bin", pf + L"\\OpenRGB\\SmbusPIIX4.bin" }) {
            if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
                continue;
            pathtrust::Result trust = pathtrust::CheckFile(path);
            if (!trust.ok || trust.final_path.empty())
                continue;
            if (ReadSmallFile(trust.final_path, blob, 1 << 20))
                break;
            blob.clear();
        }
        if (blob.empty())
            return memsensors::Status::NoModule;
        HANDLE h = nullptr;
        if (FAILED(open(&h)) || !h)
            return memsensors::Status::PawnIORefused;
        if (FAILED(load(h, blob.data(), blob.size()))) {
            CloseHandle(h);
            return memsensors::Status::NoModule;
        }
        /* The bus is shared with the other monitoring programs through this mutex. If none of
         * them has made it yet, it is made here with the access list they use themselves (anyone
         * may wait for and release it), so an elevated OpenRGB or FanControl can still open it. */
        const wchar_t* name = L"Global\\Access_SMBUS.HTP.Method";
        HANDLE m = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, name);
        if (!m) {
            PSECURITY_DESCRIPTOR sd = nullptr;
            if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;WD)", SDDL_REVISION_1, &sd, nullptr)) {
                SECURITY_ATTRIBUTES sa = { sizeof(sa), sd, FALSE };
                m = CreateMutexW(&sa, FALSE, name);
                LocalFree(sd);
            }
            if (!m)
                m = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, name);
        }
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
            Publish(memsensors::Status::BusBusy, false);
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
        Publish(modules.empty() ? memsensors::Status::NoSensors : memsensors::Status::Ok, false);
    }

    /// Every module's temperature (holding the bus mutex)
    void ReadAll()
    {
        if (!TakeBusMutex(bus_mutex, 500)) {
            Publish(memsensors::Status::BusBusy, false); // the last readings stand until they go stale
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
        Publish(memsensors::Status::Ok, true);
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
    HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, &section_sa, PAGE_READWRITE, 0, sizeof(memsensors::Block),
                                        memsensors::section_name);
    DWORD err = GetLastError();
    free_sds();
    if (!section)
        return exit_section;
    if (err == ERROR_ALREADY_EXISTS) {
        CloseHandle(section);
        return exit_running;
    }
    auto* block = static_cast<memsensors::Block*>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, sizeof(memsensors::Block)));
    if (!block)
        return exit_section;
    memset(block, 0, sizeof(*block));
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    Reader reader(block);
    reader.Loop(); // until the task is stopped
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

    // The command line is exactly one of three fixed words
    std::wstring verb = command_line ? command_line : L"";
    while (!verb.empty() && (verb.back() == L' ' || verb.back() == L'\t'))
        verb.pop_back();
    while (!verb.empty() && (verb.front() == L' ' || verb.front() == L'\t'))
        verb.erase(0, 1);
    if (verb != L"run" && verb != L"install" && verb != L"uninstall") {
        Say(L"usage: lsw-sensors run | install | uninstall");
        return exit_usage;
    }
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
