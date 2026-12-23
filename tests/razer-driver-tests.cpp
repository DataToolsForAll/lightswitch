// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The Razer driver itself (Lightswitch/lighting/RazerDock.cpp) on made-up devices: a keyboard on
 * USB, and a Mouse Dock Pro with a mouse behind it that sleeps, or a dock that holds a read. The
 * driver is compiled into this file with Windows' calls on devices, its registry and its log
 * replaced by the ones below, so nothing here can reach a device or a setting of this PC. */

#include "WinSdk.h"

#include <setupapi.h>
#include <cfgmgr32.h>
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}
#include <tlhelp32.h>
#include <wtsapi32.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "lighting/Environment.hpp"
#include "lighting/Log.hpp"
#include "lighting/Timing.hpp"
#include "Processes.hpp"
#include "Settings.hpp"
#include "ran-clock.hpp"

namespace fake {

using clock = std::chrono::steady_clock;

struct Light
{
    std::string serial;
    int raw = 255, stored = 255;
    bool asleep = false;
    bool refuses_brightness = false; ///< ... to be set
    std::atomic<int> frames { 0 };
};
/// What answers on one USB device, by transaction id
struct Usb
{
    std::map<uint8_t, Light*> by_tid;
    uint16_t paired = 0;
    uint8_t dock_tid = 0;
    bool holds_reads = false; ///< the dock never finishes a read (until it is cancelled)
};

static std::recursive_mutex m; // (a check that fails with it held prints the log under it)
static std::condition_variable_any cond;
static std::map<std::wstring, Usb*> usb;
struct Handle
{
    Usb* on = nullptr;
    uint8_t report[91] = {};
    clock::time_point asked {};
    int cancels = 0;
};
static std::map<HANDLE, Handle> handles;
static std::map<std::wstring, DWORD> registry; // "key|value"
static std::vector<std::string> log;
static bool synapse = true;

static HANDLE CreateFile(const wchar_t* path)
{
    HANDLE h = CreateEventW(nullptr, TRUE, FALSE, nullptr); // (any handle that can be closed)
    std::lock_guard lock(m);
    auto it = usb.find(path);
    if (it == usb.end()) {
        CloseHandle(h);
        return INVALID_HANDLE_VALUE;
    }
    handles[h] = {};
    handles[h].on = it->second;
    return h;
}

static BOOL SetFeature(HANDLE h, const void* data, ULONG size)
{
    std::lock_guard lock(m);
    auto it = handles.find(h);
    if (it == handles.end() || size != 91)
        return FALSE;
    memcpy(it->second.report, data, 91);
    it->second.asked = clock::now();
    return TRUE;
}

static BOOL GetFeature(HANDLE h, void* data, ULONG size)
{
    std::unique_lock lock(m);
    auto it = handles.find(h);
    if (it == handles.end() || size != 91)
        return FALSE;
    Handle& handle = it->second;
    if (handle.on->holds_reads) {
        const int before = handle.cancels;
        if (cond.wait_for(lock, std::chrono::seconds(5), [&] { return handle.cancels != before; }))
            SetLastError(ERROR_OPERATION_ABORTED);
        else
            SetLastError(ERROR_SEM_TIMEOUT);
        return FALSE;
    }
    uint8_t* r = static_cast<uint8_t*>(data);
    memcpy(r, handle.report, 91);
    const uint8_t tid = r[2], cls = r[7], id = r[8];
    uint8_t* args = r + 9;
    auto to = handle.on->by_tid.find(tid);
    uint8_t& status = r[1];
    if (to == handle.on->by_tid.end()) {
        status = 0;
        return TRUE;
    }
    Light& light = *to->second;
    if (light.asleep) {
        // (the dock says "timed out" after waiting about a second for it)
        status = clock::now() - handle.asked >= std::chrono::seconds(1) ? 4 : 1;
        return TRUE;
    }
    status = 2;
    if (cls == 0x00 && id == 0x81) {
    } else if (cls == 0x00 && id == 0x82) {
        memcpy(args, light.serial.data(), std::min<size_t>(light.serial.size(), 22));
    } else if (cls == 0x00 && id == 0xBF && handle.on->paired && tid == handle.on->dock_tid) {
        args[0] = 1;
        args[1] = 1;
        args[2] = uint8_t(handle.on->paired >> 8);
        args[3] = uint8_t(handle.on->paired);
    } else if (cls == 0x0F && id == 0x03) {
        if (args[2] > 0 || args[4] > 9)
            status = 3;
    } else if (cls == 0x0F && id == 0x02) {
        light.frames++;
    } else if (cls == 0x0F && id == 0x04 && light.refuses_brightness) {
        status = 3;
    } else if (cls == 0x0F && id == 0x04) {
        (args[0] ? light.stored : light.raw) = args[2];
    } else if (cls == 0x0F && id == 0x84) {
        args[2] = uint8_t(args[0] ? light.stored : light.raw);
    } else {
        status = 5;
    }
    return TRUE;
}

static BOOL Control(HANDLE h, DWORD ioctl, void* in, void* out)
{
    return ioctl == 0xB0191 ? SetFeature(h, in, 91) : GetFeature(h, out, 91);
}

static BOOL Cancel(HANDLE h)
{
    {
        std::lock_guard lock(m);
        if (auto it = handles.find(h); it != handles.end())
            it->second.cancels++;
    }
    cond.notify_all();
    return TRUE;
}

static LSTATUS RegRead(const wchar_t* key, const wchar_t* name, void* out)
{
    std::lock_guard lock(m);
    auto it = registry.find(std::wstring(key) + L"|" + name);
    if (it == registry.end())
        return ERROR_FILE_NOT_FOUND;
    memcpy(out, &it->second, sizeof(DWORD));
    return ERROR_SUCCESS;
}
static LSTATUS RegWrite(const wchar_t* key, const wchar_t* name, const void* value)
{
    std::lock_guard lock(m);
    memcpy(&registry[std::wstring(key) + L"|" + name], value, sizeof(DWORD));
    return ERROR_SUCCESS;
}
static LSTATUS RegRemove(const wchar_t* key, const wchar_t* name)
{
    std::lock_guard lock(m);
    return registry.erase(std::wstring(key) + L"|" + name) ? ERROR_SUCCESS : ERROR_FILE_NOT_FOUND;
}
static BOOL Input(LASTINPUTINFO* info)
{
    info->dwTime = GetTickCount();
    return TRUE;
}
template <class F> static void EachProcess(F each)
{
    if (synapse)
        each(DWORD(4), L"RazerAppEngine.exe");
}

} // namespace fake

