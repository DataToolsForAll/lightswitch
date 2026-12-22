// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "pawnio.h"
#include "PathTrust.h"
#include "cpu-temp.h"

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

#include <cpuid.h>
#include <cstring>
#include <cwctype>
#include <initializer_list>
#include <vector>

namespace sensors {

namespace {

typedef HRESULT(STDAPICALLTYPE* open_t)(PHANDLE);
typedef HRESULT(STDAPICALLTYPE* load_t)(HANDLE, const UCHAR*, SIZE_T);
typedef HRESULT(STDAPICALLTYPE* exec_t)(HANDLE, PCSTR, const ULONG64*, SIZE_T, PULONG64, SIZE_T, PSIZE_T);

/// PawnIO's library, once loaded; it stays loaded until the process ends
struct Library
{
    HMODULE lib = nullptr;
    open_t open = nullptr;
    load_t load = nullptr;
    exec_t execute = nullptr;

    bool Load()
    {
        if (!lib) {
            const std::wstring pf = ProgramFiles();
            const std::wstring path = pf + L"\\PawnIO\\PawnIOLib.dll";
            if (pf.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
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
} library;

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

/// A PawnIO module by file name: beside this program, else OpenRGB's copy; each only from a
/// place that administrators alone can change, read by the final path the check judged
std::vector<uint8_t> ReadModule(const wchar_t* file)
{
    std::vector<uint8_t> blob;
    const std::wstring pf = ProgramFiles();
    wchar_t own[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, own, MAX_PATH);
    std::wstring own_dir = n && n < MAX_PATH ? DirectoryOf(own) : std::wstring();
    for (const std::wstring& path : { own_dir.empty() ? std::wstring() : own_dir + L"\\" + file, pf.empty() ? pf : pf + L"\\OpenRGB\\" + file }) {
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

/// A PawnIO handle with one module in it
HANDLE OpenModule(const wchar_t* file, Opened& result)
{
    result = Opened::NoPawnIO;
    if (!library.Load())
        return nullptr;
    std::vector<uint8_t> blob = ReadModule(file);
    result = Opened::NoModule;
    if (blob.empty())
        return nullptr;
    HANDLE h = nullptr;
    result = Opened::PawnIORefused;
    if (FAILED(library.open(&h)) || !h)
        return nullptr;
    result = Opened::ModuleRefused;
    if (FAILED(library.load(h, blob.data(), blob.size()))) {
        CloseHandle(h);
        return nullptr;
    }
    result = Opened::Ok;
    return h;
}

/// The shared bus mutexes every sensor program on Windows honours. WAIT_ABANDONED (its last owner
/// died holding it) grants ownership just as WAIT_OBJECT_0 does: taken, and released after.
bool TakeBusMutex(HANDLE mutex, DWORD ms)
{
    if (!mutex)
        return false;
    DWORD w = WaitForSingleObject(mutex, ms);
    return w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
}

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

/// One module's handle and its bus's mutex
struct Port
{
    HANDLE pawn, mutex;
    ~Port()
    {
        CloseHandle(pawn);
        if (mutex)
            CloseHandle(mutex);
    }
    bool Call(const char* ioctl, std::initializer_list<ULONG64> in, ULONG64* out = nullptr)
    {
        ULONG64 args[4] = {};
        size_t n = 0;
        for (ULONG64 v : in)
            if (n < 4)
                args[n++] = v;
        ULONG64 result[2] = {};
        SIZE_T ret = 0;
        // (the SMBus transfer has two values out, everything else one)
        if (FAILED(library.execute(pawn, ioctl, n ? args : nullptr, n, out ? result : nullptr, out ? (n == 4 ? 2 : 1) : 0, &ret)))
            return false;
        if (out)
            *out = result[0];
        return true;
    }
};

class PawnSmbus : public Smbus
{
public:
    PawnSmbus(HANDLE pawn, HANDLE mutex) : p { pawn, mutex } { }
    bool Take(uint32_t ms) override { return TakeBusMutex(p.mutex, ms); }
    void Give() override { ReleaseMutex(p.mutex); }
    bool ReadByte(unsigned address, unsigned reg, unsigned& value) override { return Transfer(address, reg, 2, 0xFF, value); }
    bool ReadWord(unsigned address, unsigned reg, unsigned& value) override { return Transfer(address, reg, 3, 0xFFFF, value); }

private:
    /// A read (the 1) of a byte (2) or a word (3): the numbers of Linux's i2c_smbus_xfer
    bool Transfer(unsigned address, unsigned reg, unsigned size, unsigned mask, unsigned& value)
    {
        ULONG64 v = 0;
        if (!p.Call("ioctl_smbus_xfer", { address, 1, reg, size }, &v))
            return false;
        value = unsigned(v & mask);
        return true;
    }
    Port p;
};

/* Bursts on the ISA bus: its mutex taken, and this thread at time-critical priority for exactly
 * as long as it holds it. The helper otherwise runs below normal priority, and Windows does not
 * raise a thread for holding a mutex, so under load the burst could be preempted while FanControl
 * or LibreHardwareMonitor, which wait only 10 ms for this mutex, skip a reading or a fan-speed
 * write. The priority goes back when the mutex isn't had, and on Give. */
class PawnLpc : public Lpc
{
public:
    PawnLpc(HANDLE pawn, HANDLE mutex) : p { pawn, mutex } { }
    bool Take(uint32_t ms) override
    {
        previous = GetThreadPriority(GetCurrentThread());
        if (previous == THREAD_PRIORITY_ERROR_RETURN)
            previous = THREAD_PRIORITY_NORMAL;
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        const bool held = TakeBusMutex(p.mutex, ms);
        if (!held)
            SetThreadPriority(GetCurrentThread(), previous);
        return held;
    }
    void Give() override
    {
        ReleaseMutex(p.mutex);
        SetThreadPriority(GetCurrentThread(), previous);
    }
    bool SelectSlot(unsigned slot) override { return p.Call("ioctl_select_slot", { slot }); }
    bool FindBars() override { return p.Call("ioctl_find_bars", {}); }
    bool ConfigIn(unsigned reg, unsigned& value) override { return In("ioctl_superio_inb", reg, 0xFF, value); }
    bool ConfigInWord(unsigned reg, unsigned& value) override { return In("ioctl_superio_inw", reg, 0xFFFF, value); }
    bool ConfigOut(unsigned reg, unsigned value) override { return p.Call("ioctl_superio_outb", { reg, value }); }
    bool PortIn(unsigned port, unsigned& value) override { return In("ioctl_pio_inb", port, 0xFF, value); }
    bool PortOut(unsigned port, unsigned value) override { return p.Call("ioctl_pio_outb", { port, value }); }
    /* Spun on the performance counter, not slept: Sleep(1) can last a whole timer tick (about 15 ms),
     * longer than the 10 ms FanControl waits for this bus; and the bus can't be let go for the
     * wait, because the chip is in configuration mode. */
    void Pause() override
    {
        LARGE_INTEGER freq {}, start {}, now {};
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
        do
            QueryPerformanceCounter(&now);
        while (now.QuadPart - start.QuadPart < freq.QuadPart / 1000);
    }

private:
    bool In(const char* ioctl, unsigned from, unsigned mask, unsigned& value)
    {
        ULONG64 v = 0;
        if (!p.Call(ioctl, { from }, &v))
            return false;
        value = unsigned(v & mask);
        return true;
    }
    Port p;
    int previous = THREAD_PRIORITY_NORMAL;
};

/// AMD's CPUs since Zen: their control temperature, over the PCI configuration ports other programs
/// share through this mutex
class AmdCpu : public CpuSensor
{
public:
    AmdCpu(HANDLE pawn, HANDLE mutex, int o) : p { pawn, mutex }, offset(o) { }
    int Read() override
    {
        if (!TakeBusMutex(p.mutex, 50))
            return -1;
        ULONG64 v = 0;
        const bool ok = p.Call("ioctl_read_smn", { cpu_temp::amd_register }, &v);
        ReleaseMutex(p.mutex);
        return ok ? cpu_temp::FromAmd(uint32_t(v), offset) : -1;
    }

private:
    Port p;
    int offset;
};

class IntelCpu : public CpuSensor
{
public:
    IntelCpu(HANDLE pawn) : p { pawn, nullptr } { }
    int Read() override
    {
        ULONG64 target = 0, status = 0;
        return p.Call("ioctl_read_msr", { cpu_temp::intel_target }, &target) && p.Call("ioctl_read_msr", { cpu_temp::intel_package }, &status)
            ? cpu_temp::FromIntel(target, status)
            : -1;
    }

private:
    Port p;
};

std::string CpuBrand()
{
    char brand[49] = {};
    unsigned r[12] = {};
    for (unsigned i = 0; i < 3; i++)
        if (!__get_cpuid(0x80000002 + i, &r[4 * i], &r[4 * i + 1], &r[4 * i + 2], &r[4 * i + 3]))
            return {};
    memcpy(brand, r, 48);
    return brand;
}

} // namespace

bool IsAmdCpu()
{
    unsigned a = 0, b = 0, c = 0, d = 0;
    return __get_cpuid(0, &a, &b, &c, &d) && b == signature_AMD_ebx && c == signature_AMD_ecx && d == signature_AMD_edx;
}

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

std::wstring BoardName(const wchar_t* value)
{
    wchar_t buf[128] = {};
    DWORD size = sizeof(buf) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", value, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
        return {};
    std::wstring s = buf;
    for (auto& c : s)
        c = wchar_t(towupper(c));
    while (!s.empty() && s.back() == L' ')
        s.pop_back();
    return s;
}

std::unique_ptr<Smbus> OpenSmbus(Opened& result)
{
    // Each module looks for its own chipset when it is loaded, and refuses on any other
    HANDLE h = nullptr;
    for (const wchar_t* file : { L"SmbusPIIX4.bin", L"SmbusI801.bin" })
        if ((h = OpenModule(file, result)) != nullptr || result == Opened::NoPawnIO || result == Opened::PawnIORefused)
            break;
    if (!h)
        return nullptr;
    // Never touch the bus without it: another program may be mid-transaction
    HANDLE m = OpenSharedMutex(L"Global\\Access_SMBUS.HTP.Method");
    if (!m) {
        CloseHandle(h);
        result = Opened::NoMutex;
        return nullptr;
    }
    return std::make_unique<PawnSmbus>(h, m);
}

std::unique_ptr<Lpc> OpenLpc(Opened& result)
{
    HANDLE h = OpenModule(L"LpcIO.bin", result);
    if (!h)
        return nullptr;
    // The Super I/O chip is shared through this mutex (LibreHardwareMonitor's Mutexes.cs, and
    // the one LpcIO's own comments name); never touched without it
    HANDLE m = OpenSharedMutex(L"Global\\Access_ISABUS.HTP.Method");
    if (!m) {
        CloseHandle(h);
        result = Opened::NoMutex;
        return nullptr;
    }
    return std::make_unique<PawnLpc>(h, m);
}

std::unique_ptr<CpuSensor> OpenCpuSensor(bool amd)
{
    Opened result;
    std::unique_ptr<CpuSensor> sensor;
    HANDLE h = OpenModule(amd ? L"AMDFamily17.bin" : L"IntelMSR.bin", result);
    if (!h)
        return nullptr;
    if (amd) {
        HANDLE m = OpenSharedMutex(L"Global\\Access_PCI");
        if (!m) {
            CloseHandle(h);
            return nullptr;
        }
        sensor = std::make_unique<AmdCpu>(h, m, cpu_temp::AmdOffset(CpuBrand()));
    } else {
        sensor = std::make_unique<IntelCpu>(h);
    }
    return sensor->Read() >= 0 ? std::move(sensor) : nullptr;
}

} // namespace sensors