namespace hdrlog {
static void FakeWrite(const char* format, ...)
{
    char line[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    std::lock_guard lock(fake::m);
    fake::log.push_back(line);
}
} // namespace hdrlog
namespace processes {
template <class F> void FakeForEach(F each) { fake::EachProcess(each); }
} // namespace processes
namespace fake_parts {
static HKEY Hive() { return nullptr; }
static std::string Hash(const std::string& text) { return text + "000000"; }
static void Wait(unsigned ms) { Sleep(ms); }
} // namespace fake_parts
namespace settings { static HKEY FakeHive() { return fake_parts::Hive(); } }
namespace environment { static std::string FakeHash(const std::string& t) { return fake_parts::Hash(t); } }
namespace environment { static std::wstring FakeName(std::wstring name) { return name; } }
namespace timing { static void FakePause(unsigned ms) { fake_parts::Wait(ms); } }

#undef CreateFileW
#define CreateFileW(path, ...) fake::CreateFile(path)
#define HidD_SetFeature(h, r, n) fake::SetFeature(h, r, n)
#define HidD_GetFeature(h, r, n) fake::GetFeature(h, r, n)
#define DeviceIoControl(h, code, in, n_in, out, n_out, n, ov) fake::Control(h, code, in, out)
#define CancelIoEx(h, ov) fake::Cancel(h)
#define RegGetValueW(hive, key, name, flags, type, out, size) fake::RegRead(key, name, out)
#define RegSetKeyValueW(hive, key, name, type, value, size) fake::RegWrite(key, name, value)
#define RegDeleteKeyValueW(hive, key, name) fake::RegRemove(key, name)
#define RegCreateKeyExW(...) ERROR_ACCESS_DENIED
#define GetLastInputInfo(info) fake::Input(info)
#define Write FakeWrite
#define ForEach FakeForEach
#define UserHive FakeHive
#define ShortHash FakeHash
#define CleanName FakeName
#define Pause FakePause
#include "lighting/RazerDock.cpp"
#undef Write

using namespace razer_direct;

static std::atomic<int> driver_failures { 0 };

static void Check(bool ok, const char* what)
{
    if (!ok) {
        driver_failures++;
        std::printf("FAIL: razer driver: %s\n", what);
        std::lock_guard lock(fake::m);
        for (const auto& line : fake::log)
            std::printf("    %s\n", line.c_str());
    }
}

template <class F> static bool Until(F done, int ms = 15000)
{
    for (uint64_t end = ran_clock::Ms() + uint64_t(ms); ran_clock::Ms() < end; Sleep(10)) {
        std::lock_guard lock(fake::m);
        if (done())
            return true;
    }
    return false;
}

/// Until a unit has found so many devices
static bool FoundAll(Unit& unit, size_t devices)
{
    for (const uint64_t end = ran_clock::Ms() + 15000; ran_clock::Ms() < end && unit.Infos().size() < devices;)
        Sleep(10);
    return unit.Infos().size() == devices;
}

namespace {

constexpr uint16_t keyboard_pid = 0x7FF9; // (no product, like the mice 7FF0 to 7FF3 below)

/// A dock and its mouse. Several stand side by side, each with its own number.
struct Desk
{
    const uint16_t mouse_pid;
    const std::wstring path, own_key;
    fake::Light dock, mouse;
    fake::Usb usb;
    Shared shared;
    std::unique_ptr<Unit> unit;
    std::string mouse_id = "dock/" + std::to_string(mouse_pid);

    explicit Desk(int number, int raw = 255)
        : mouse_pid(uint16_t(0x7FF0 + number)), path(L"pid_00a4 " + std::to_wstring(number)),
          own_key(L"Software\\Lightswitch\\Lighting\\Razer\\7FF" + std::to_wstring(number) + L"|OwnBrightness")
    {
        dock.serial = "MADEUPDOCK";
        mouse.serial = "MADEUPMOUSE";
        mouse.raw = raw;
        usb.by_tid = { { uint8_t(0xFF), &dock }, { uint8_t(0x1F), &mouse } };
        usb.paired = mouse_pid;
        usb.dock_tid = 0xFF;
        std::lock_guard lock(fake::m);
        fake::usb[path] = &usb;
    }
    void Start()
    {
        Found f;
        f.key = "dock";
        f.pid = 0x00A4;
        f.product = L"Mouse Dock Pro";
        Candidate c;
        c.path = path;
        c.iface = 0;
        f.interfaces = { c };
        unit = std::make_unique<Unit>(shared, f, true, std::set<std::string> { mouse_id }, std::map<std::wstring, std::wstring> {});
        Check(FoundAll(*unit, 2), "the mouse behind the dock is found");
    }
    void Light(int level) { unit->SetColors(mouse_id, std::vector<uint32_t>(10, 0xFFFFFF), level); }
    int64_t Quit()
    {
        const uint64_t from = ran_clock::Ms();
        unit.reset();
        return int64_t(ran_clock::Ms() - from);
    }
    ~Desk()
    {
        unit.reset();
        std::lock_guard lock(fake::m);
        fake::usb.erase(path);
        std::erase_if(fake::handles, [&](const auto& h) { return h.second.on == &usb; });
    }
    bool Kept(int value) const
    {
        std::lock_guard lock(fake::m);
        auto it = fake::registry.find(own_key);
        return value < 0 ? it == fake::registry.end() : it != fake::registry.end() && it->second == DWORD(value);
    }
};

void QuitTests()
{
    {
        Desk desk(0, 200);
        desk.Start();
        desk.Light(20);
        Check(Until([&] { return desk.mouse.raw == 10; }), "the mouse behind the dock takes Lightswitch's level");
        Check(desk.Kept(200), "its own brightness is kept meanwhile");
        desk.unit->SetColors(desk.mouse_id, {}, -1);
        Check(Until([&] { return desk.mouse.raw == 200; }), "switched off while the dock stays: its own brightness is back");
        desk.Light(50);
        Check(Until([&] { return desk.mouse.raw == 64; }), "switched on again");
        const int64_t took = desk.Quit();
        Check(desk.mouse.raw == 200, "a quit gives the mouse its own brightness back");
        Check(took < 3000, "at once");
        Check(desk.Kept(-1), "nothing is owed after that");
    }
}

void AsleepTests()
{
    {
        Desk desk(1);
        desk.Start();
        desk.Light(20);
        Check(Until([&] { return desk.mouse.raw == 10; }), "the level again");
        {
            std::lock_guard lock(fake::m);
            desk.mouse.asleep = true;
        }
        const int64_t took = desk.Quit();
        Check(desk.mouse.raw == 10 && took < 4000, "a sleeping mouse doesn't hold up a quit");
        Check(desk.Kept(255), "its own brightness is still known at the next start");
    }
    {
        Desk desk(1, 10); // as it was left
        desk.Start();
        desk.Light(60);
        Check(Until([&] { return desk.mouse.raw == 92; }), "the next start");
        desk.Quit();
        Check(desk.mouse.raw == 255 && desk.Kept(-1), "gives it what it had before the first one");
    }
}

void WokenTests()
{
    {
        Desk desk(2);
        desk.Start();
        desk.Light(20);
        Check(Until([&] { return desk.mouse.raw == 10; }), "and the level");
        {
            std::lock_guard lock(fake::m);
            desk.mouse.asleep = true;
        }
        desk.unit->SetColors(desk.mouse_id, {}, -1);
        Sleep(1300);
        {
            std::lock_guard lock(fake::m);
            desk.mouse.asleep = false;
        }
        desk.unit->Woke(0x00A4, true);
        Check(Until([&] { return desk.mouse.raw == 255; }), "a mouse that slept when it was let go has its own back when it moves");
        Check(Until([&] { return fake::registry.find(desk.own_key) == fake::registry.end(); }), "and is owed nothing");
    }
}

void HeldTests()
{
    {
        Desk desk(3);
        desk.Start();
        desk.Light(20);
        Check(Until([&] { return desk.mouse.raw == 10; }), "and once more");
        {
            std::lock_guard lock(fake::m);
            desk.usb.holds_reads = true;
        }
        Check(desk.Quit() < 4000, "nor does a dock that holds every read");
        Check(desk.mouse.raw == 10 || desk.Kept(255), "and what is owed is known");
    }
}

void KeyboardTests()
{
    {
        fake::Light keys;
        keys.serial = "MADEUPKEYS";
        fake::Usb usb;
        usb.by_tid = { { uint8_t(0x1F), &keys } };
        {
            std::lock_guard lock(fake::m);
            fake::usb[L"keys"] = &usb;
        }
        Shared shared;
        std::vector<std::pair<std::string, int>> turned;
        Found f;
        f.key = "keys";
        f.pid = keyboard_pid;
        f.product = L"Made-up Keyboard";
        Candidate c;
        c.path = L"keys";
        c.iface = 0;
        f.interfaces = { c };
        auto unit = std::make_unique<Unit>(shared, f, true, std::set<std::string> { "keys" }, std::map<std::wstring, std::wstring> {});
        FoundAll(*unit, 1);
        const std::vector<uint32_t> white(10, 0xFFFFFF);
        unit->SetColors("keys", white, 40);
        Check(Until([&] { return keys.raw == 41; }), "the keyboard takes Lightswitch's level");
        Sleep(400);
        // Held down to 0 (while Synapse may still be setting it up): Lightswitch follows, as its engine does
        auto press = [&](int by) {
            {
                std::lock_guard lock(fake::m);
                keys.raw = std::clamp(keys.raw + by, 0, 255);
            }
            turned.clear();
            for (const uint64_t end = ran_clock::Ms() + 3000; ran_clock::Ms() < end && turned.empty();) {
                Sleep(10);
                unit->TakeAdopted(turned);
            }
            if (!turned.empty())
                unit->SetColors("keys", turned[0].second ? white : std::vector<uint32_t>(10, 0), turned[0].second);
        };
        // On a busy PC the driver may read the steps too far apart for one run. The last one is then
        // pressed again, as somebody would: more often only where the PC did keep this waiting.
        const uint64_t real = GetTickCount64(), ran = ran_clock::Ms();
        auto kept_waiting = [&] { return GetTickCount64() - real > ran_clock::Ms() - ran + 300; };
        for (int i = 0; i < (kept_waiting() ? 60 : 8) && (turned.empty() || turned[0].second != 0); i++)
            press(-13);
        Check(turned.size() == 1 && turned[0].second == 0, "its keys turn it to 0, and Lightswitch's level with it");
        Sleep(1500);
        {
            std::lock_guard lock(fake::m);
            Check(keys.raw == 0, "it stays dark");
        }
        press(13);
        Check(turned.size() == 1 && turned[0].second == 23, "and comes back with a key");
        unit->SetColors("keys", white, 60);
        Check(Until([&] { return keys.raw == 92; }), "the slider moves it");
        unit.reset();
        Check(keys.raw == 255, "and it has its own brightness back at the end");
        std::lock_guard lock(fake::m);
        fake::usb.erase(L"keys");
        std::erase_if(fake::handles, [&](const auto& h) { return h.second.on == &usb; });
    }
}

/// A keyboard's unit, beside others that share the device lock
std::unique_ptr<Unit> Keyboard(Shared& shared, const std::wstring& path, uint16_t pid)
{
    Found f;
    f.key = "board";
    f.pid = pid;
    f.product = L"Made-up Keyboard";
    Candidate c;
    c.path = path;
    c.iface = 0;
    f.interfaces = { c };
    auto unit = std::make_unique<Unit>(shared, f, true, std::set<std::string> { "board" }, std::map<std::wstring, std::wstring> {});
    FoundAll(*unit, 1);
    return unit;
}

void SharedLockTests()
{
    // A quit with Razer's device lock there: the keyboard's turn comes after a dock that holds its reads
    HANDLE lock_handle = CreateMutexW(nullptr, FALSE, nullptr); // (no name: nobody else's)
    fake::Light keys;
    fake::Usb usb;
    usb.by_tid = { { uint8_t(0x1F), &keys } };
    {
        std::lock_guard lock(fake::m);
        fake::usb[L"beside the dock"] = &usb;
    }
    {
        Desk desk(4);
        desk.shared.guard = lock_handle;
        desk.Start();
        auto board = Keyboard(desk.shared, L"beside the dock", 0x7FF8);
        desk.Light(20);
        board->SetColors("board", std::vector<uint32_t>(10, 0xFFFFFF), 20);
        Check(Until([&] { return desk.mouse.raw == 10 && keys.raw == 10; }), "a keyboard beside a dock, with a device lock");
        {
            std::lock_guard lock(fake::m);
            desk.usb.holds_reads = true;
        }
        desk.unit->Stop();
        Sleep(50);
        board.reset();
        Check(keys.raw == 255, "a keyboard has its own brightness back however long a dock holds the lock");
    }
    CloseHandle(lock_handle);
    std::lock_guard lock(fake::m);
    fake::usb.erase(L"beside the dock");
    std::erase_if(fake::handles, [&](const auto& h) { return h.second.on == &usb; });
}

void RefusedTests()
{
    // Says its brightness, but takes none: nothing is owed to it, and nothing may stay behind that
    // a later start would take for its own
    fake::Light keys;
    keys.raw = 200;
    keys.refuses_brightness = true;
    fake::Usb usb;
    usb.by_tid = { { uint8_t(0x1F), &keys } };
    {
        std::lock_guard lock(fake::m);
        fake::usb[L"stubborn"] = &usb;
    }
    Shared shared;
    auto board = Keyboard(shared, L"stubborn", 0x7FF7);
    board->SetColors("board", std::vector<uint32_t>(10, 0xFFFFFF), 20);
    const std::wstring kept = L"Software\\Lightswitch\\Lighting\\Razer\\7FF7|OwnBrightness";
    Check(Until([&] { return fake::registry.count(kept) != 0; }), "a device about to be written has its own brightness kept");
    Check(Until([&] { return keys.frames > 0; }), "it gets its frames");
    board.reset();
    std::lock_guard lock(fake::m);
    const bool clean = !fake::registry.count(kept) && keys.raw == 200;
    if (!clean)
        std::printf("FAIL: razer driver: a brightness that was never changed is still kept\n");
    driver_failures += !clean;
    fake::usb.erase(L"stubborn");
    std::erase_if(fake::handles, [&](const auto& h) { return h.second.on == &usb; });
}

} // namespace

int RazerDriverTests()
{
    // (each waits most of its time, for a device that sleeps or for the next check)
    std::thread all[] = { std::thread(QuitTests), std::thread(AsleepTests), std::thread(WokenTests), std::thread(HeldTests),
                          std::thread(KeyboardTests), std::thread(SharedLockTests), std::thread(RefusedTests) };
    for (auto& one : all)
        one.join();
    return driver_failures;
}
