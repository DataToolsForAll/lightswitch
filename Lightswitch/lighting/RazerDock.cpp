// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Razer devices driven directly over USB HID. The report layout, CRC, status codes, command
 * classes and transaction ids are protocol facts as documented by OpenRazer
 * (https://github.com/openrazer/openrazer, GPL-2.0-or-later) and OpenRGB's Razer controller
 * (https://gitlab.com/CalcProgrammer1/OpenRGB, GPL-2.0-or-later). */

#include "BrightnessKeys.hpp"
#include "RazerDock.hpp"

#include "WinSdk.h"
#include "Environment.hpp"
#include "IdlePace.hpp"
#include "Log.hpp"
#include "Timing.hpp"
#include "../Processes.hpp"
#include "../Settings.hpp"

#include <setupapi.h>
#include <cfgmgr32.h>
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace razer_direct {

#pragma pack(push, 1)
struct Report
{
    uint8_t report_id;
    uint8_t status;
    uint8_t transaction_id;
    uint16_t remaining_packets;
    uint8_t protocol_type;
    uint8_t data_size;
    uint8_t command_class;
    uint8_t command_id;
    uint8_t args[80];
    uint8_t crc;
    uint8_t reserved;
};
#pragma pack(pop)
static_assert(sizeof(Report) == 91);

enum : uint8_t
{
    STATUS_NEW = 0,       ///< no answer (the device never filled the report in)
    STATUS_BUSY = 1,
    STATUS_SUCCESS = 2,
    STATUS_FAILURE = 3,
    STATUS_TIMED_OUT = 4,   // (STATUS_TIMEOUT is a Windows macro)
    STATUS_UNSUPPORTED = 5,
};

using clock = std::chrono::steady_clock;

/// How long a device is painted again every second after somebody is back (Dev::reassert_until)
constexpr auto reassert_window = std::chrono::minutes(3);
/// How often a device whose brightness follows Lightswitch's level is read, to catch its own
/// brightness keys at once (one feature report, no frame; a device on USB itself: one reached
/// through a dock is read with its half-minute check)
constexpr auto level_check = std::chrono::milliseconds(250);
/// ... while it is being turned (its steps tell keys from another program), and while it doesn't
/// answer (each question then waits on a receiver's radio)
constexpr auto level_check_moving = std::chrono::milliseconds(100);
constexpr auto level_check_gone = std::chrono::seconds(2);
/// How long a quit waits for a brightness to go back through the Mouse Dock Pro (a sleeping mouse
/// keeps the dock waiting for about a second)
constexpr int hand_back_ms = 1500;
/// After a wireless device wakes up or is opened, how long a level it reads is taken to be
/// Synapse's, not one turned on the device (see Dev::adopt_after)
constexpr auto wake_settle = std::chrono::minutes(2);

/* Lightswitch's level (0-100) is on an eye-matched curve: the light is the level squared (see
 * Render in Lighting.cpp). A Razer brightness (0-255) dims the LEDs in proportion, so the level
 * goes to the device squared too, and comes back by the square root. Any level above 0 is at
 * least 1, which is still lit. */
/// Colors at full level dimmed to a level, for a device whose own brightness doesn't follow it
static std::vector<uint32_t> Dimmed(const std::vector<uint32_t>& colors, int percent)
{
    if (percent < 0 || percent >= 100)
        return colors;
    float b = percent / 100.f, k = b * b;
    std::vector<uint32_t> out(colors.size());
    for (size_t i = 0; i < colors.size(); i++) {
        uint32_t c = colors[i], o = 0;
        for (int shift = 16; shift >= 0; shift -= 8)
            o |= uint32_t(std::min(255.f, ((c >> shift) & 0xFF) * k + 0.5f)) << shift;
        out[i] = o;
    }
    return out;
}

/// How a device is lit, found out by trying
enum class Mode : uint8_t
{
    Unknown = 0,
    Matrix,         ///< extended custom frames: 0F 03 rows, then 0F 02 08
    ClassicMatrix,  ///< classic custom frames: 03 0B rows, then 03 0A 05
    Static,         ///< one color: extended static effect 0F 02 01
    ClassicStatic,  ///< one color: classic static effect 03 0A 06
    LegacyStatic,   ///< one color: LED color 03 01 after LED effect 03 02 (old mice)
    Unsupported,    ///< answers commands but accepts no lighting command we know
};

static const wchar_t* ModeName(Mode m)
{
    switch (m) {
    case Mode::Matrix:
        return L"matrix";
    case Mode::ClassicMatrix:
        return L"classic matrix";
    case Mode::Static:
        return L"one color";
    case Mode::ClassicStatic:
        return L"one color (classic)";
    case Mode::LegacyStatic:
        return L"one color (legacy)";
    case Mode::Unsupported:
        return L"unsupported";
    default:
        return L"unknown";
    }
}

static bool OneColour(Mode m)
{
    return m == Mode::Static || m == Mode::ClassicStatic || m == Mode::LegacyStatic;
}

/// Everything learned about a product: where it answers and what it accepts
struct Profile
{
    int iface = -1;             ///< USB interface number (-1: any)
    int report_id = -1;         ///< HID report id of the 91-byte feature report (-1: find out)
    uint8_t tid = 0;            ///< transaction id the device answers to (0: find out)
    Mode mode = Mode::Unknown;
    unsigned rows = 0, cols = 0;
    bool silent = false;        ///< takes frames without reporting a status

    bool Complete() const { return tid != 0 && mode != Mode::Unknown && (OneColour(mode) || mode == Mode::Unsupported || (rows && cols)); }
};

/* Hints for devices tested so far. Needed only where probing can't tell: a device that shows
 * frames without ever answering them (the BlackWidow V4 Pro) can't report its matrix size.
 * Everything else is found out at run time, and these only make that quicker. Only a device in
 * this table is ever driven without answering (see Scan). */
struct Hint
{
    uint16_t pid;
    const wchar_t* name;
    Kind kind;
    uint8_t tid;
    int report_id;
    int iface;
    unsigned rows, cols;
    Mode mode;
    bool receiver; ///< the mouse's wireless dongle (HyperSpeed), not the mouse on its cable
    /// Milliseconds the device needs per command (0: none). A frame row and the mode command
    /// each wait for the answer, and at least this long, before the next command (see Send).
    unsigned pace_ms;
};
static const Hint hints[] = {
    { 0x028D, L"BlackWidow V4 Pro", Kind::Keyboard, 0x1F, 0, 3, 8, 23, Mode::Matrix, false, 0 },
    { 0x02C4, L"Pro Type Ergo", Kind::Keyboard, 0x1F, 0, 3, 1, 1, Mode::Static, false, 0 },
    { 0x0C05, L"Strider Chroma", Kind::Mousepad, 0x3F, 0, 0, 1, 19, Mode::Matrix, false, 0 },
    { 0x00A4, L"Mouse Dock Pro", Kind::Accessory, 0xFF, 0, 0, 1, 9, Mode::Matrix, false, 0 },
    /* The Leviathan V2 X talks on feature report 7, which its descriptor declares constant (so
     * Windows lists no report id for it; see Connect). It has not finished a command 0.6 ms
     * after it and needs about 31 ms for one, hence its pace. Transaction id 1F is OpenRGB's;
     * the OpenRazer patches for it use 3F. */
    { 0x054A, L"Leviathan V2 X", Kind::Accessory, 0x1F, 7, 0, 1, 14, Mode::Matrix, false, 35 },
    { 0x00AA, L"Basilisk V3 Pro", Kind::Mouse, 0x1F, 0, 0, 1, 13, Mode::Matrix, false, 0 },
    { 0x00AB, L"Basilisk V3 Pro", Kind::Mouse, 0x1F, 0, 0, 1, 13, Mode::Matrix, true, 0 },
    { 0x00CC, L"Basilisk V3 Pro 35K", Kind::Mouse, 0x1F, 0, 0, 1, 13, Mode::Matrix, false, 0 },
    { 0x00CD, L"Basilisk V3 Pro 35K", Kind::Mouse, 0x1F, 0, 0, 1, 13, Mode::Matrix, true, 0 },
    { 0x00D6, L"Basilisk V3 Pro 35K", Kind::Mouse, 0x1F, 0, 0, 1, 13, Mode::Matrix, false, 0 },
    { 0x00D7, L"Basilisk V3 Pro 35K", Kind::Mouse, 0x1F, 0, 0, 1, 13, Mode::Matrix, true, 0 },
};

static const Hint* FindHint(uint16_t pid)
{
    for (const auto& h : hints)
        if (h.pid == pid)
            return &h;
    return nullptr;
}

/* The model a product id belongs to: a mouse has one product id on its cable and another
 * wirelessly (the Basilisk V3 Pro 00AA and 00AB), and the hint table gives both the same name.
 * Without a hint only the product id itself is known. */
static std::wstring Model(uint16_t pid)
{
    if (const Hint* h = FindHint(pid))
        return h->name;
    wchar_t m[16];
    swprintf(m, 16, L"%04X", pid);
    return m;
}

bool Handles(uint16_t)
{
    return true;
}

static const wchar_t cache_path[] = L"Software\\Lightswitch\\Lighting\\Razer";
static constexpr DWORD cache_version = 1;

static std::wstring CacheKey(uint16_t pid)
{
    wchar_t key[64];
    swprintf(key, 64, L"%s\\%04X", cache_path, pid);
    return key;
}

static bool LoadProfile(uint16_t pid, Profile& p)
{
    auto key = CacheKey(pid);
    auto dword = [&](const wchar_t* name, DWORD& out) {
        DWORD size = sizeof(out);
        return RegGetValueW(settings::UserHive(), key.c_str(), name, RRF_RT_REG_DWORD, nullptr, &out, &size) == ERROR_SUCCESS;
    };
    DWORD version = 0, iface = 0, rid = 0, tid = 0, mode = 0, rows = 0, cols = 0, silent = 0;
    if (!dword(L"Version", version) || version != cache_version || !dword(L"Tid", tid) || !dword(L"Mode", mode))
        return false;
    dword(L"Interface", iface);
    dword(L"ReportId", rid);
    dword(L"Rows", rows);
    dword(L"Cols", cols);
    dword(L"Silent", silent);
    if (rows > 12 || cols > 25)
        return false; // 25 columns fill the 80 argument bytes; anything bigger is no profile of ours
    p.iface = int(iface);
    p.report_id = int(rid);
    p.tid = uint8_t(tid);
    p.mode = mode <= DWORD(Mode::Unsupported) ? Mode(mode) : Mode::Unknown;
    p.rows = rows;
    p.cols = cols;
    p.silent = silent != 0;
    return p.Complete();
}

static void SaveProfile(uint16_t pid, const std::wstring& name, const Profile& p)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(settings::UserHive(), CacheKey(pid).c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr)
        != ERROR_SUCCESS)
        return;
    auto dword = [&](const wchar_t* n, DWORD v) { RegSetValueExW(key, n, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v)); };
    dword(L"Version", cache_version);
    dword(L"Interface", DWORD(std::max(p.iface, 0)));
    dword(L"ReportId", DWORD(std::max(p.report_id, 0)));
    dword(L"Tid", p.tid);
    dword(L"Mode", DWORD(p.mode));
    dword(L"Rows", p.rows);
    dword(L"Cols", p.cols);
    dword(L"Silent", p.silent ? 1 : 0);
    RegSetValueExW(key, L"Name", 0, REG_SZ, reinterpret_cast<const BYTE*>(name.c_str()),
                   static_cast<DWORD>((name.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
}

/* A device's own brightness, kept here for as long as Lightswitch's is on it: after a crash, or a
 * quit while a wireless mouse slept, the next start would take Lightswitch's level for the device's
 * own. Kept with what else was learned about the product; a mouse has one product id on its cable
 * and another wirelessly, so both share the entry of the first one in the hint table. */
static std::wstring OwnBrightnessKey(uint16_t pid)
{
    if (const Hint* hint = FindHint(pid))
        for (const auto& h : hints)
            if (wcscmp(h.name, hint->name) == 0)
                return CacheKey(h.pid);
    return CacheKey(pid);
}

static int KeptBrightness(uint16_t pid)
{
    DWORD v = 0, size = sizeof(v);
    if (RegGetValueW(settings::UserHive(), OwnBrightnessKey(pid).c_str(), L"OwnBrightness", RRF_RT_REG_DWORD, nullptr, &v, &size)
            != ERROR_SUCCESS
        || v < 1 || v > 255)
        return -1;
    return int(v);
}

/// `value` 0-255; -1: nothing is owed to the device any more
static void KeepBrightness(uint16_t pid, int value)
{
    const std::wstring path = OwnBrightnessKey(pid);
    if (value < 0) {
        RegDeleteKeyValueW(settings::UserHive(), path.c_str(), L"OwnBrightness");
        return;
    }
    DWORD v = DWORD(value);
    RegSetKeyValueW(settings::UserHive(), path.c_str(), L"OwnBrightness", REG_DWORD, &v, sizeof(v));
}

/// Milliseconds on the clock the brightness keys are judged by
static int64_t NowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(clock::now().time_since_epoch()).count();
}

/// How long nobody has used the keyboard or the mouse
static int64_t IdleMs()
{
    LASTINPUTINFO input = { sizeof(input), 0 };
    if (!GetLastInputInfo(&input))
        return 0;
    const DWORD idle = GetTickCount() - input.dwTime; // (right across the wrap of the 32-bit count)
    return idle > 0x7FFFFFFF ? 0 : int64_t(idle);     // (an input between the two calls)
}

/// Whether Synapse runs, looked up at most every five seconds (only asked when a brightness
/// changed in a way that may be its doing)
static bool SynapseRuns()
{
    static std::mutex m;
    static clock::time_point looked {};
    static bool runs = false;
    std::lock_guard lock(m);
    if (looked == clock::time_point {} || clock::now() - looked >= std::chrono::seconds(5)) {
        looked = clock::now();
        runs = false;
        processes::ForEach([](DWORD, const wchar_t* file) {
            runs = brightness_keys::IsSynapse(file);
            return !runs;
        });
    }
    return runs;
}

static uint8_t Crc(const Report& r)
{
    auto* p = reinterpret_cast<const uint8_t*>(&r);
    uint8_t crc = 0;
    for (int i = 3; i < 89; i++)
        crc ^= p[i];
    return crc;
}

static std::wstring Lower(std::wstring s)
{
    for (auto& c : s)
        c = towlower(c);
    return s;
}

static bool Contains(const std::wstring& hay, const wchar_t* needle)
{
    return hay.find(needle) != std::wstring::npos;
}

/// What a device is, from its name when nothing better is known
static Kind KindFromName(const std::wstring& name)
{
    std::wstring n = Lower(name);
    for (const wchar_t* w : { L"mat", L"goliathus", L"strider", L"firefly", L"gigantus", L"sphex" })
        if (Contains(n, w))
            return Kind::Mousepad;
    for (const wchar_t* w : { L"keyboard", L"blackwidow", L"huntsman", L"ornata", L"cynosa", L"deathstalker", L"pro type",
                              L"tartarus", L"orbweaver", L"keypad" })
        if (Contains(n, w))
            return Kind::Keyboard;
    for (const wchar_t* w : { L"deathadder", L"viper", L"basilisk", L"naga", L"mamba", L"orochi", L"cobra", L"lancehead",
                              L"abyssus", L"atheris", L"pro click", L"mouse" })
        if (Contains(n, w) && !Contains(n, L"dock"))
            return Kind::Mouse;
    return Kind::Accessory;
}

static const wchar_t* KindName(Kind k)
{
    switch (k) {
    case Kind::Keyboard:
        return L"keyboard";
    case Kind::Mouse:
        return L"mouse";
    case Kind::Mousepad:
        return L"mouse mat";
    default:
        return L"device";
    }
}

namespace {
struct Dev
{
    DeviceInfo info;
    HANDLE handle = INVALID_HANDLE_VALUE;
    std::wstring path;
    Profile profile;
    bool relayed = false;     // through a receiver: wait for the relayed answer
    unsigned pace_ms = 0;     // its hint's pace (see Hint)
    std::vector<uint32_t> wanted, sent;
    clock::time_point retry_after {};
    clock::time_point slow_logged {}; // when a slow frame for it was last logged
    /* A device on USB whose frames have taken seconds (busy with something else: Synapse
     * talking through a dock to a mouse that is away). Its unchanged frame is sent again only
     * every `refresh_pause_s` seconds instead of every second (0: every second), until ten
     * minutes go by without a slow one; new colors still go at once. */
    int refresh_pause_s = 0;
    clock::time_point refresh_after {}, last_slow {};
    /* Until then its frame is sent again every second whatever `refresh_pause_s` says, and a slow
     * frame doesn't space it out: set when somebody is back (an unlock, a wake, the displays on)
     * and when it is opened fresh, the times Synapse puts its own state back on Razer devices.
     * It does so device by device, for up to about two minutes, and on the Mouse Dock Pro after
     * a minute or more of asking its mouse through it: with the spacing a slow frame sets, the
     * dock then showed Synapse's state for a minute and more. A frame that took a second or more
     * meanwhile puts the next one off by five seconds (`reassert_next`) instead of every second:
     * each of those holds the dock, which Synapse is asking its mouse through. */
    clock::time_point reassert_until {}, reassert_next {};
    std::vector<uint32_t> shown; // the colors it last took (empty: none since it was let go)
    bool first_frame_logged = false;
    int failures = 0;
    bool prepared = false;    // brightness checked (and raised when the device was dark)
    /* Somebody is back (see Unit::Reassert): its brightness is checked again with the next frame.
     * Set from the lighting thread and taken by the unit's own thread, both under the unit's
     * mutex: only that thread writes `prepared` and `brightness_unreadable`, which Prepare does
     * without the mutex (a dock write held by Synapse's read could otherwise undo the request) */
    bool reprepare = false;
    /// Somebody is back (Unit::Reassert only): the Mouse Dock Pro's brightness is set to 255 again
    /// (not cleared on brightness slider steps, which software-dim the dock instead)
    bool reassert_brightness = false;
    bool brightness_logged = false;
    bool brightness_unreadable = false; // its brightness reading is refused or ignores what was set
        bool kept_lit = false; ///< set again only against Synapse's idle switch-off: nothing for the log
    bool brightness_seen = false; // it has read above 0 in this run, so its reading means something
    bool dark_said = false;       // it stayed at 0 after being turned up, and the log has said so
    /* Its own brightness (what its brightness keys set) follows Lightswitch's level, so there is
     * one level and not two: the level wanted for it goes to the device as its brightness (not
     * stored: its own setting is back at its next power-up) with the colors at full, and a level
     * turned on the device itself is read back (see level_check) and Lightswitch's follows it.
     * A device whose brightness can't be read (or reads 0 whatever it is set to) has the colors
     * dimmed instead, as before. All this unit's thread's, except where it says mutex. */
    bool level_ok = false;        // its brightness reads a level: it follows Lightswitch's
    bool level_refused_said = false; // a level it didn't take was logged (said once)
    int wanted_level = -1;        // the level wanted for it, 0-100 (-1: none given); under mutex
    int fw_original = -1;         // its brightness when first read (0-255), put back when it is let go
    bool level_written = false;   // it took a brightness from here: its own goes back when it is let go
    bool own_kept = false;        // its own is in the registry (see OwnBrightnessKey)
    brightness_keys::Watch watch; // its readings: its keys, Synapse or the device starting anew
    clock::time_point black_since {}; // only black is wanted for it since then ({}: colors are)
    int adopted = -1;             // a level turned on the device, for the lighting thread; under mutex
    bool level_override = false;  // new level from caller after TakeAdopted; under mutex
    bool dark_logged = false;     // it went dark, and the log has said what comes of it
    /* Its brightness as shown now is read (asked without VARSTORE), which its brightness keys
     * and Lightswitch's writes (not stored) both change; the stored one, which Lightswitch's
     * writes leave alone, is the fallback for a device that refuses that: -1 not tried yet,
     * 1 it answers, 0 it doesn't */
    int live_read = -1;
    clock::time_point adopted_at {}, level_read_at {};
    /* Its own brightness is still owed to it: it slept, or was out of reach, when it was let go.
     * When to try again, and how often that has been (see HandBackOwed); under mutex */
    clock::time_point hand_back_at {};
    int hand_back_tries = 0;
    /* Not a refusal: a device behind a dock that said nothing of its brightness. Asked again when
     * it wakes, this often at most (each question goes over the dock's radio) */
    int unreadable_wakes = 0;
    /* No level turned on the device is taken before then: a wireless device that has just woken
     * or been opened is being set up by Synapse, whose brightness that is (see reassert_until
     * for the devices on USB themselves); under mutex */
    clock::time_point adopt_after {};
    // After a wireless device wakes up: when to send its frame again (Synapse paints it over
    // anywhere from one to twenty-odd seconds after it wakes); next entry first
    std::vector<clock::time_point> wake_resends;
    bool mode_logged = false; // the device's answer to the first lighting command was logged
    bool probe_logged = false;
    /* A wireless device that stopped answering (three frames in a row): asleep, or out of reach.
     * Said once when it goes and once when it is back; the tries in between are only counted
     * (each one was five seconds of Windows waiting on the dock, and a line for each filled the
     * log all night). */
    clock::time_point asleep_since {};
    int asleep_tries = 0;
    bool moved = false; // it moved while asleep (see Woke)
    /* Slow or failed frames for a wireless device while it answers otherwise: the first slow one
     * is said at once, the rest are counted and said once an hour (they came every two minutes or
     * so, all day) */
    clock::time_point tally_since {}; // {}: no count open
    int tally_slow = 0, tally_failed = 0;
    long long tally_longest = 0;
    bool tally_said = false; // the first one was said at once (not counted)
    /* Failed frames in a row not yet in the count: they go in once a frame gets through again,
     * and are dropped when it turns out to be asleep (else every sleep left its three failures
     * for the hour's line) */
    int run_failed = 0;
    long long run_longest = 0;

    void Describe()
    {
        info.rows = OneColour(profile.mode) ? 1 : std::max(profile.rows, 1u);
        info.cols = OneColour(profile.mode) ? 1 : std::max(profile.cols, 1u);
        info.probed = profile.mode != Mode::Unknown;
        wchar_t d[64];
        if (OneColour(profile.mode))
            wcscpy(d, L"one color");
        else if (profile.mode == Mode::Unsupported)
            wcscpy(d, L"doesn't accept lighting commands");
        else if (profile.mode == Mode::Unknown)
            wcscpy(d, L"not checked yet");
        else
            swprintf(d, 64, L"%ux%u %s", info.rows, info.cols, ModeName(profile.mode));
        info.detail = d;
    }
};

/// One HID interface of a Razer device, as found on the bus
struct Candidate
{
    std::wstring path;
    int iface = -1;
    HIDP_CAPS caps {};
    std::vector<uint8_t> report_ids; // feature report ids of 91 bytes (empty: unnumbered)
    bool protocol = true; // has the protocol's 91-byte feature report (false: kept only for a hinted device)
};

/// One physical device: its interfaces, grouped by the USB device they belong to
struct Found
{
    std::string key;          // USB device instance id (lower case)
    uint16_t pid = 0;
    std::wstring product;     // product string, without the "Razer " in front
    std::vector<Candidate> interfaces;
};
} // namespace

namespace {

/// What the units share: Razer's device lock, held (or not) by the coordinator
struct Shared
{
    std::atomic<HANDLE> guard { nullptr };
    std::atomic<bool> holding { false };
    std::atomic<bool> enumerate_wanted { false }; ///< a unit's device stopped answering: look at USB again
    /// The coordinator sees the input of mice behind docks (raw input) and says when one moves
    /// after a pause: a sleeping wireless device then needn't be tried blind
    std::atomic<bool> wake_watch { false };
    /// Told when a level was turned on a device (Devices::SetLevelNotify)
    std::mutex notify_mutex;
    std::function<void()> level_notify;
    void LevelChanged()
    {
        std::function<void()> f;
        {
            std::lock_guard lock(notify_mutex);
            f = level_notify;
        }
        if (f)
            f();
    }
};

/* One Razer USB device, and whatever is reached through it (the mouse paired with a dock),
 * on a thread of its own.
 *
 * They all used to share one thread, which sent their frames one after the other. A wireless
 * mouse that has gone to sleep doesn't answer, and each command for it then sat in Windows
 * for five seconds before failing; it was tried again every five seconds. So whenever the
 * mouse slept, the keyboard, the mat and the dock got their colors seconds late, or looked
 * as if a change hadn't taken. Now a device that stalls only holds up itself. */
struct Unit
{
    Shared& shared;
    mutable std::mutex mutex;
    std::condition_variable cond;
    std::map<std::string, Dev> devices; // the map itself is only replaced by this unit's thread
    Found found;                        // the device's interfaces as last seen on USB; guarded by mutex
    std::wstring label;                 // the device's name, for the log
    bool enabled, quit = false, dirty = false, rescan = true, poke = false;
    std::set<std::string> mute_logged;  // devices that answer nothing, logged once
    // A device without a hint that answered nothing: not tried again before this time unless its
    // interfaces (the paths, one per line) change; this unit's thread only
    std::map<std::string, std::pair<clock::time_point, std::wstring>> mute_until;
    /* The device ids the user switched on (DeviceInfo::id); guarded by mutex. The unit exists
     * when the dock or the device paired with it is switched on, but only these are probed:
     * the probe writes lighting commands, and the other one stays "not yet probed" until it is
     * switched on itself (Send probes it then). */
    std::set<std::string> switched_on;
    /* The Razer devices on USB by a cable of their own: their model (Model()) and what the log
     * calls them, from the coordinator's look at USB; guarded by mutex.
     *
     * A mouse paired with a dock is on USB twice over once its cable is plugged in: on the cable
     * under its wired product id, and still in the dock's list of paired devices. It then talks
     * over the cable only, and every frame sent through the dock waited five seconds in Windows
     * for nothing (and held the dock as long). What can be known: the dock names the product id
     * of what is paired with it, not which one of that model; a serial number can be asked through
     * the dock only from a mouse that answers there, which this one doesn't. So a paired device
     * whose model is on its own cable is taken to be that mouse, and nothing is sent to it
     * through the dock (`set_aside`) until the cable's identity leaves USB. It may be another
     * mouse of the same model: movement through the dock (raw input names the dock) says so,
     * and it is driven again from then on (`not_on_cable`), without a frame tried blind. */
    std::map<std::wstring, std::wstring> on_cable;
    std::set<std::string> set_aside, not_on_cable; // device ids; this unit's thread and Woke, under mutex
    std::atomic<bool> stopping { false }; // quitting: the long retry loops give up early
    clock::time_point stopped_at {};      // ... since then (of the threads that stop it, not its own)
    std::atomic<bool> finished { false }; // the thread is done (it is joined next)
    std::atomic<bool> hand_back_over { false }; // quitting: no more waiting for a brightness to go back through the dock
    // A dock whose paired devices are to be asked for again (this unit's thread only)
    std::string pair_retry_id;
    int pair_retries = 0;
    clock::time_point pair_retry_at {};
    std::thread thread;                 // last: it uses everything above

    Unit(Shared& s, Found f, bool on, std::set<std::string> on_ids, std::map<std::wstring, std::wstring> cable)
        : shared(s), found(std::move(f)), label(found.product.empty() ? L"A Razer device" : found.product), enabled(on),
          switched_on(std::move(on_ids)), on_cable(std::move(cable)), thread([this] {
              Run();
              finished = true;
          }) { }
    /// Ask the thread to finish (without waiting for it)
    void Stop()
    {
        if (!stopping.exchange(true))
            stopped_at = clock::now();
        {
            std::lock_guard lock(mutex);
            quit = true;
        }
        cond.notify_all();
    }
    ~Unit()
    {
        Stop();
        /* A call of the thread's on the Mouse Dock Pro that waits behind another program's
         * transfer (up to five seconds) is cancelled, so a quit doesn't wait for it: on the
         * dock's handles (see Open) the call then returns within a fraction of a millisecond,
         * and the thread starts no other call on them once it is stopping (see ExchangeCut).
         * Every handle of this unit's on the dock is cancelled, also one still being connected
         * or asked for what is paired with it, and again every 10 ms until the thread is done:
         * a call it was just starting when the first cancel went out is caught by the next.
         * Other devices' calls are left to finish; they take a few milliseconds.
         *
         * The last thing the thread does is to give a mouse behind the dock its own brightness
         * back (see RestoreBrightness): those calls get hand_back_ms, then they are cancelled too. */
        const auto patience = stopped_at + std::chrono::milliseconds(hand_back_ms);
        while (!finished) {
            if (clock::now() >= patience)
                hand_back_over = true;
            {
                std::lock_guard lock(cut_mutex);
                for (auto& [h, stop] : cut_handles)
                    if (stop == &stopping || (hand_back_over && stop == &hand_back_over))
                        CancelIoEx(h, nullptr);
            }
            timing::Pause(10);
        }
        thread.join();
        for (auto& [id, d] : devices)
            if (d.handle != INVALID_HANDLE_VALUE)
                Close(d.handle);
    }

    static Report Make(uint8_t report_id, uint8_t tid, uint8_t cls, uint8_t id, uint8_t size)
    {
        Report r {};
        r.report_id = report_id;
        r.transaction_id = tid;
        r.command_class = cls;
        r.command_id = id;
        r.data_size = size;
        return r;
    }
    static Report Make(const Dev& d, uint8_t cls, uint8_t id, uint8_t size)
    {
        return Make(uint8_t(std::max(d.profile.report_id, 0)), d.profile.tid, cls, id, size);
    }

    /// Send one command; with `wait` the answer is polled for. Returns the status byte the
    /// device filled in (STATUS_NEW when it never answered), or -1 when Windows refused.
    /// `settle_ms`: how long the device needs for a command (its pace): nothing is asked or
    /// sent on the handle until that long after the command went out.
    static int Exchange(HANDLE h, Report& r, bool wait, Report* response = nullptr, int attempts = 50, unsigned settle_ms = 0)
    {
        /* HidD_SetFeature and HidD_GetFeature are one USB control transfer each, and they return
         * only when the device has taken it. Windows sends a device one transfer at a time, and
         * gives up on one the device doesn't finish after five seconds, with error 121
         * (ERROR_SEM_TIMEOUT). The Mouse Dock Pro (firmware 2.01) sometimes never finishes a
         * read: measured, 3 to 13 of every 100 reads of its answers, whoever reads, and nearly
         * every read while it passes a command to a mouse that is on its cable. Its writes are
         * never held by the dock itself; they only wait behind such a read of another program's
         * (Synapse's). The keyboard, the mat and the mouse on its cable never held one. The
         * dock's handles get their own way of talking (ExchangeCut), which ends a held read
         * early; every other device is talked to as before. The time below is only how long a
         * device that took the command has to fill in its answer. */
        r.crc = Crc(r);
        if (const std::atomic<bool>* stop = CutStop(h))
            return ExchangeCut(h, r, wait, response, attempts, *stop, settle_ms);
        if (!HidD_SetFeature(h, &r, sizeof(r)))
            return -1;
        timing::Pause(settle_ms);
        if (!wait)
            return STATUS_SUCCESS;
        /* How long the answer may take: 10 ms per "attempt". The attempts were once 2 ms sleeps,
         * each of which took a timer tick (7 to 20 ms), and the counts were found by trial
         * against that - a dock that is busy with its radio needs the time. The first polls are
         * 2 ms apart for real, so a device that answers at once is done at once; after those a
         * tick apart, which costs nothing while waiting on one that doesn't. */
        auto give_up = clock::now() + std::chrono::milliseconds(attempts * 10);
        Report resp {};
        for (int poll = 0;; poll++) {
            if (poll < 8)
                timing::Pause(2);
            else
                Sleep(2);
            resp = {};
            resp.report_id = r.report_id;
            if (!HidD_GetFeature(h, &resp, sizeof(resp)))
                return -1;
            if (resp.transaction_id == r.transaction_id && resp.command_class == r.command_class
                && resp.command_id == r.command_id && resp.status != STATUS_NEW && resp.status != STATUS_BUSY) {
                if (response)
                    *response = resp;
                return resp.status;
            }
            if (clock::now() >= give_up)
                break;
        }
        if (response)
            *response = resp;
        return STATUS_NEW;
    }

    static bool Transact(HANDLE h, Report& r, bool wait, Report* response = nullptr)
    {
        return Exchange(h, r, wait, response) == STATUS_SUCCESS;
    }

    /* Cutting a held read short (the Mouse Dock Pro's; see Exchange). Measured on the dock: the
     * HID driver finishes a feature report inside DeviceIoControl even on a handle opened for
     * overlapped I/O (it never returns ERROR_IO_PENDING), so waiting on the OVERLAPPED with a
     * time limit cancels nothing. CancelIoEx from another thread while the call is blocked
     * does end it, on such a handle: 19 held reads of 19 returned 0.1 to 0.2 ms after the
     * cancel, and the dock answered its next read in 10 to 12 ms. On a handle opened without
     * overlapped I/O neither CancelIoEx nor CancelSynchronousIo shortened the five seconds.
     * The dock's real answers came within 13 ms, and no held read ever carried one. */
    static constexpr uint16_t mouse_dock_pro = 0x00A4;
    static constexpr DWORD ioctl_hid_set_feature = 0xB0191; // IOCTL_HID_SET_FEATURE (hidclass.h)
    static constexpr DWORD ioctl_hid_get_feature = 0xB0192; // IOCTL_HID_GET_FEATURE
    static constexpr int cut_read_ms = 250;
    static inline std::mutex cut_mutex;
    /// The open handles opened for overlapped I/O (see Open), with the `stopping` of the unit
    /// whose thread talks on each
    static inline std::map<HANDLE, const std::atomic<bool>*> cut_handles;
    static inline std::atomic<int> cut_reads { 0 }; // held reads cancelled since the start

    /// The `stopping` of a handle opened for overlapped I/O; nullptr for any other handle
    static const std::atomic<bool>* CutStop(HANDLE h)
    {
        std::lock_guard lock(cut_mutex);
        auto it = cut_handles.find(h);
        return it != cut_handles.end() ? it->second : nullptr;
    }

    /// What the timer that cuts a held read needs
    struct CutRead
    {
        HANDLE handle = INVALID_HANDLE_VALUE;
        std::atomic<bool> fired { false };
    };

    static void CALLBACK OnCutRead(PTP_CALLBACK_INSTANCE, PVOID context, PTP_TIMER)
    {
        auto* cut = static_cast<CutRead*>(context);
        cut->fired = true;
        /* All of the handle's calls: only this unit's thread talks on it, one call at a time,
         * and the timer is disarmed before the next one (this is how the cancel was measured) */
        CancelIoEx(cut->handle, nullptr);
    }

    /// One feature report on a handle opened for overlapped I/O. With `timer` (reads only) the
    /// call is cancelled when it isn't done after cut_read_ms; `cancelled` then says so. False
    /// with the error in GetLastError.
    static bool CutFeature(HANDLE h, DWORD ioctl, Report& r, HANDLE event, PTP_TIMER timer, CutRead* cut, bool& cancelled)
    {
        OVERLAPPED ov {};
        ov.hEvent = event;
        DWORD n = 0;
        if (timer) {
            cut->fired = false;
            ULARGE_INTEGER rel;
            rel.QuadPart = ULONGLONG(-LONGLONG(cut_read_ms) * 10000); // negative: relative, in 100 ns
            FILETIME due { rel.LowPart, rel.HighPart };
            SetThreadpoolTimer(timer, &due, 0, 0);
        }
        BOOL ok = ioctl == ioctl_hid_get_feature ? DeviceIoControl(h, ioctl, nullptr, 0, &r, sizeof(r), &n, &ov)
                                                 : DeviceIoControl(h, ioctl, &r, sizeof(r), nullptr, 0, &n, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING)
            ok = GetOverlappedResult(h, &ov, &n, TRUE);
        DWORD err = ok ? 0 : GetLastError();
        if (timer) {
            // Disarmed, and a callback that already started waited for, before `ov` goes
            SetThreadpoolTimer(timer, nullptr, 0, 0);
            WaitForThreadpoolTimerCallbacks(timer, TRUE);
        }
        cancelled = timer && cut->fired;
        SetLastError(err);
        return ok;
    }

    /* Exchange on the Mouse Dock Pro's handles (the dock's own, and the mouse's reached through
     * it). Its writes go as they are: a write waits only behind another program's held read,
     * and it still delivers the colors. Each read is cut after cut_read_ms. A cut read (error
     * 995, ERROR_OPERATION_ABORTED, or one that came back after the cut) is no answer, and the
     * polling goes on within the same patience; the next read needs a cut of its own if the
     * dock holds that one too. The answer is read 5 ms after the write and then every 10 ms
     * instead of every 2: the dock's own answers took 6 to 13 ms, and reading less means fewer
     * held reads (measured: 12.5% of commands had one with the read at once, 1.9% with it at
     * 5 ms). Once the unit is stopping (`stop`), no call is started and one that the quit
     * cancelled (see ~Unit) ends the exchange with -1 at once. */
    static int ExchangeCut(HANDLE h, Report& r, bool wait, Report* response, int attempts, const std::atomic<bool>& stop,
                           unsigned settle_ms)
    {
        auto quitting = [&] {
            SetLastError(ERROR_OPERATION_ABORTED);
            return -1;
        };
        if (stop)
            return quitting();
        HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event)
            return -1;
        CutRead cut;
        cut.handle = h;
        PTP_TIMER timer = nullptr;
        auto finish = [&](int st) {
            DWORD err = GetLastError();
            if (timer)
                CloseThreadpoolTimer(timer);
            CloseHandle(event);
            SetLastError(err);
            return st;
        };
        bool cancelled = false;
        if (!CutFeature(h, ioctl_hid_set_feature, r, event, nullptr, nullptr, cancelled))
            return finish(-1);
        timing::Pause(settle_ms); // (a pace, as in Exchange)
        if (!wait)
            return finish(STATUS_SUCCESS);
        // (no timer to be had: the reads go uncut, as on any other device)
        timer = CreateThreadpoolTimer(OnCutRead, &cut, nullptr);
        auto give_up = clock::now() + std::chrono::milliseconds(attempts * 10);
        Report resp {};
        for (int poll = 0;; poll++) {
            timing::Pause(poll ? 10 : 5);
            if (stop)
                return finish(quitting());
            resp = {};
            resp.report_id = r.report_id;
            if (!CutFeature(h, ioctl_hid_get_feature, resp, event, timer, &cut, cancelled)) {
                if (stop)
                    return finish(quitting()); // (the quit's cancel: not a held read)
                if (GetLastError() != ERROR_OPERATION_ABORTED || !cancelled)
                    return finish(-1);
            }
            if (cancelled) {
                // (what came back is stale: a cut read never carried an answer)
                resp = {};
                resp.report_id = r.report_id;
                if (cut_reads++ == 0)
                    hdrlog::Write("Razer direct: the Mouse Dock Pro held a read of its answer; it was cancelled after %d ms "
                                  "(said once; the count is in the log at quit)", cut_read_ms);
            } else if (resp.transaction_id == r.transaction_id && resp.command_class == r.command_class
                       && resp.command_id == r.command_id && resp.status != STATUS_NEW && resp.status != STATUS_BUSY) {
                if (response)
                    *response = resp;
                return finish(resp.status);
            }
            if (clock::now() >= give_up)
                break;
        }
        if (response)
            *response = resp;
        return finish(STATUS_NEW);
    }

    /// `stop`: for a handle that commands go on, the `stopping` of the unit whose thread sends
    /// them (the Mouse Dock Pro's is then opened for overlapped I/O, see CutFeature; close it
    /// with Close); nullptr when none go on it
    static HANDLE Open(const std::wstring& path, const std::atomic<bool>* stop)
    {
        // Feature reports need no read/write access (and Windows owns keyboard/mouse collections)
        wchar_t dock[16];
        swprintf(dock, 16, L"pid_%04x", mouse_dock_pro);
        const bool cut = stop && Contains(Lower(path), dock);
        HANDLE h = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                               cut ? FILE_FLAG_OVERLAPPED : 0, nullptr);
        if (cut && h != INVALID_HANDLE_VALUE) {
            std::lock_guard lock(cut_mutex);
            cut_handles[h] = stop;
        }
        return h;
    }

    /// While it lives, commands on this handle go on until `over`, not until the unit is stopping
    /// (nothing changes for a handle that isn't cut)
    struct Until
    {
        HANDLE h;
        const std::atomic<bool>* before = nullptr;
        Until(HANDLE handle, const std::atomic<bool>& over) : h(handle)
        {
            std::lock_guard lock(cut_mutex);
            if (auto it = cut_handles.find(h); it != cut_handles.end())
                before = std::exchange(it->second, &over);
        }
        ~Until()
        {
            std::lock_guard lock(cut_mutex);
            if (auto it = cut_handles.find(h); before && it != cut_handles.end())
                it->second = before;
        }
        Until(const Until&) = delete;
        Until& operator=(const Until&) = delete;
    };

    static void Close(HANDLE h)
    {
        {
            // (first: Windows may hand the same value to the next handle it opens)
            std::lock_guard lock(cut_mutex);
            cut_handles.erase(h);
        }
        CloseHandle(h);
    }

    /// The USB device an HID interface belongs to: the first ancestor that is the Razer USB
    /// device itself (not one of its interfaces). Lower case; empty when unknown. `usb_inst`
    /// gets that ancestor's device node.
    static std::string DeviceKey(DEVINST inst, DEVINST* usb_inst = nullptr)
    {
        for (int depth = 0; depth < 6; depth++) {
            wchar_t id[MAX_DEVICE_ID_LEN] = {};
            if (CM_Get_Device_IDW(inst, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS)
                return {};
            std::wstring lower = Lower(id);
            if (lower.rfind(L"usb\\vid_1532&pid_", 0) == 0 && !Contains(lower, L"&mi_")) {
                if (usb_inst)
                    *usb_inst = inst;
                return std::string(lower.begin(), lower.end());
            }
            DEVINST parent = 0;
            if (CM_Get_Parent(&parent, inst, 0) != CR_SUCCESS)
                return {};
            inst = parent;
        }
        return {};
    }

    /// Feature report ids of the 91-byte report (the Leviathan numbers its reports)
    static std::vector<uint8_t> FeatureReportIds(HANDLE h, HIDP_CAPS& caps)
    {
        std::vector<uint8_t> ids;
        PHIDP_PREPARSED_DATA pp = nullptr;
        if (!HidD_GetPreparsedData(h, &pp))
            return ids;
        if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS) {
            std::set<uint8_t> seen;
            USHORT n = caps.NumberFeatureValueCaps;
            std::vector<HIDP_VALUE_CAPS> vals(n);
            if (n && HidP_GetValueCaps(HidP_Feature, vals.data(), &n, pp) == HIDP_STATUS_SUCCESS)
                for (USHORT i = 0; i < n; i++)
                    seen.insert(vals[i].ReportID);
            n = caps.NumberFeatureButtonCaps;
            std::vector<HIDP_BUTTON_CAPS> btns(n);
            if (n && HidP_GetButtonCaps(HidP_Feature, btns.data(), &n, pp) == HIDP_STATUS_SUCCESS)
                for (USHORT i = 0; i < n; i++)
                    seen.insert(btns[i].ReportID);
            seen.erase(0);
            ids.assign(seen.begin(), seen.end());
        }
        HidD_FreePreparsedData(pp);
        return ids;
    }

    /// The product string Windows read from the USB device when it was plugged in (its
    /// "bus reported device description"); empty when Windows has none
    static std::wstring BusReportedName(DEVINST inst)
    {
        // DEVPKEY_Device_BusReportedDeviceDesc (spelled out: the SDK's definition needs INITGUID)
        static const DEVPROPKEY key = { { 0x540b947e, 0x8b40, 0x45bc, { 0xa8, 0xa2, 0x6a, 0x0b, 0x89, 0x4c, 0xbd, 0xa2 } }, 4 };
        wchar_t name[256] = {};
        DEVPROPTYPE type = 0;
        ULONG size = sizeof(name) - sizeof(wchar_t);
        if (CM_Get_DevNode_PropertyW(inst, &key, &type, reinterpret_cast<PBYTE>(name), &size, 0) != CR_SUCCESS
            || type != DEVPROP_TYPE_STRING)
            return {};
        return name;
    }

    /* What an interface is, read once per interface path and kept. Enumerate runs every
     * ten seconds, on the lighting thread (through List) as well as on the coordinator's.
     * It used to ask each interface for its product string every time, and that question
     * goes to the device itself: while a dock was busy (a frame of ours waiting on it, or
     * Synapse talking through it to its mouse) it waited up to five seconds behind it, so
     * the lighting thread - and everything queued for it - waited with it. Now the name
     * comes from what Windows read at plug-in, and nothing is sent to the device here. */
    struct InterfaceFacts
    {
        bool ok = false;        ///< a Razer interface with the protocol's 91-byte feature report
        uint16_t vid = 0, pid = 0;
        HIDP_CAPS caps {};
        std::vector<uint8_t> report_ids;
        std::wstring product;
    };
    static inline std::mutex facts_mutex;
    static inline std::map<std::wstring, InterfaceFacts> facts_cache; // by lower-case interface path

    /// `usb_inst`: the USB device it belongs to (0: unknown). False when it can't be opened.
    static bool ReadFacts(const std::wstring& path, DEVINST usb_inst, InterfaceFacts& out)
    {
        HANDLE h = Open(path, nullptr); // (no commands go on it)
        if (h == INVALID_HANDLE_VALUE)
            return false;
        // Attributes and report descriptor: the HID driver's own copies (no device traffic)
        HIDD_ATTRIBUTES attr = { sizeof(attr) };
        out.ok = HidD_GetAttributes(h, &attr) && attr.VendorID == 0x1532;
        out.vid = attr.VendorID;
        out.pid = attr.ProductID;
        if (out.ok) {
            out.report_ids = FeatureReportIds(h, out.caps);
            out.ok = out.caps.FeatureReportByteLength >= sizeof(Report);
        }
        if (out.ok) {
            if (usb_inst)
                out.product = BusReportedName(usb_inst);
            if (out.product.empty()) {
                // Only when Windows kept no name: asked once for this interface, then remembered
                wchar_t product[128] = L"";
                if (HidD_GetProductString(h, product, sizeof(product) - sizeof(wchar_t)))
                    out.product = product;
            }
        }
        CloseHandle(h);
        return true;
    }

    /// Every Razer device on USB with a feature report big enough for the protocol
    static std::vector<Found> Enumerate()
    {
        std::map<std::string, Found> groups;
        std::set<std::wstring> seen_paths;
        GUID hid_guid;
        HidD_GetHidGuid(&hid_guid);
        HDEVINFO set = SetupDiGetClassDevsW(&hid_guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (set == INVALID_HANDLE_VALUE)
            return {};
        SP_DEVICE_INTERFACE_DATA iface = { sizeof(iface) };
        for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hid_guid, i, &iface); i++) {
            DWORD size = 0;
            SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &size, nullptr);
            if (size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
                continue;
            std::vector<BYTE> buf(size);
            auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
            detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
            SP_DEVINFO_DATA dev = { sizeof(dev) };
            if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, size, nullptr, &dev))
                continue;
            std::wstring path = detail->DevicePath;
            std::wstring lower = Lower(path);
            if (!Contains(lower, L"vid_1532"))
                continue;
            /* A device of the hint table is kept whatever its interfaces say (an interface Windows
             * holds, a report descriptor read badly): it is listed by vendor and product id. Its
             * interfaces without the protocol's report are never sent anything (see Connect). */
            uint16_t path_pid = 0;
            if (size_t at = lower.find(L"pid_"); at != std::wstring::npos)
                path_pid = uint16_t(wcstoul(lower.c_str() + at + 4, nullptr, 16));
            bool hinted = FindHint(path_pid) != nullptr;
            Candidate c;
            c.path = path;
            DEVINST usb_inst = 0;
            std::string key = DeviceKey(dev.DevInst, &usb_inst);
            seen_paths.insert(lower);
            InterfaceFacts facts;
            bool known = false;
            {
                std::lock_guard lock(facts_mutex);
                if (auto it = facts_cache.find(lower); it != facts_cache.end()) {
                    facts = it->second;
                    known = true;
                }
            }
            // (not under the mutex: the other caller of Enumerate needn't wait for this one)
            if (!known && ReadFacts(path, usb_inst, facts)) {
                std::lock_guard lock(facts_mutex);
                facts_cache[lower] = facts;
            }
            bool ok = facts.ok;
            if (!ok && !hinted)
                continue;
            c.protocol = ok;
            c.caps = facts.caps;
            c.report_ids = facts.report_ids;
            const uint16_t product_id = ok ? facts.pid : path_pid;
            const std::wstring& product = facts.product;
            if (size_t mi = lower.find(L"&mi_"); mi != std::wstring::npos)
                c.iface = wcstol(lower.c_str() + mi + 4, nullptr, 16);
            if (key.empty()) {
                // No parent to be had: one group per interface path without its collection
                std::wstring k = lower.substr(0, lower.find(L"&col"));
                key = std::string(k.begin(), k.end());
            }
            Found& f = groups[key];
            f.key = key;
            f.pid = product_id;
            if (f.product.empty() && !product.empty()) {
                f.product = environment::CleanName(product);
                if (Lower(f.product).rfind(L"razer ", 0) == 0)
                    f.product = f.product.substr(6);
            }
            f.interfaces.push_back(std::move(c));
        }
        SetupDiDestroyDeviceInfoList(set);
        {
            // Interfaces that left USB are forgotten (one plugged in again is read afresh)
            std::lock_guard lock(facts_mutex);
            std::erase_if(facts_cache, [&](const auto& kv) { return !seen_paths.count(kv.first); });
        }
        std::vector<Found> result;
        for (auto& [k, f] : groups) {
            std::sort(f.interfaces.begin(), f.interfaces.end(), [](const Candidate& a, const Candidate& b) { return a.iface < b.iface; });
            result.push_back(std::move(f));
        }
        return result;
    }

    /// The command every Razer device answers: firmware version. Finds the interface, report
    /// id and transaction id that work. Returns the open handle, or INVALID_HANDLE_VALUE.
    static HANDLE Connect(const Found& f, Profile& p, std::wstring& path_out, std::wstring& tried, const std::atomic<bool>& stop)
    {
        tried.clear();
        std::vector<const Candidate*> order;
        for (const auto& c : f.interfaces)
            if (c.iface == p.iface)
                order.push_back(&c);
        for (const auto& c : f.interfaces)
            if (c.iface != p.iface)
                order.push_back(&c);
        const uint8_t known_tid = p.tid;
        std::vector<uint8_t> tids;
        if (p.tid)
            tids.push_back(p.tid);
        /* A device whose transaction id is known (its hint) answers on that one only: on a dock
         * another id reaches the mouse paired with it, and when the dock was slow to answer the
         * mouse's id was taken (and remembered) for the dock's - its frames then went to the
         * mouse, and the mouse's to nowhere */
        const Hint* hint = FindHint(f.pid);
        bool hint_only = hint && hint->tid && p.tid == hint->tid;
        for (uint8_t t : { 0x1F, 0x3F, 0xFF, 0x9F, 0x08 })
            if (!hint_only && std::find(tids.begin(), tids.end(), t) == tids.end())
                tids.push_back(t);
        for (const Candidate* c : order) {
            if (stop)
                break;
            if (!c->protocol)
                continue; // no report of the protocol's size: nothing is sent there
            std::vector<uint8_t> rids = c->report_ids;
            if (rids.empty())
                rids.push_back(0);
            if (p.report_id >= 0 && std::find(rids.begin(), rids.end(), uint8_t(p.report_id)) != rids.end())
                std::swap(rids.front(), *std::find(rids.begin(), rids.end(), uint8_t(p.report_id)));
            /* A report the descriptor declares constant (the Leviathan V2 X's report 7) gets no
             * report id in Windows' list, though the device answers on it: the report id the
             * profile expects (its hint's, or the one remembered) is tried first on its
             * interface all the same, so such a device is found and probed like any other */
            if (p.report_id > 0 && c->iface == p.iface
                && std::find(rids.begin(), rids.end(), uint8_t(p.report_id)) == rids.end())
                rids.insert(rids.begin(), uint8_t(p.report_id));
            HANDLE h = Open(c->path, &stop);
            wchar_t note[96];
            swprintf(note, 96, L"%sinterface %d (usage %02X/%02X, %zu report ids): ", tried.empty() ? L"" : L"; ", c->iface,
                     c->caps.UsagePage, c->caps.Usage, c->report_ids.size());
            tried += note;
            if (h == INVALID_HANDLE_VALUE) {
                tried += L"can't open";
                continue;
            }
            for (uint8_t rid : rids) {
                for (uint8_t tid : tids) {
                    Report r = Make(rid, tid, 0x00, 0x81, 0x02), resp {};
                    /* The transaction id that is already known (remembered, or the hint's) gets
                     * the patience of a normal command: a dock busy with its radio answers late,
                     * and moving on to the next id finds the one that addresses the mouse paired
                     * with it - after which the dock's frames would go to the mouse */
                    int st = Exchange(h, r, true, &resp, tid == known_tid ? 50 : 15);
                    /* Half a second wasn't always enough: when Lightswitch starts, Synapse re-paints
                     * every device (it leaves and re-enters its Chroma App state) and the dock is
                     * busy for about five seconds. The remembered id on the remembered interface
                     * gets up to six more seconds before any other id is tried. */
                    for (int again = 0; tid == known_tid && known_tid && (st == STATUS_NEW || st < 0) && c->iface == p.iface
                                        && (p.report_id < 0 || rid == uint8_t(p.report_id)) && again < 6 && !stop;
                         again++) {
                        Sleep(1000);
                        r = Make(rid, tid, 0x00, 0x81, 0x02);
                        resp = {};
                        st = Exchange(h, r, true, &resp, 50);
                    }
                    swprintf(note, 96, L"%02X/%02X=%d ", rid, tid, st);
                    tried += note;
                    if (st == STATUS_SUCCESS) {
                        p.iface = c->iface;
                        p.report_id = rid;
                        p.tid = tid;
                        path_out = c->path;
                        return h;
                    }
                    if (st < 0)
                        break; // this collection takes no such report at all
                    timing::Pause(5);
                }
            }
            Close(h);
        }
        return INVALID_HANDLE_VALUE;
    }

    // ---- Capability probing. Everything below talks to one device that is known to answer.

    static int RowStatus(const Dev& d, bool classic, unsigned row, unsigned cols)
    {
        Report r;
        if (classic) {
            r = Make(d, 0x03, 0x0B, uint8_t(cols * 3 + 4));
            r.args[0] = 0xFF; // frame id
            r.args[1] = uint8_t(row);
            r.args[2] = 0;
            r.args[3] = uint8_t(cols - 1);
        } else {
            r = Make(d, 0x0F, 0x03, uint8_t(cols * 3 + 5));
            r.args[2] = uint8_t(row);
            r.args[3] = 0;
            r.args[4] = uint8_t(cols - 1);
        }
        timing::Pause(3);
        return Exchange(d.handle, r, true, nullptr, 25);
    }

    static int StaticStatus(const Dev& d, Mode mode, uint32_t rgb)
    {
        Report r;
        timing::Pause(3);
        switch (mode) {
        case Mode::Static:
            r = Make(d, 0x0F, 0x02, 0x09);
            r.args[0] = 0x00; // storage: RAM
            r.args[1] = 0x00; // all LEDs
            r.args[2] = 0x01; // static
            r.args[5] = 0x01; // one color
            break;
        case Mode::ClassicStatic:
            r = Make(d, 0x03, 0x0A, 0x04);
            r.args[0] = 0x06; // static effect
            r.args[1] = uint8_t(rgb >> 16);
            r.args[2] = uint8_t(rgb >> 8);
            r.args[3] = uint8_t(rgb);
            return Exchange(d.handle, r, true, nullptr, 25);
        case Mode::LegacyStatic: {
            Report e = Make(d, 0x03, 0x02, 0x03); // LED effect: static
            e.args[0] = 0x00;
            e.args[1] = 0x00; // all LEDs
            e.args[2] = 0x00;
            // (a write that failed stays a failure: it counts toward reopening the device)
            if (int st = Exchange(d.handle, e, true, nullptr, 25); st < 0)
                return st;
            else if (st != STATUS_SUCCESS)
                return STATUS_UNSUPPORTED;
            timing::Pause(3);
            r = Make(d, 0x03, 0x01, 0x05); // LED color
            r.args[0] = 0x00;
            r.args[1] = 0x00;
            r.args[2] = uint8_t(rgb >> 16);
            r.args[3] = uint8_t(rgb >> 8);
            r.args[4] = uint8_t(rgb);
            return Exchange(d.handle, r, true, nullptr, 25);
        }
        default:
            return STATUS_UNSUPPORTED;
        }
        r.args[6] = uint8_t(rgb >> 16);
        r.args[7] = uint8_t(rgb >> 8);
        r.args[8] = uint8_t(rgb);
        return Exchange(d.handle, r, true, nullptr, 25);
    }

    /// Matrix size by trying: rows until one is refused, columns by bisection. Devices that
    /// accept anything (no range check) get the usual size for their kind.
    static void MeasureMatrix(const Dev& d, bool classic, Profile& p, Kind kind)
    {
        const unsigned max_rows = 12, max_cols = 25; // 25 columns fill the 80 argument bytes
        unsigned rows = 1;
        while (rows < max_rows && RowStatus(d, classic, rows, 1) == STATUS_SUCCESS)
            rows++;
        unsigned lo = 1, hi = max_cols;
        while (lo < hi) {
            unsigned mid = (lo + hi + 1) / 2;
            if (RowStatus(d, classic, 0, mid) == STATUS_SUCCESS)
                lo = mid;
            else
                hi = mid - 1;
        }
        unsigned cols = lo;
        bool any_rows = rows >= max_rows, any_cols = cols >= max_cols;
        if (any_rows)
            rows = kind == Kind::Keyboard ? 6 : 1;
        if (any_cols)
            cols = kind == Kind::Keyboard ? 22 : 20;
        p.rows = rows;
        p.cols = cols;
        if (any_rows || any_cols)
            hdrlog::Write("Razer direct: %ls accepts %s%s%s without checking; assuming %ux%u", d.info.name.c_str(),
                          any_rows ? "any row" : "", any_rows && any_cols ? " and " : "", any_cols ? "any width" : "", rows, cols);
    }

    /// Which lighting commands the device takes. Leaves the device mode alone (see Prepare).
    static void Probe(Dev& d, Kind kind)
    {
        Profile& p = d.profile;
        const Hint* hint = FindHint(d.info.pid);
        int ext = RowStatus(d, false, 0, 1);
        if (ext == STATUS_SUCCESS) {
            p.mode = Mode::Matrix;
            if (hint && hint->mode == Mode::Matrix) {
                p.rows = hint->rows;
                p.cols = hint->cols;
            } else {
                MeasureMatrix(d, false, p, kind);
                if (hint)
                    hdrlog::Write("Razer direct: %ls takes %ux%u custom frames, although it was thought to be %ls only; trying them",
                                  d.info.name.c_str(), p.rows, p.cols, ModeName(hint->mode));
            }
            return;
        }
        bool silent = ext == STATUS_NEW;
        if (!silent) {
            int cls = RowStatus(d, true, 0, 1);
            if (cls == STATUS_SUCCESS) {
                p.mode = Mode::ClassicMatrix;
                MeasureMatrix(d, true, p, kind);
                return;
            }
            silent = cls == STATUS_NEW;
        }
        if (silent) {
            /* Frames go in without a word back (the BlackWidow V4 Pro does this), so there is
             * nothing to measure: a hint, else the standard keyboard matrix, else one color
             * sent blind, which every current Razer device understands. */
            p.silent = true;
            if (hint) {
                p.mode = hint->mode;
                p.rows = hint->rows;
                p.cols = hint->cols;
            } else if (kind == Kind::Keyboard) {
                p.mode = Mode::Matrix;
                p.rows = 6;
                p.cols = 22;
            } else {
                p.mode = Mode::Static;
            }
            return;
        }
        // No custom frames: one color, whichever static command it takes
        for (Mode s : { Mode::Static, Mode::ClassicStatic, Mode::LegacyStatic }) {
            int st = StaticStatus(d, s, 0x000000);
            if (st == STATUS_SUCCESS) {
                p.mode = s;
                return;
            }
        }
        p.mode = Mode::Unsupported;
    }

    /// Devices on USB: those already open (and answering) are reported in `kept`, new or
    /// power-cycled ones are opened and returned in `fresh`
    struct ScanResult
    {
        std::map<std::string, Dev> fresh;
        std::set<std::string> kept;
    };

    ScanResult Scan(const Found& the_device, const std::map<std::string, Dev>& current, const std::set<std::string>& on_ids)
    {
        ScanResult result;
        auto& found = result.fresh;
        for (const Found* one : { &the_device }) { // (a loop of one: the body leaves it with `continue`)
            const Found& f = *one;
            const std::string& id = f.key;
            if (auto it = current.find(id); it != current.end()) {
                if (it->second.failures < 3) {
                    // Still there and answering: keep it, and whatever is reached through it
                    result.kept.insert(id);
                    for (const auto& [k, v] : current)
                        if (k.rfind(id + "/", 0) == 0)
                            result.kept.insert(k);
                    continue;
                }
                // Stopped answering although it's still on USB: its handle is stale after a
                // power cycle (eg the Leviathan switched off and on), so open it afresh
                hdrlog::Write("Razer direct: %ls stopped answering; opening it again", it->second.info.name.c_str());
            }
            const Hint* hint = FindHint(f.pid);
            std::wstring paths;
            if (!hint)
                for (const auto& c : f.interfaces)
                    paths += c.path + L"\n";
            if (auto m = mute_until.find(id); m != mute_until.end() && clock::now() < m->second.first && m->second.second == paths)
                continue; // (answered nothing a short while ago)
            Dev d;
            d.info.id = id;
            d.info.pid = f.pid;
            d.pace_ms = hint ? hint->pace_ms : 0;
            if (!f.product.empty())
                d.info.name = f.product;
            else if (hint)
                d.info.name = hint->name;
            if (d.info.name.empty()) {
                wchar_t n[32];
                swprintf(n, 32, L"Razer device %04X", f.pid);
                d.info.name = n;
            }
            // Kind: hint, else what Windows says the interfaces are, else the name
            if (hint) {
                d.info.kind = hint->kind;
            } else {
                d.info.kind = KindFromName(d.info.name);
                if (d.info.kind == Kind::Accessory) {
                    for (const auto& c : f.interfaces) {
                        if (c.caps.UsagePage == 1 && c.caps.Usage == 6)
                            d.info.kind = Kind::Keyboard;
                        else if (c.caps.UsagePage == 1 && c.caps.Usage == 2 && d.info.kind == Kind::Accessory)
                            d.info.kind = Kind::Mouse;
                    }
                }
            }
            bool cached = LoadProfile(f.pid, d.profile);
            // A remembered transaction id that isn't the one the device is known to answer on
            // (see Connect): the known one, and the profile is saved again with it
            bool fix_saved_tid = cached && hint && hint->tid && d.profile.tid != hint->tid;
            if (fix_saved_tid) {
                hdrlog::Write("Razer direct: %ls was remembered with transaction id %02X, but it answers on %02X (the other "
                              "one reaches what is paired with it); using %02X",
                              d.info.name.c_str(), d.profile.tid, hint->tid, hint->tid);
                d.profile.tid = hint->tid;
            }
            if (!cached && hint) {
                d.profile.iface = hint->iface;
                d.profile.report_id = hint->report_id;
                d.profile.tid = hint->tid;
            }
            // A cached profile that no longer connects is thrown away and probed again
            std::wstring tried;
            HANDLE h = Connect(f, d.profile, d.path, tried, stopping);
            if (h == INVALID_HANDLE_VALUE && cached && !stopping) {
                d.profile = Profile();
                if (hint) {
                    d.profile.iface = hint->iface;
                    d.profile.report_id = hint->report_id;
                    d.profile.tid = hint->tid;
                }
                cached = false;
                h = Connect(f, d.profile, d.path, tried, stopping);
            }
            if (stopping) {
                if (h != INVALID_HANDLE_VALUE)
                    Close(h);
                continue; // quitting: nothing more for this device
            }
            bool blind = h == INVALID_HANDLE_VALUE;
            if (blind && !hint) {
                /* Nothing answers, and nothing is known about it: a Razer product of another kind
                 * (a headset, a webcam, a controller) or one that speaks another protocol on that
                 * report. Not sent anything it never said it understands. */
                if (mute_logged.insert(id).second)
                    hdrlog::Write("Razer direct: %ls (%04X) answers no command (%ls); left alone", d.info.name.c_str(), f.pid,
                                  tried.c_str());
                mute_until[id] = { clock::now() + std::chrono::minutes(10), paths };
                continue;
            }
            if (blind) {
                /* Nothing answers. Some devices take every command and show the frames but
                 * never fill in a status (the BlackWidow V4 Pro): those - devices in the hint
                 * table only - are driven blind, on the interface, transaction id and layout of
                 * their hint. Nothing is cached: there was no confirmation to remember. */
                const Candidate* pick = nullptr;
                for (const auto& c : f.interfaces)
                    if (c.protocol && (!pick || (hint && c.iface == hint->iface)))
                        pick = &c;
                if (!pick) {
                    // Listed (a hinted device is always), but no interface takes the protocol's report
                    if (mute_logged.insert(id).second)
                        hdrlog::Write("Razer direct: %ls (%04X) is on USB, but Windows offers no interface with Razer's "
                                      "control report; nothing is sent to it",
                                      d.info.name.c_str(), f.pid);
                    continue;
                }
                d.profile = Profile();
                d.profile.iface = pick->iface;
                d.profile.report_id = hint ? hint->report_id : pick->report_ids.empty() ? 0 : pick->report_ids.front();
                d.profile.tid = hint ? hint->tid : 0x1F;
                d.profile.silent = true;
                if (hint) {
                    d.profile.mode = hint->mode;
                    d.profile.rows = hint->rows;
                    d.profile.cols = hint->cols;
                } else if (d.info.kind == Kind::Keyboard) {
                    d.profile.mode = Mode::Matrix;
                    d.profile.rows = 6;
                    d.profile.cols = 22;
                } else {
                    d.profile.mode = Mode::Static;
                }
                d.path = pick->path;
                h = Open(d.path, &stopping);
                if (h == INVALID_HANDLE_VALUE) {
                    if (!mute_logged.count(id)) {
                        mute_logged.insert(id);
                        hdrlog::Write("Razer direct: %ls (%04X) answers no command and can't be opened for blind frames: %ls",
                                      d.info.name.c_str(), f.pid, tried.c_str());
                    }
                    continue;
                }
                cached = true; // nothing to probe
            }
            mute_logged.erase(id);
            mute_until.erase(id);
            d.handle = h;
            // Probed only when switched on itself (not just a device paired with it): until then
            // the mode stays unknown, and Send probes it on its first frame
            if (!cached && on_ids.count(id)) {
                Probe(d, d.info.kind);
                if (d.profile.Complete())
                    SaveProfile(f.pid, d.info.name, d.profile);
            } else if (fix_saved_tid && !blind && d.profile.Complete()) {
                SaveProfile(f.pid, d.info.name, d.profile);
            }
            d.Describe();
            if (blind)
                hdrlog::Write("Razer direct: %ls (%04X) answers no command (%ls); driving it blind on interface %d, transaction id %02X%s: %ls",
                              d.info.name.c_str(), f.pid, tried.c_str(), d.profile.iface, d.profile.tid,
                              hint ? " as its hint says" : " as a guess", d.info.detail.c_str());
            if (!blind)
                hdrlog::Write("Razer direct: found %ls (%04X, %ls) on interface %d, transaction id %02X: %ls%s%s", d.info.name.c_str(),
                              f.pid, KindName(d.info.kind), d.profile.iface, d.profile.tid, d.info.detail.c_str(),
                              d.profile.silent ? ", answers nothing" : "",
                              cached                              ? " (remembered)"
                                  : d.profile.mode == Mode::Unknown ? " (probed when it is switched on)"
                                                                    : " (probed)");

            /* Receivers and docks: the devices paired with them. A dock busy with its radio
             * (Synapse re-painting everything when Lightswitch starts) doesn't answer in time, and
             * the mouse behind it then went undriven until the next USB change: ask again a few
             * times. */
            if (int st = !blind && !d.profile.silent ? FindPaired(d, found, on_ids) : STATUS_SUCCESS; st == STATUS_NEW || st < 0) {
                pair_retry_id = d.info.id;
                pair_retries = 0;
                pair_retry_at = clock::now() + std::chrono::seconds(10);
            }
            found.emplace(d.info.id, std::move(d));
        }
        return result;
    }

    /// The transaction id that reaches the device paired with a dock: the first one (other than
    /// the dock's own) that answers "serial number" with a serial that isn't the dock's.
    /// `awake`: the paired device answered. Asleep, it gets 1F (what the Mouse Dock Pro uses
    /// for its mouse), and is probed when it wakes.
    static uint8_t PairedTid(const Dev& d, HANDLE h, bool& awake)
    {
        awake = false;
        uint8_t rid = uint8_t(std::max(d.profile.report_id, 0));
        auto serial = [&](uint8_t tid, std::string& out) {
            Report r = Make(rid, tid, 0x00, 0x82, 0x16), resp {};
            if (Exchange(h, r, true, &resp, 25) != STATUS_SUCCESS)
                return false;
            const char* s = reinterpret_cast<const char*>(resp.args);
            out.assign(s, strnlen(s, 22));
            return true;
        };
        std::string dock_serial;
        serial(d.profile.tid, dock_serial);
        const uint8_t fallback = d.profile.tid == 0x1F ? 0x3F : 0x1F;
        for (uint8_t tid : { uint8_t(0x1F), uint8_t(0x3F), uint8_t(0x9F), uint8_t(0x08), uint8_t(0xFF) }) {
            if (tid == d.profile.tid)
                continue;
            std::string s;
            if (!serial(tid, s))
                break; // no answer: the paired device is asleep (each further try would hold the dock)
            if (!s.empty() && s != dock_serial) {
                awake = true;
                // Serial numbers only as a short code: the log goes into public self-test reports
                hdrlog::Write("Razer direct: transaction id %02X reaches the device paired with the %ls (serial #%s; the dock's is #%s)",
                              tid, d.info.name.c_str(), environment::ShortHash(s).substr(0, 6).c_str(),
                              environment::ShortHash(dock_serial).substr(0, 6).c_str());
                return tid;
            }
            timing::Pause(5);
        }
        hdrlog::Write("Razer direct: the device paired with the %ls didn't answer; using transaction id %02X for it",
                      d.info.name.c_str(), fallback);
        return fallback;
    }

    /// The devices paired with a receiver or dock, opened on its interface and added to `found`.
    /// Returns the status of the question (STATUS_NEW: no answer in time).
    int FindPaired(const Dev& d, std::map<std::string, Dev>& found, const std::set<std::string>& on_ids)
    {
        Report q = Make(d, 0x00, 0xBF, 0x50), resp {};
        int st = Exchange(d.handle, q, true, &resp, 25);
        if (st == STATUS_SUCCESS) {
            for (unsigned s = 0; s < resp.args[0] && s * 3 + 3 < sizeof(resp.args); s++) {
                uint16_t pid = uint16_t(resp.args[s * 3 + 2] << 8 | resp.args[s * 3 + 3]);
                if (pid == 0 || pid == 0xFFFF || pid == d.info.pid)
                    continue; // FFFF: an empty pairing slot
                std::string pid_id = d.info.id + "/" + std::to_string(pid);
                if (found.count(pid_id))
                    continue; // the same device in a second slot: it is opened once
                HANDLE mh = Open(d.path, &stopping);
                if (mh == INVALID_HANDLE_VALUE)
                    break;
                const Hint* ch = FindHint(pid);
                Dev md;
                md.info.id = pid_id;
                md.info.pid = pid;
                if (ch) {
                    md.info.name = ch->name;
                    md.info.kind = ch->kind;
                } else {
                    wchar_t n[40];
                    swprintf(n, 40, L"Razer wireless device %04X", pid);
                    md.info.name = n;
                    md.info.kind = Kind::Mouse;
                }
                md.info.name += L" (wireless)";
                md.handle = mh;
                md.path = d.path;
                md.relayed = true;
                md.pace_ms = ch ? ch->pace_ms : 0;
                bool remembered = LoadProfile(pid, md.profile);
                /* The dock's own transaction id reaches the dock, not what is paired with it: on
                 * the Mouse Dock Pro FF is the dock and 1F the Basilisk (asked for their serial
                 * numbers). A remembered profile that gives the paired device the dock's id would send
                 * every frame meant for the mouse to the dock and leave the mouse dark, so it is
                 * thrown away. */
                if (remembered && md.profile.tid == d.profile.tid) {
                    hdrlog::Write("Razer direct: the remembered profile for %ls used the %ls's own transaction id %02X "
                                  "(it reaches the dock); finding the right one",
                                  md.info.name.c_str(), d.info.name.c_str(), md.profile.tid);
                    md.profile = Profile();
                    remembered = false;
                }
                if (!remembered) {
                    md.profile.iface = d.profile.iface;
                    md.profile.report_id = d.profile.report_id;
                    bool awake = false;
                    /* A device of the hint table gets its hint's transaction id without asking.
                     * Asking means a question the dock passes on over its radio, and when the
                     * paired device is away (asleep, or on its own cable or receiver) the dock
                     * takes nothing else for about five seconds: at every start and every reopen
                     * its own frames waited that long, and so did Synapse. */
                    if (ch && ch->tid && ch->tid != d.profile.tid) {
                        md.profile.tid = ch->tid;
                        hdrlog::Write("Razer direct: %ls behind the %ls: transaction id %02X, as its hint says (not asked "
                                      "through the dock)", md.info.name.c_str(), d.info.name.c_str(), md.profile.tid);
                    } else {
                        md.profile.tid = PairedTid(d, mh, awake);
                    }
                    // Probe it now if it is awake and switched on; otherwise on first contact (the
                    // transaction id above was found by asking for serial numbers only)
                    if (awake && on_ids.count(md.info.id)) {
                        Probe(md, md.info.kind);
                        if (md.profile.Complete())
                            SaveProfile(pid, md.info.name, md.profile);
                    } else if (ch) {
                        md.profile.mode = ch->mode;
                        md.profile.rows = ch->rows;
                        md.profile.cols = ch->cols;
                    }
                }
                md.Describe();
                hdrlog::Write("Razer direct: found %ls through the %ls: %ls%s", md.info.name.c_str(), d.info.name.c_str(),
                              md.info.detail.c_str(), md.profile.mode == Mode::Unknown ? " (asleep; probed when it wakes)" : "");
                found.emplace(md.info.id, std::move(md));
            }
        }
        return st;
    }

    /// One frame, the way this device takes it
    bool Send(Dev& d, const std::vector<uint32_t>& colors)
    {
        if (d.profile.mode == Mode::Unknown) {
            // A wireless device that was asleep when found: probe it now that it may be awake
            Report fw = Make(d, 0x00, 0x81, 0x02);
            if (Exchange(d.handle, fw, true, nullptr, 25) != STATUS_SUCCESS)
                return false;
            Probe(d, d.info.kind);
            {
                std::lock_guard g(mutex); // Infos() copies d.info under it, from the lighting thread
                d.Describe();
            }
            hdrlog::Write("Razer direct: %ls probed: %ls", d.info.name.c_str(), d.info.detail.c_str());
            if (d.profile.Complete())
                SaveProfile(d.info.pid, d.info.name, d.profile);
        }
        if (d.profile.mode == Mode::Unsupported) {
            if (!d.mode_logged)
                hdrlog::Write("Razer direct: %ls takes none of the lighting commands Lightswitch knows", d.info.name.c_str());
            d.mode_logged = true;
            return true; // nothing to retry
        }
        /* A device with a pace (see Hint) gets each frame row's and the mode command's answer
         * waited for, and at least its pace after each: sent a millisecond apart, the frame was
         * most likely dropped by a device still busy with it, and only the mode command taken.
         * One that never answers gets the pause alone. Every other device as before. Its answer
         * is looked for 70 ms after the pause (it needs about 31 ms), not the half second a
         * relayed one gets: one that stops answering then costs a frame under the quarter of a
         * second that is logged as a slow frame, not a second per command. */
        const unsigned pace = d.pace_ms;
        bool wait = d.relayed || (pace && !d.profile.silent);
        const int attempts = pace && !d.relayed ? 7 : 50;
        if (OneColour(d.profile.mode)) {
            // In RAM only (storage 0): nothing written to the device's flash, its own saved
            // effect comes back when Lightswitch lets go
            uint32_t rgb = colors.empty() ? 0 : colors[0];
            if (d.mode_logged && !wait) {
                int st = StaticStatus(d, d.profile.mode, rgb);
                return st >= 0;
            }
            int st = StaticStatus(d, d.profile.mode, rgb);
            if (!d.mode_logged)
                hdrlog::Write("Razer direct: %ls %s the one-color command (status %d)", d.info.name.c_str(),
                              st == STATUS_SUCCESS ? "accepted" : st == STATUS_NEW ? "didn't answer" : "rejected", st);
            d.mode_logged = true;
            return st == STATUS_SUCCESS || (!wait && st == STATUS_NEW);
        }
        bool classic = d.profile.mode == Mode::ClassicMatrix;
        unsigned rows = d.info.rows, cols = d.info.cols;
        if (rows > 12 || cols > 25 || !rows || !cols)
            return false; // a row must fit the report's 80 argument bytes
        for (unsigned row = 0; row < rows && !stopping; row++) {
            Report f;
            unsigned first;
            if (classic) {
                f = Make(d, 0x03, 0x0B, uint8_t(cols * 3 + 4));
                f.args[0] = 0xFF;
                f.args[1] = uint8_t(row);
                f.args[2] = 0;
                f.args[3] = uint8_t(cols - 1);
                first = 4;
            } else {
                f = Make(d, 0x0F, 0x03, uint8_t(cols * 3 + 5));
                f.args[2] = uint8_t(row);
                f.args[3] = 0;
                f.args[4] = uint8_t(cols - 1);
                first = 5;
            }
            for (unsigned c = 0; c < cols; c++) {
                size_t idx = row * cols + c;
                uint32_t rgb = idx < colors.size() ? colors[idx] : 0;
                f.args[first + c * 3] = uint8_t(rgb >> 16);
                f.args[first + c * 3 + 1] = uint8_t(rgb >> 8);
                f.args[first + c * 3 + 2] = uint8_t(rgb);
            }
            timing::Pause(1);
            int st = Exchange(d.handle, f, wait, nullptr, attempts, pace);
            // (a paced device that doesn't answer in time is taken as one that never answers)
            if (st < 0 || (wait && st != STATUS_SUCCESS && (d.relayed || st != STATUS_NEW)))
                return false;
        }
        timing::Pause(1);
        Report m;
        if (classic) {
            m = Make(d, 0x03, 0x0A, 0x02); // classic custom effect
            m.args[0] = 0x05;
            m.args[1] = 0x01;
        } else {
            m = Make(d, 0x0F, 0x02, 0x0C); // custom frame mode (extended matrix)
            m.args[0] = 0x00;
            m.args[1] = 0x00;
            m.args[2] = 0x08;
        }
        if (d.mode_logged) {
            int st = Exchange(d.handle, m, wait, nullptr, attempts, pace);
            return st == STATUS_SUCCESS || (!d.relayed && st == STATUS_NEW);
        }
        // First frame: read the device's verdict on the mode command and log it once. Silent
        // devices never fill in a status, so a missing answer only counts for relayed ones,
        // where it means the device is asleep.
        Report resp {};
        int st = Exchange(d.handle, m, true, &resp, attempts, pace);
        d.mode_logged = true;
        hdrlog::Write("Razer direct: %ls %s the custom-mode command (status %d)", d.info.name.c_str(),
                      st == STATUS_SUCCESS ? "accepted" : st == STATUS_NEW ? "didn't answer" : "rejected", st);
        return st == STATUS_SUCCESS || (!d.relayed && st == STATUS_NEW);
    }

    /* The device mode (command 00 04) is left as Synapse has it. Lightswitch used to switch devices
     * to mode 3 ("driver mode", what OpenRGB does), but that is also the mode in which the
     * firmware hands button presses to Synapse instead of acting on the onboard mapping: with
     * Synapse running, remapped buttons (a mouse button set to Print Screen) stopped working
     * until Synapse was restarted and put its own mode back. The custom-frame effect Lightswitch
     * uses shows in normal mode too (OpenRazer never changes the mode for mice and mats). */

    /// Reads the brightness and turns it up when the device is dark (Synapse sets it to 0 on
    /// some devices, and puts that back when a wireless device wakes up), only for now
    /// (NOSTORE): the device's saved brightness is never written, so its own setting is back at
    /// its next power-up. A device whose brightness reads a level follows Lightswitch's level
    /// (`level`, 0-100, -1: none given; see Dev::level_ok and FollowLevel).
    void Prepare(Dev& d, int level)
    {
        if (d.prepared)
            return;
        d.prepared = true;
        if (d.brightness_unreadable)
            return; // its reading means nothing (see below): no point asking every half minute
        /* The Mouse Dock Pro reads 0 whatever it was set to (see below): it is turned up once
         * without the reads before and after, each of which was one more chance for the dock to
         * hold a transfer (see Exchange). A write that didn't go out (it waited behind another
         * program's held read until Windows gave up) is tried again with the next half-minute
         * check; one that went out is not, whether or not its answer could be read. */
        if (d.info.pid == mouse_dock_pro && !d.relayed) {
            Report st = Make(d, 0x0F, 0x04, 0x03);
            st.args[0] = 0x00; // NOSTORE
            st.args[1] = 0x00;
            st.args[2] = 0xFF;
            int status = Exchange(d.handle, st, true);
            DWORD err = GetLastError();
            if (status < 0) {
                if (!stopping)
                    hdrlog::Write("Razer direct: %ls brightness 255 not sent (error %lu); tried again in half a minute",
                                  d.info.name.c_str(), err);
            } else if (d.brightness_unreadable = true; !std::exchange(d.kept_lit, false)) {
                hdrlog::Write("Razer direct: %ls brightness set to 255 (not stored): %s; its reading means nothing, so it is "
                              "not read", d.info.name.c_str(),
                              status == STATUS_SUCCESS ? "ok" : status == STATUS_NEW ? "sent, no answer" : "refused");
            }
            timing::Pause(2);
            return;
        }
        auto read = [&](Report& br) { return ReadBrightness(d, br); };
        // Checked again every half minute: the log gets the first reading and every time it had
        // to be turned up
        bool first = !std::exchange(d.brightness_logged, true);
        Report br {};
        int read_status = read(br);
        d.level_read_at = clock::now();
        if (read_status == STATUS_SUCCESS && d.level_ok) {
            FollowLevel(d, br.args[2], level); // (what a 0 means too)
            timing::Pause(2);
            return;
        }
        if (read_status == STATUS_SUCCESS) {
            const bool dark = br.args[2] == 0;
            if (!dark) {
                d.brightness_seen = true;
                d.dark_said = false;
            }
            if (first || (dark && !d.dark_said))
                hdrlog::Write("Razer direct: %ls brightness %u/255", d.info.name.c_str(), br.args[2]);
            if (!dark) {
                StartFollowing(d, br.args[2]);
                FollowLevel(d, br.args[2], level);
                timing::Pause(2);
                return;
            }
            if (dark) {
                timing::Pause(2);
                const int up = 0xFF;
                Report st = Make(d, 0x0F, 0x04, 0x03);
                st.args[0] = 0x00; // NOSTORE: not kept by the device (0x01, VARSTORE, would be)
                st.args[1] = 0x00;
                st.args[2] = uint8_t(up);
                bool ok = Transact(d.handle, st, true);
                if (!d.dark_said)
                    hdrlog::Write("Razer direct: %ls brightness set to %d (not stored): %s", d.info.name.c_str(), up,
                                  ok ? "ok" : "refused");
                /* The Mouse Dock Pro takes the 255 and still reads 0 straight after (it has no
                 * other brightness to read either): on such a device the reading says nothing,
                 * and turning it up every half minute only filled the log. A device that has read
                 * a level in this run does mean its 0: it is dimmed or asleep for now (a locked
                 * PC, Synapse after a wake) and ignores the write until it wakes, so it is asked
                 * again every half minute, and the log says so once until it reads a level again. */
                timing::Pause(2);
                Report again {};
                const bool reads = ok && read(again) == STATUS_SUCCESS;
                if (reads && again.args[2] > 0) {
                    // It has a brightness that can be read: it follows Lightswitch's level from now on
                    d.brightness_seen = true;
                    d.dark_said = false;
                    d.level_written = true;
                    StartFollowing(d, 0);
                    KeepOwn(d);
                    FollowLevel(d, again.args[2], level);
                    timing::Pause(2);
                    return;
                }
                bool still_dark = !ok || reads;
                if (still_dark && !d.brightness_seen) {
                    d.brightness_unreadable = true; // no second try every half minute
                    if (ok)
                        hdrlog::Write("Razer direct: %ls still reads %u/255 right after that, so its reading means nothing; "
                                      "not checking it again", d.info.name.c_str(), again.args[2]);
                } else if (still_dark && !d.dark_said) {
                    d.dark_said = true;
                    hdrlog::Write("Razer direct: %ls stays at 0/255 for now (it read a level before): checked again every "
                                  "half minute, not said again until it has read a level", d.info.name.c_str());
                }
            }
        } else {
            /* Refused (the Basilisk has brightness per LED only): not asked every half minute.
             * Without an answer of its own, a device on USB is asked again next time: it was busy
             * with another program's commands, whose answers were all that came back (Synapse
             * sets a device up as it appears; the keyboard's check was once off for the rest of
             * the run that way), or it is a wireless mouse on its own receiver that timed out
             * (asleep). One reached through a dock that said it is busy or timed out isn't (each
             * read goes over the radio and holds the dock while it waits); one that said nothing
             * at all is asleep, and is asked again. */
            bool refused = read_status == STATUS_FAILURE || read_status == STATUS_UNSUPPORTED;
            if (refused || (d.relayed && br.status != STATUS_NEW))
                d.brightness_unreadable = true;
            if (refused)
                d.unreadable_wakes = 3; // (it won't say when it wakes either)
            if (first)
                hdrlog::Write("Razer direct: %ls brightness read %s (status %d)", d.info.name.c_str(),
                              refused                   ? "refused"
                              : d.brightness_unreadable ? "not answered; not asked again"
                                                        : "not answered; asked again with every check",
                              read_status);
        }
        timing::Pause(2);
    }

    /// Its own brightness goes into the registry, for as long as Lightswitch's is on it. (One that
    /// only says its stored brightness says its own at the next start too.)
    static void KeepOwn(Dev& d)
    {
        if (d.own_kept || d.live_read != 1 || d.fw_original <= 0)
            return;
        KeepBrightness(d.info.pid, d.fw_original);
        d.own_kept = true;
    }

    /// The device's stored brightness, the one it starts with (-1: it doesn't say)
    int StoredBrightness(Dev& d)
    {
        Report b = Make(d, 0x0F, 0x84, 0x03), br {};
        b.args[0] = 0x01; // VARSTORE
        b.args[1] = 0x00;
        return Exchange(d.handle, b, true, &br) == STATUS_SUCCESS ? br.args[2] : -1;
    }

    /// The device's brightness was read (at `raw`; 0: it was dark and has just been turned up): it
    /// follows Lightswitch's level from now on, and what it had before is kept for when it is let go
    void StartFollowing(Dev& d, int raw)
    {
        d.level_ok = true;
        {
            std::lock_guard g(mutex); // (Woke looks at it)
            d.hand_back_tries = 0;
        }
        if (d.fw_original < 0) {
            d.fw_original = raw;
            const int kept = KeptBrightness(d.info.pid);
            /* Lightswitch's level may still be on it from an earlier run (see OwnBrightnessKey),
             * unless it has started anew since: then it shows its stored brightness. (One that
             * only says its stored brightness says its own.) */
            const int stored = (raw == 0 || kept > 0) && d.live_read == 1 ? StoredBrightness(d) : -1;
            if (raw == 0)
                d.fw_original = kept > 0 ? kept : stored > 0 ? stored : 0xFF;
            else if (kept > 0 && d.live_read == 1 && stored != raw) {
                d.fw_original = kept;
                d.level_written = d.own_kept = true;
            } else if (kept > 0) {
                KeepBrightness(d.info.pid, -1);
            }
        }
        hdrlog::Write("Razer direct: %ls brightness follows Lightswitch's level (its colors go at full), and a level turned "
                      "on the device is Lightswitch's too", d.info.name.c_str());
    }

    /**
     * A device whose brightness follows Lightswitch's level (Dev::level_ok), read at `raw`, with
     * `level` wanted (0-100, -1: none given). What the reading means is brightness_keys::Watch's to
     * say: turned on the device itself (its brightness keys, down to 0 too), Lightswitch's level
     * follows it (Dev::adopted, taken by the lighting thread) and nothing is written until that
     * level comes back as the one wanted; else the device is set to the level wanted, and read
     * back: what it reads is what the next check compares against.
     */
    void FollowLevel(Dev& d, int raw, int level)
    {
        auto now = clock::now();
        brightness_keys::Watch::Now n;
        n.ms = NowMs();
        n.input = n.ms - IdleMs();
        n.level = level;
        n.original = d.fw_original;
        {
            std::lock_guard g(mutex); // (Reassert sets the window from the lighting thread)
            n.settling = now < d.reassert_until || now < d.adopt_after;
            if (std::any_of(d.wanted.begin(), d.wanted.end(), [](uint32_t c) { return c != 0; }))
                d.black_since = {};
            else if (d.black_since == clock::time_point {})
                d.black_since = now;
        }
        // (an effect passes through black too, but not for a second)
        n.lit = d.black_since == clock::time_point {} || now - d.black_since < std::chrono::seconds(1);
        const int before = d.watch.Last();
        const bool doubt = d.watch.InDoubt();
        const auto action = d.watch.Read(raw, n, SynapseRuns);
        if (raw > 0)
            d.dark_logged = false;
        else if (before > 0 && !std::exchange(d.dark_logged, true) && action.what != brightness_keys::Action::Adopt)
            hdrlog::Write("Razer direct: %ls brightness 0/255 (was %d), %s", d.info.name.c_str(), before,
                          d.watch.InDoubt() ? "left dark until it is clear whether its keys did that" : "not by its keys");
        if (action.what == brightness_keys::Action::Adopt) {
            // (a key held or pressed again and again: said once, then not again for a few seconds)
            bool said = raw > 0 && d.adopted_at != clock::time_point {} && now - d.adopted_at < std::chrono::seconds(3);
            d.adopted_at = now;
            {
                std::lock_guard g(mutex);
                d.adopted = action.value;
                d.level_override = false; // (a level that came before this key press doesn't undo it)
            }
            if (!said)
                hdrlog::Write("Razer direct: %ls brightness turned to %d/255 on the device; Lightswitch's level follows (%d%%)",
                              d.info.name.c_str(), raw, action.value);
            shared.LevelChanged();
            return;
        }
        if (action.what != brightness_keys::Action::Set)
            return;
        const int want = action.value;
        if (doubt && level > 0)
            hdrlog::Write("Razer direct: %ls brightness is back at Lightswitch's level (its keys didn't change it)", d.info.name.c_str());
        KeepOwn(d); // (first: this run may not get to put it back)
        Report st = Make(d, 0x0F, 0x04, 0x03);
        st.args[0] = 0x00; // NOSTORE: the device's own setting is back at its next power-up
        st.args[1] = 0x00;
        st.args[2] = uint8_t(want);
        timing::Pause(2);
        bool ok = Transact(d.handle, st, true);
        timing::Pause(2);
        Report again {};
        int now_raw = ReadBrightness(d, again) == STATUS_SUCCESS ? again.args[2] : -1;
        d.level_written |= ok;
        d.watch.Wrote(ok, want, now_raw, level, NowMs());
        if ((!ok || now_raw != want) && !d.level_refused_said && !stopping) {
            d.level_refused_said = true;
            hdrlog::Write("Razer direct: %ls didn't take brightness %d for level %d%% (%s, reads %d); tried again after a while "
                          "(said once)", d.info.name.c_str(), want, level, ok ? "taken" : "refused", now_raw);
        }
    }

    /// Reads a device's brightness (AskBrightness), and tells its watch when that failed: one that
    /// couldn't be read for a while was off, asleep or out of reach (a keyboard on its own
    /// receiver, say), and what it reads first when it is back is no key press.
    int ReadBrightness(Dev& d, Report& br)
    {
        int st = AskBrightness(d, br);
        if (st != STATUS_SUCCESS)
            d.watch.Unread(NowMs(), st < 0);
        return st;
    }

    /// The brightness as shown now where the device says it (see Dev::live_read), else as stored.
    /// Returns the status, as Exchange.
    int AskBrightness(Dev& d, Report& br)
    {
        if (d.live_read != 0) {
            Report b = Make(d, 0x0F, 0x84, 0x03);
            b.args[0] = 0x00; // as shown now (0x01, VARSTORE: as stored)
            b.args[1] = 0x00;
            int st = Exchange(d.handle, b, true, &br);
            if (st == STATUS_SUCCESS || d.live_read == 1) {
                if (st == STATUS_SUCCESS && d.live_read < 0) {
                    d.live_read = 1;
                    hdrlog::Write("Razer direct: %ls says its brightness as shown now", d.info.name.c_str());
                }
                return st;
            }
            if (st == STATUS_FAILURE || st == STATUS_UNSUPPORTED) {
                d.live_read = 0;
                hdrlog::Write("Razer direct: %ls doesn't say its brightness as shown now; its stored one is read", d.info.name.c_str());
            } else {
                return st; // (no answer: asked the same way next time)
            }
        }
        Report b = Make(d, 0x0F, 0x84, 0x03);
        b.args[0] = 0x01; // VARSTORE
        b.args[1] = 0x00;
        return Exchange(d.handle, b, true, &br);
    }

    /// Reads a device whose brightness follows Lightswitch's level, for its brightness keys (see
    /// level_check). On this unit's thread, without the mutex.
    void CheckLevel(Dev& d, int level)
    {
        Report br {};
        if (ReadBrightness(d, br) == STATUS_SUCCESS)
            FollowLevel(d, br.args[2], level);
        d.level_read_at = clock::now();
    }

    /// When a device's brightness is read again (see level_check)
    static clock::duration LevelCheckAfter(const Dev& d)
    {
        const int64_t now = NowMs();
        if (d.watch.Gone(now))
            return level_check_gone;
        return d.watch.Moving(now) ? clock::duration(level_check_moving) : clock::duration(level_check);
    }

    /// The brightness a device had when it was first read, back on it (it followed Lightswitch's
    /// level until now: see Dev::level_ok). Not stored by the device either way. On this unit's
    /// thread, without the mutex; the device lock is taken as for a frame. One that doesn't take
    /// it (a mouse asleep behind its dock) is still owed it: see HandBackOwed.
    void RestoreBrightness(Dev& d)
    {
        // (a device that only says its stored brightness reads the same after a write from here)
        const bool changed = d.level_written || (d.watch.Last() >= 0 && d.watch.Last() != d.fw_original);
        d.level_ok = false;
        bool ok = false;
        if (d.fw_original > 0 && changed && d.handle != INVALID_HANDLE_VALUE) {
            HANDLE guard = shared.guard;
            bool held = shared.holding, locked = false;
            if (!held && guard) {
                /* At a quit the units give their devices back side by side, and one waiting for a mouse
                 * asleep behind its dock holds the lock for up to hand_back_ms: the others outwait it
                 * (this is their only try) */
                DWORD w = WaitForSingleObject(guard, stopping && !d.relayed ? hand_back_ms + 500 : 500);
                locked = w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
            }
            if (held || locked || !guard) {
                Until until(d.handle, hand_back_over); // (a quit waits for this one, for a moment)
                Report st = Make(d, 0x0F, 0x04, 0x03);
                st.args[0] = 0x00; // NOSTORE
                st.args[1] = 0x00;
                st.args[2] = uint8_t(d.fw_original);
                int status = Exchange(d.handle, st, true);
                ok = status == STATUS_SUCCESS;
                if (ok || d.hand_back_tries == 0)
                    hdrlog::Write("Razer direct: %ls brightness back to its own %d/255: %s", d.info.name.c_str(), d.fw_original,
                                  ok                                                              ? "ok"
                                  : status == STATUS_FAILURE || status == STATUS_UNSUPPORTED ? "refused"
                                  : stopping ? "no answer (quitting); its own is kept for the next start"
                                             : "no answer; tried again when it wakes, and after a while");
                if (status == STATUS_FAILURE || status == STATUS_UNSUPPORTED)
                    ok = true; // (nothing more to try)
            }
            if (locked)
                ReleaseMutex(guard);
        } else {
            ok = true;
        }
        std::lock_guard g(mutex); // (Woke looks at the tries, and brings the next one forward)
        if (!ok) {
            // Half a minute, a minute, two... half an hour; given up after a dozen
            d.level_written = true;
            KeepOwn(d);
            d.hand_back_at = clock::now() + std::chrono::seconds(std::min(30 << std::min(d.hand_back_tries, 6), 1800));
            d.hand_back_tries++;
            return;
        }
        if (d.own_kept)
            KeepBrightness(d.info.pid, -1);
        d.fw_original = -1;
        d.level_written = d.own_kept = false;
        d.hand_back_tries = 0;
        d.watch = {};
    }

    /// Let go of a device. Nothing to send but its own brightness: the device mode was never
    /// changed, and Synapse paints its own effect again once Lightswitch's frames stop.
    void Release(Dev& d)
    {
        RestoreBrightness(d);
        if (!d.prepared)
            return;
        d.prepared = false;
        d.mode_logged = false;
        d.shown.clear();
    }

    /// Whether a device that nothing is wanted of any more (switched off in the list while the dock
    /// it is reached through stays, or nothing is driven) still has Lightswitch's brightness, and
    /// is to be tried now. Under mutex, on this unit's thread.
    bool HandBackOwed(const std::string& id, const Dev& d, clock::time_point now) const
    {
        return (d.level_written || d.level_ok) && (!enabled || d.wanted.empty()) && d.hand_back_tries < 12 && now >= d.hand_back_at
            && d.handle != INVALID_HANDLE_VALUE && !set_aside.count(id);
    }

    /// Sets aside the devices reached through this one whose model is on USB by a cable of its
    /// own, and takes them back once it isn't (see on_cable). Under mutex, on this unit's thread.
    void ApplyCable(clock::time_point now)
    {
        for (auto& [id, d] : devices) {
            if (!d.relayed)
                continue;
            auto cable = on_cable.find(Model(d.info.pid));
            if (cable != on_cable.end()) {
                if (!not_on_cable.count(id) && set_aside.insert(id).second)
                    hdrlog::Write("Razer direct: %ls is taken to be on USB directly, as %ls; nothing is sent to it through "
                                  "the %ls while that is there (if a mouse moves through the dock, it is another one, and "
                                  "it is driven again)",
                                  d.info.name.c_str(), cable->second.c_str(), label.c_str());
                continue;
            }
            not_on_cable.erase(id);
            if (set_aside.erase(id)) {
                hdrlog::Write("Razer direct: %ls is no longer on USB directly; it is sent its colors through the %ls again",
                              d.info.name.c_str(), label.c_str());
                // (as if fresh: it is back on the dock's radio a moment after the cable goes)
                d.failures = 0;
                d.run_failed = 0;
                d.run_longest = 0;
                d.sent.clear();
                d.retry_after = now + std::chrono::seconds(2);
                dirty = true;
            }
        }
    }

    void Run()
    {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch Razer device");
        auto last_refresh = clock::now(), last_relayed_refresh = clock::now();
        std::unique_lock lock(mutex);
        while (!quit) {
            poke = false;
            auto now = clock::now();
            if (!enabled) {
                bool any = false;
                for (auto& [id, d] : devices)
                    any |= d.prepared;
                if (any) {
                    const auto aside = set_aside;
                    lock.unlock();
                    for (auto& [id, d] : devices)
                        if (!aside.count(id))
                            Release(d);
                        else
                            d.prepared = false;
                    lock.lock();
                    hdrlog::Write("Razer direct: %ls handed back to Synapse", label.c_str());
                }
            }
            // Open (or reopen) what the last look at USB found: at the start, whenever the
            // coordinator has looked again, and after the device stopped answering
            if (enabled && rescan) {
                rescan = false;
                Found f = found;
                std::set<std::string> on_ids = switched_on;
                lock.unlock();
                auto scanned = Scan(f, devices, on_ids); // the map itself only changes below, on this thread
                lock.lock();
                std::map<std::string, Dev> next;
                for (auto& [id, d] : devices) {
                    if (scanned.kept.count(id)) {
                        next.emplace(id, std::move(d));
                        continue;
                    }
                    auto fresh = scanned.fresh.find(id);
                    if (fresh != scanned.fresh.end()) {
                        // opened again: keep its colors, its level and the brightness it had before
                        fresh->second.wanted = d.wanted;
                        fresh->second.wanted_level = d.wanted_level;
                        fresh->second.fw_original = d.fw_original;
                        fresh->second.level_written = d.level_written;
                        fresh->second.own_kept = d.own_kept;
                        fresh->second.hand_back_tries = d.hand_back_tries;
                    } else {
                        hdrlog::Write("Razer direct: %ls gone", d.info.name.c_str());
                    }
                    if (d.handle != INVALID_HANDLE_VALUE)
                        Close(d.handle);
                }
                for (auto& [id, d] : scanned.fresh) {
                    if (!d.relayed)
                        d.reassert_until = clock::now() + reassert_window; // (Synapse sets it up too)
                    else
                        d.adopt_after = clock::now() + wake_settle; // (likewise: see Dev::adopt_after)
                    next.emplace(id, std::move(d));
                }
                devices = std::move(next);
                dirty = true;
            }
            // A dock that didn't say in time what is paired with it: ask again (the map only
            // changes on this thread, so the dock entry stays put while the lock is let go)
            if (enabled && !pair_retry_id.empty() && now >= pair_retry_at) {
                auto dock = devices.find(pair_retry_id);
                if (dock == devices.end()) {
                    pair_retry_id.clear();
                } else {
                    std::set<std::string> on_ids = switched_on;
                    lock.unlock();
                    std::map<std::string, Dev> paired;
                    int st = FindPaired(dock->second, paired, on_ids);
                    lock.lock();
                    bool unanswered = st == STATUS_NEW || st < 0; // no answer in time, or Windows gave up on the busy dock
                    if (unanswered && ++pair_retries < 6) {
                        pair_retry_at = clock::now() + std::chrono::seconds(15);
                    } else {
                        if (unanswered)
                            hdrlog::Write("Razer direct: %ls never said what is paired with it; its wireless devices "
                                          "are left to Synapse until the next USB change", dock->second.info.name.c_str());
                        pair_retry_id.clear();
                    }
                    for (auto& [id, d] : paired) {
                        if (devices.count(id)) {
                            Close(d.handle);
                            continue;
                        }
                        d.adopt_after = clock::now() + wake_settle; // (as for one found at once)
                        devices.emplace(id, std::move(d));
                        dirty = true;
                    }
                }
            }
            /* Every second send the current frame again, in case something reset a device or
             * painted over it: Synapse 4 has no device lock to hold, so whenever it puts its own
             * effect back (a profile switch, a device waking up) that stays until the next frame
             * from here. It was three seconds, long enough to look like a change that didn't take. */
            if (enabled && now - last_refresh > std::chrono::seconds(1)) {
                last_refresh = now;
                /* Not wireless devices reached through a dock or receiver: every command for one
                 * goes over the radio and holds the dock until the device answers (when it doesn't,
                 * the Mouse Dock Pro gives up on it after about a second, and Exchange waits up to
                 * about three quarters of one: its last read may be cut 250 ms after its patience),
                 * and Synapse talks to the same dock for its settings and button mappings.
                 * Resending to them every second kept the dock busy most of the time; they get the
                 * frame again every half minute (and at once on a change). */
                bool relayed_due = now - last_relayed_refresh >= std::chrono::seconds(30);
                if (relayed_due)
                    last_relayed_refresh = now;
                for (auto& [id, d] : devices) {
                    if (!d.relayed && d.refresh_pause_s && now - d.last_slow > std::chrono::minutes(10)) {
                        d.refresh_pause_s = 0;
                        hdrlog::Write("Razer direct: %ls has taken every frame promptly for ten minutes; its frame is sent "
                                      "again every second", d.info.name.c_str());
                    }
                    bool due = d.relayed                 ? relayed_due
                        : now < d.reassert_until ? now >= d.reassert_next
                                                 : !d.refresh_pause_s || now >= d.refresh_after;
                    if (due)
                        d.sent.clear();
                    /* Something keeps setting the Mouse Dock Pro's brightness back to 0 (found
                     * at 0 again within half a minute), and Synapse dims devices
                     * when the PC idles: check every device's brightness every half minute (one
                     * read; turned up only when it is near 0) */
                    if (relayed_due)
                        d.prepared = false;
                    /* Synapse switches the dock off too once nobody has used the PC for a while,
                     * and it doesn't say so: from the first idle minute on its brightness is set
                     * again with every check, without a line in the log. */
                    if (relayed_due && !d.relayed && d.info.pid == mouse_dock_pro && d.brightness_unreadable
                        && IdleMs() >= brightness_keys::Watch::away_ms && SynapseRuns()) {
                        d.brightness_unreadable = false;
                        d.kept_lit = true;
                    }
                    // The hour's count of slow frames for a wireless device (see Dev::tally_since)
                    if (d.tally_since != clock::time_point {} && now - d.tally_since >= std::chrono::hours(1)) {
                        if (d.tally_slow)
                            hdrlog::Write("Razer direct: in the last hour %d%s frames for %ls took a quarter of a second or more "
                                          "or failed: %d failed, the longest took %lld ms",
                                          d.tally_slow, d.tally_said ? " more" : "", d.info.name.c_str(), d.tally_failed,
                                          d.tally_longest);
                        d.tally_since = {};
                        d.tally_slow = d.tally_failed = 0;
                        d.tally_longest = 0;
                        d.tally_said = false;
                    }
                }
                dirty = true;
            }
            // A wireless device that just woke up: its frame again at the times set by Woke()
            auto next_wake = now + std::chrono::seconds(1);
            for (auto& [id, d] : devices) {
                if (d.wake_resends.empty())
                    continue;
                if (now >= d.wake_resends.front()) {
                    d.wake_resends.erase(d.wake_resends.begin());
                    d.sent.clear();
                    d.retry_after = {};
                    dirty = true;
                }
                if (!d.wake_resends.empty())
                    next_wake = std::min(next_wake, d.wake_resends.front());
            }
            // (every time round: a device just found through the dock gets no frame before this)
            ApplyCable(now);
            if (enabled && dirty) {
                dirty = false;
                for (auto& [id, d] : devices) {
                    if (std::exchange(d.reprepare, false))
                        d.prepared = false;
                    if (std::exchange(d.level_override, false))
                        d.watch.LevelGiven();
                    if (std::exchange(d.reassert_brightness, false)) {
                        d.prepared = false;
                        // (the dock's reading means nothing: its brightness is set again without one)
                        d.brightness_unreadable = false;
                    }
                    if (d.wanted.empty() || d.wanted == d.sent || set_aside.count(id))
                        continue;
                    if (now < d.retry_after) {
                        // (woken for it when its time comes, not polled until then)
                        next_wake = std::min(next_wake, d.retry_after);
                        continue;
                    }
                    auto colors = d.wanted;
                    int level = d.wanted_level;
                    const bool asleep = d.relayed && d.failures >= 3; // (Woke changes failures, under mutex)
                    lock.unlock();
                    // The device lock: held by the coordinator while there is one to hold, else
                    // taken for this frame
                    HANDLE guard = shared.guard;
                    bool held = shared.holding;
                    bool locked = false;
                    if (!held && guard) {
                        DWORD w = WaitForSingleObject(guard, 2000);
                        locked = w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
                    }
                    bool may = held || locked || !guard;
                    /* A wireless device's time counts its brightness check too: on one that doesn't
                     * answer, that read waits on the dock as long as the frame does. One that sleeps
                     * isn't asked at all (it is asked once it answers again): that was a second
                     * five-second wait on the dock for every try. */
                    auto prepare_started = clock::now();
                    if (may && !asleep)
                        Prepare(d, level);
                    auto send_started = clock::now();
                    // (at full with its brightness at the level, else dimmed here: see Dev::level_ok)
                    bool ok = may && Send(d, d.level_ok ? colors : Dimmed(colors, level));
                    DWORD err = ok ? 0 : GetLastError();
                    // A slow frame holds up the next ones for this device (and for what is reached
                    // through it): worth a line, once a minute, since it is what a lagging color
                    // change looks like
                    auto send_took = std::chrono::duration_cast<std::chrono::milliseconds>(
                        clock::now() - (d.relayed ? prepare_started : send_started)).count();
                    if (ok && !d.first_frame_logged) {
                        d.first_frame_logged = true;
                        hdrlog::Write("Razer direct: %ls first frame sent in %lld ms", d.info.name.c_str(), static_cast<long long>(send_took));
                    }
                    /* A frame that takes a second or more found the device busy with something else
                     * (it takes nothing for a few seconds while it waits on its radio): sending it
                     * the same frame every second then only kept a command of ours queued on it
                     * most of the time. Its routine resend is spaced out instead: half a minute,
                     * doubling while it stays slow, up to five minutes. */
                    bool spaced_out = false;
                    if (send_took >= 1000 && !d.relayed) {
                        std::lock_guard g(mutex); // (Reassert sets the window from the lighting thread)
                        int before = d.refresh_pause_s;
                        // (not while it is being painted again after somebody came back: see Dev::reassert_until)
                        if (clock::now() >= d.reassert_until)
                            d.refresh_pause_s = before ? std::min(before * 2, 300) : 30;
                        else
                            d.reassert_next = clock::now() + std::chrono::seconds(5);
                        d.last_slow = clock::now();
                        spaced_out = d.refresh_pause_s != before;
                    }
                    if (!d.relayed && d.refresh_pause_s)
                        d.refresh_after = clock::now() + std::chrono::seconds(d.refresh_pause_s);
                    /* A wireless device: while it is asleep its tries are only counted (said when it
                     * answers again); while it answers, the first slow frame of the hour that went
                     * through is said and the rest are counted for the hour's line. Failures wait
                     * until a frame gets through (see Dev::run_failed): three in a row is it gone
                     * to sleep, said on its own. */
                    if (asleep && may && !ok)
                        d.asleep_tries++;
                    if (d.relayed && !asleep && may && !ok) {
                        d.run_failed++;
                        d.run_longest = std::max<long long>(d.run_longest, send_took);
                    }
                    if (d.relayed && !asleep && may && ok && (send_took >= 250 || d.run_failed)) {
                        if (d.tally_since == clock::time_point {})
                            d.tally_since = send_started;
                        d.tally_slow += d.run_failed;
                        d.tally_failed += d.run_failed;
                        d.tally_longest = std::max(d.tally_longest, d.run_longest);
                        d.run_failed = 0;
                        d.run_longest = 0;
                        if (send_took >= 250 && !d.tally_said) {
                            d.tally_said = true;
                            hdrlog::Write("Razer direct: a frame for %ls took %lld ms; any more that slow in the next hour "
                                          "are counted and said then", d.info.name.c_str(), static_cast<long long>(send_took));
                        } else if (send_took >= 250) {
                            d.tally_slow++;
                            d.tally_longest = std::max<long long>(d.tally_longest, send_took);
                        }
                    }
                    // (not a frame the quit cut short)
                    if (!d.relayed && send_took >= 250 && !stopping
                        && (spaced_out || send_started - d.slow_logged > std::chrono::minutes(1))) {
                        d.slow_logged = send_started;
                        wchar_t spacing[96] = L"";
                        if (spaced_out)
                            swprintf(spacing, 96, L"; its unchanged frame is now sent again every %d s instead of every second",
                                     d.refresh_pause_s);
                        hdrlog::Write("Razer direct: a frame for %ls took %lld ms%s%ls", d.info.name.c_str(),
                                      static_cast<long long>(send_took), ok ? "" : " and failed", spacing);
                    }
                    /* A routine resend of what the device already shows that failed isn't tried
                     * again at once (the device is busy; another try would only queue behind it):
                     * it comes round again with the next resend. Failures still count. */
                    bool routine = may && !d.relayed && !ok && d.mode_logged && !d.shown.empty() && colors == d.shown;
                    if (locked)
                        ReleaseMutex(guard);
                    lock.lock();
                    if (ok) {
                        d.sent = colors;
                        d.shown = colors;
                        if (d.failures >= 3 && d.relayed) {
                            auto asleep_min = std::chrono::duration_cast<std::chrono::minutes>(clock::now() - d.asleep_since).count();
                            hdrlog::Write("Razer direct: %ls answering again, after %lld min (%d tries in that time%s)",
                                          d.info.name.c_str(), static_cast<long long>(asleep_min), d.asleep_tries,
                                          d.moved ? "; it moved" : "");
                            // Woken up: Synapse may have dimmed it again; check on the next frame
                            d.prepared = false;
                            if (d.unreadable_wakes < 3) {
                                d.unreadable_wakes++; // (it may have been half asleep when it was asked)
                                d.brightness_unreadable = false;
                            }
                            d.adopt_after = clock::now() + wake_settle;
                        } else if (d.failures >= 3) {
                            hdrlog::Write("Razer direct: %ls answering again", d.info.name.c_str());
                        }
                        d.failures = 0;
                        /* A wireless device behind a dock: at most a frame every two seconds, even
                         * while an effect animates, so the dock stays free for Synapse */
                        if (d.relayed)
                            d.retry_after = clock::now() + std::chrono::seconds(2);
                    } else {
                        if (routine)
                            d.sent = colors; // (wanted may have changed meanwhile: that is still sent)
                        dirty = true;
                        /* A sleeping wireless device: try again later, others shortly. Each try on a
                         * sleeping one keeps its dock busy (for five seconds, before a held read of
                         * the Mouse Dock Pro was cut short; now about a second, the dock's own wait
                         * for the mouse), during which the dock's own lights and Synapse get
                         * nothing through: half a minute, then - once it is clear that
                         * it sleeps - two minutes, or half an hour when its movement is watched for
                         * (it is sent its frame the moment it moves after a pause, and every two
                         * minutes while it keeps moving, see Woke). It was ten minutes: a five-second
                         * stall of the dock every ten minutes all night, for a wake that its
                         * movement shows anyway. */
                        const int asleep_retry_min = shared.wake_watch ? 30 : 2;
                        if (++d.failures == 3) {
                            if (d.relayed) {
                                d.asleep_since = clock::now();
                                d.asleep_tries = 0;
                                d.moved = false;
                                d.run_failed = 0; // (said here, not in the hour's count)
                                d.run_longest = 0;
                                if (shared.wake_watch)
                                    hdrlog::Write("Razer direct: %ls not answering (error %lu): asleep or out of reach; tried "
                                                  "again every 30 minutes, every 2 while it moves, and at once when it moves "
                                                  "after a pause, without a line for each try", d.info.name.c_str(), err);
                                else
                                    hdrlog::Write("Razer direct: %ls not answering (error %lu): asleep or out of reach; tried "
                                                  "again every 2 minutes, without a line for each try", d.info.name.c_str(), err);
                            } else {
                                hdrlog::Write("Razer direct: %ls not answering (error %lu)", d.info.name.c_str(), err);
                                // Unplugged or power-cycled? A fresh look at USB drops or reopens it
                                shared.enumerate_wanted = true;
                            }
                        }
                        d.retry_after = clock::now()
                            + (!d.relayed       ? std::chrono::milliseconds(500)
                               : d.failures < 3 ? std::chrono::milliseconds(30000)
                                                : std::chrono::milliseconds(asleep_retry_min * 60000));
                    }
                    if (quit)
                        break;
                }
                if (dirty)
                    next_wake = std::min(next_wake, clock::now() + std::chrono::milliseconds(100));
            }
            // A device let go of while others of this unit stay (its brightness wasn't given back yet)
            for (auto& [id, d] : devices) {
                if (quit || !HandBackOwed(id, d, clock::now()))
                    continue;
                lock.unlock();
                Release(d);
                lock.lock();
                d.sent.clear();
            }
            /* The brightness keys: a device whose brightness follows Lightswitch's level is read
             * every level_check between frames, so a level turned on it shows in Lightswitch at
             * once. Only a device on USB itself that is driven; not while another program holds
             * the device lock (it is read the next time round). */
            if (enabled && !quit) {
                for (auto& [id, d] : devices) {
                    if (!d.level_ok || d.relayed || d.handle == INVALID_HANDLE_VALUE || d.wanted.empty() || set_aside.count(id))
                        continue;
                    auto due = d.level_read_at + LevelCheckAfter(d);
                    if (clock::now() < due) {
                        next_wake = std::min(next_wake, due);
                        continue;
                    }
                    int level = d.wanted_level;
                    lock.unlock();
                    HANDLE guard = shared.guard;
                    bool held = shared.holding, locked = false;
                    if (!held && guard) {
                        DWORD w = WaitForSingleObject(guard, 0);
                        locked = w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
                    }
                    if (held || locked || !guard)
                        CheckLevel(d, level);
                    else
                        d.level_read_at = clock::now();
                    if (locked)
                        ReleaseMutex(guard);
                    lock.lock();
                    next_wake = std::min(next_wake, d.level_read_at + LevelCheckAfter(d));
                    if (quit)
                        break;
                }
            }
            // New colors wake the thread at once; otherwise it comes back for retries and the
            // once-a-second refresh
            cond.wait_until(lock, std::max(next_wake, clock::now() + std::chrono::milliseconds(100)),
                            [this] { return quit || (enabled && rescan) || poke; });
            if (!quit && !dirty) {
                for (auto& [id, d] : devices)
                    dirty |= !d.wanted.empty() && d.wanted != d.sent && !set_aside.count(id);
            }
        }
        const auto aside = set_aside;
        lock.unlock();
        for (auto& [id, d] : devices)
            if (!aside.count(id)) // (it is on its cable; its own is kept for the next start)
                Release(d);
    }

    // ---- What the coordinator asks of a unit

    /// A fresh look at USB: the device's interfaces as they are now
    void Update(Found f)
    {
        {
            std::lock_guard lock(mutex);
            found = std::move(f);
            rescan = true;
        }
        cond.notify_all();
    }

    /// Which of this unit's devices the user switched on (only those are probed)
    void SetSwitchedOn(const std::set<std::string>& on_ids)
    {
        std::lock_guard lock(mutex);
        switched_on = on_ids;
    }

    /// The Razer devices on USB by a cable of their own (see on_cable)
    void SetOnCable(const std::map<std::wstring, std::wstring>& models)
    {
        {
            std::lock_guard lock(mutex);
            if (on_cable == models)
                return;
            on_cable = models;
            poke = true;
        }
        cond.notify_all();
    }

    void SetEnabled(bool on)
    {
        {
            std::lock_guard lock(mutex);
            enabled = on;
            rescan = on;
            for (auto& [id, d] : devices)
                d.sent.clear();
        }
        cond.notify_all();
    }

    /// The mouse behind this unit's dock or receiver (USB product id `host_pid`) moved after
    /// a pause: it may have just woken up, and Synapse paints a waking device over (in its
    /// Chroma App state with nothing; dark). Send its frame now and a few times more while
    /// Synapse gets round to that.
    ///
    /// Without `after_pause` it is still moving (said at most every ten seconds, see WatchProc).
    /// A mouse in use that missed three frames isn't asleep, whatever its answers say: it is
    /// tried again within two minutes, not half an hour (in one afternoon a mouse taken for
    /// asleep moved within a minute three times, and one in steady use never pauses for 20 s).
    void Woke(uint16_t host_pid, bool after_pause)
    {
        bool any = false;
        {
            std::lock_guard lock(mutex);
            bool hosts = false;
            for (const auto& [id, d] : devices)
                hosts |= !d.relayed && d.info.pid == host_pid;
            if (!hosts)
                return;
            auto now = clock::now();
            if (!after_pause) {
                for (auto& [id, d] : devices) {
                    if (!d.relayed || d.failures < 3 || set_aside.count(id))
                        continue;
                    d.moved = true;
                    d.retry_after = std::min(d.retry_after, now + std::chrono::minutes(2));
                }
                return;
            }
            for (auto& [id, d] : devices) {
                if (!d.relayed)
                    continue;
                any = true;
                if (set_aside.erase(id)) {
                    // A mouse of its model is on its own cable, and a mouse moved through the dock:
                    // not the one on the cable (see on_cable)
                    not_on_cable.insert(id);
                    auto cable = on_cable.find(Model(d.info.pid));
                    hdrlog::Write("Razer direct: a mouse moved through the %ls while %ls is on USB directly: another one, "
                                  "so %ls is sent its colors through the dock again", label.c_str(),
                                  cable != on_cable.end() ? cable->second.c_str() : L"one of its model", d.info.name.c_str());
                    d.failures = 0;
                    d.sent.clear();
                    d.retry_after = {};
                } else if (d.failures >= 3) {
                    d.moved = true; // (said when it answers again)
                }
                if (d.hand_back_tries)
                    d.hand_back_at = std::min(d.hand_back_at, now + std::chrono::seconds(1));
                // (a second first: the radio link takes a moment after the wake)
                d.wake_resends = { now + std::chrono::seconds(1), now + std::chrono::seconds(4), now + std::chrono::seconds(10),
                                   now + std::chrono::seconds(25) };
            }
            if (any)
                poke = true;
        }
        if (any)
            cond.notify_all();
    }

    /* Somebody is back: an unlock, a wake, the displays on. Synapse then sets every Razer device
     * up again, one after another, for up to about two minutes (measured: 102 s after an unlock,
     * 99 s after the displays came on), and the Mouse Dock Pro last, after a minute or more of
     * asking its mouse through it. Every device on USB itself (not reached through a dock or
     * receiver) gets its frame now, and again every second for the next three minutes, or
     * every five seconds after a frame that took a second or more (see Dev::reassert_until); its
     * brightness is checked with the next frame, and the Mouse Dock Pro's is set to full again
     * (one write, no read, see Prepare). Each time counts from its own moment, also while an
     * earlier window is open: Synapse starts over with every lock and unlock (seen: Lightswitch
     * started two minutes before an unlock had stopped 55 seconds after it, and Synapse set the
     * devices up until 71 seconds after it). It is the same when the PC is locked: Synapse then
     * puts every device on an effect of its own (a rainbow), and they are to be dark. A
     * device reached through a dock is left to its half-minute resend: each of its frames reads
     * its answer through the dock, and every read of the dock can hold it for five seconds.
     * Returns whether this unit has a device of the first kind. */
    bool Reassert(clock::time_point until)
    {
        bool any = false;
        {
            std::lock_guard lock(mutex);
            if (!enabled)
                return false; // (nothing is driven: nothing to paint again)
            for (auto& [id, d] : devices) {
                if (d.relayed)
                    continue;
                any = true;
                d.reassert_until = std::max(d.reassert_until, until);
                d.reassert_next = {};
                // (Synapse starts over each time, so its brightness is waited out in full)
                d.adopt_after = std::max(d.adopt_after, until);
                d.sent.clear();
                d.reprepare = true; // (taken by the unit's thread before the frame, see Dev::reprepare)
                if (d.info.pid == mouse_dock_pro)
                    d.reassert_brightness = true;
            }
            if (any)
                dirty = poke = true;
        }
        if (any)
            cond.notify_all();
        return any;
    }

    /// Send everything again (something else may have painted over it)
    void Invalidate()
    {
        {
            std::lock_guard lock(mutex);
            for (auto& [id, d] : devices)
                d.sent.clear();
            dirty = poke = true;
        }
        cond.notify_all();
    }

    std::vector<DeviceInfo> Infos() const
    {
        std::lock_guard lock(mutex);
        std::vector<DeviceInfo> result;
        for (const auto& [id, d] : devices)
            result.push_back(d.info);
        return result;
    }

    /// Whether a device is reached through this one (a mouse through its dock or receiver)
    bool Relays() const
    {
        std::lock_guard lock(mutex);
        for (const auto& [id, d] : devices)
            if (d.relayed)
                return true;
        return false;
    }

    void SetColors(const std::string& id, const std::vector<uint32_t>& colors, int level)
    {
        {
            std::lock_guard lock(mutex);
            auto it = devices.find(id);
            if (it == devices.end())
                return;
            Dev& d = it->second;
            if (d.wanted == colors && d.wanted_level == level)
                return;
            if (d.wanted_level != level) {
                // A new level: sent with the next frame, its brightness set first (see Dev::reprepare)
                d.wanted_level = level;
                d.sent.clear();
                if (d.adopted < 0)
                    d.level_override = true;
                if (d.info.pid != mouse_dock_pro || d.relayed)
                    d.reprepare = true;
            }
            d.wanted = colors;
            dirty = poke = true;
        }
        cond.notify_all();
    }

    /// The levels turned on this unit's devices since the last call (see Dev::adopted)
    void TakeAdopted(std::vector<std::pair<std::string, int>>& out)
    {
        std::lock_guard lock(mutex);
        for (auto& [id, d] : devices)
            if (d.adopted >= 0)
                out.emplace_back(d.info.id, std::exchange(d.adopted, -1));
    }
};

} // namespace

/* The coordinator: looks at USB (at the start, on device change notices, every 10 s, and when a
 * unit's device stops answering), keeps one unit per Razer USB device, and holds Razer's device
 * lock where there is one. */
struct Devices::Impl
{
    mutable std::mutex mutex;
    std::condition_variable cond;
    std::map<std::string, std::unique_ptr<Unit>> units; // by USB device; guarded by mutex
    Shared shared;
    bool enabled = false, quit = false, rescan = true;
    std::set<std::string> allowed; // USB devices the user switched on; guarded by mutex
    std::set<std::string> switched_on; // the exact device ids (a paired one too); guarded by mutex
    bool logged_none = false;
    std::atomic<DWORD> watch_tid { 0 }; // (before the threads: they use it)
    std::atomic<bool> watch_wanted { false }; // a unit reaches a mouse through a dock or receiver (see Watch)
    std::thread thread;
    std::thread watch_thread;

    Impl() : thread([this] { Run(); }), watch_thread([this] { Watch(); }) { }
    ~Impl()
    {
        {
            std::lock_guard lock(mutex);
            quit = true;
        }
        cond.notify_all();
        for (int i = 0; i < 100 && !watch_tid; i++)
            Sleep(10);
        if (DWORD tid = watch_tid)
            PostThreadMessageW(tid, WM_QUIT, 0, 0);
        watch_thread.join();
        thread.join();
        // All of them told first, so their threads wind down side by side instead of one after another
        for (auto& [key, unit] : units)
            unit->Stop();
        units.clear(); // each hands its devices back to their own effects
        if (int n = Unit::cut_reads)
            hdrlog::Write("Razer direct: %d held read%s of the Mouse Dock Pro cancelled since the start", n, n == 1 ? "" : "s");
        if (HANDLE guard = shared.guard)
            CloseHandle(guard);
    }

    /* Razer's device lock (Global\RazerLinkReadWriteGuardMutex). Synapse 3 takes it around every
     * command it sends. While Lightswitch drives the devices it keeps the lock, so Synapse can't put
     * its own effect (eg spectrum cycling) back on top - the same thing that made Razer work
     * through OpenRGB. The Razer service only grants SYNCHRONIZE to normal programs. Taken and
     * released on the coordinator's thread (a mutex belongs to the thread that took it); the
     * units only look at whether it is held. */
    void OpenGuard()
    {
        if (shared.guard.load())
            return;
        HANDLE guard = OpenMutexW(SYNCHRONIZE, FALSE, L"Global\\RazerLinkReadWriteGuardMutex");
        static DWORD last_err = 0;
        DWORD err = guard ? 0 : GetLastError();
        if (err != last_err || guard) {
            if (guard)
                hdrlog::Write("Razer direct: opened Razer's device lock");
            else
                hdrlog::Write("Razer direct: can't open Razer's device lock (error %lu%s)", err,
                              err == ERROR_FILE_NOT_FOUND ? ": no Synapse, or one that doesn't create it; nothing to hold" : "");
        }
        last_err = err;
        shared.guard = guard;
    }

    /// True when the lock was just taken
    bool Hold()
    {
        if (shared.holding)
            return false;
        OpenGuard();
        HANDLE guard = shared.guard;
        if (!guard)
            return false;
        DWORD w = WaitForSingleObject(guard, 500);
        if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED)
            return false;
        shared.holding = true;
        hdrlog::Write("Razer direct: holding Razer's device lock (Synapse's lighting paused)");
        return true;
    }

    void LetGo()
    {
        if (!shared.holding)
            return;
        shared.holding = false;
        ReleaseMutex(shared.guard);
        hdrlog::Write("Razer direct: let go of Razer's device lock");
    }

    /* Movement of the mice behind docks and receivers (raw input, on a thread and hidden window
     * of its own). A wireless mouse that sleeps is dark anyway, and each command tried on it
     * held its dock for five seconds; when it wakes, Synapse paints it over. So Lightswitch waits
     * for it to move: movement after 20 s without any is a possible wake, and the unit sends the
     * mouse its frame then and a few times more (Unit::Woke). Movement without such a pause is
     * passed on too: a mouse that stopped answering while in use is tried again sooner.
     *
     * Raw input brings every report of every mouse (1000 or more a second), so it is only on
     * while needed: only while a unit reaches a mouse through a dock or receiver (watch_wanted;
     * the coordinator posts WM_APP to this thread when that changes), off for 10 s after each
     * movement seen (the user is clearly there), and off for 10 s when another mouse floods it. */
    struct WatchState
    {
        Impl* impl = nullptr;
        HWND hwnd = nullptr;
        bool registered = false;
        std::map<HANDLE, uint16_t> razer_pid;          // raw input device -> Razer product id (0: not Razer)
        std::map<uint16_t, uint64_t> last_seen;        // Razer product id -> tick of its last movement seen
        uint64_t window_start = 0;
        unsigned window_count = 0;
    };

    static void WatchRegister(WatchState& w, bool on)
    {
        RAWINPUTDEVICE rid = { 0x01, 0x02, on ? DWORD(RIDEV_INPUTSINK) : DWORD(RIDEV_REMOVE), on ? w.hwnd : nullptr };
        if (RegisterRawInputDevices(&rid, 1, sizeof(rid)))
            w.registered = on;
    }

    /// Off for a while; a timer turns it back on
    static void WatchPause(WatchState& w)
    {
        WatchRegister(w, false);
        SetTimer(w.hwnd, 1, 10000, nullptr);
    }

    static uint16_t RazerPid(HANDLE device)
    {
        wchar_t name[512] = {};
        UINT len = static_cast<UINT>(std::size(name));
        if (GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, name, &len) == UINT(-1))
            return 0;
        std::wstring n = Lower(name);
        size_t v = n.find(L"vid_1532&pid_");
        if (v == std::wstring::npos)
            return 0;
        return static_cast<uint16_t>(wcstoul(n.c_str() + v + 13, nullptr, 16));
    }

    static LRESULT CALLBACK WatchProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        auto* w = reinterpret_cast<WatchState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (w && msg == WM_INPUT) {
            RAWINPUTHEADER header {};
            UINT size = sizeof(header);
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_HEADER, &header, &size, sizeof(RAWINPUTHEADER)) != UINT(-1)
                && w->registered) {
                uint64_t now = GetTickCount64();
                auto it = w->razer_pid.find(header.hDevice);
                if (it == w->razer_pid.end())
                    it = w->razer_pid.emplace(header.hDevice, RazerPid(header.hDevice)).first;
                if (it->second) {
                    uint64_t& last = w->last_seen[it->second];
                    bool after_pause = !last || now - last >= 20000;
                    last = now;
                    w->impl->Moved(it->second, after_pause);
                    WatchPause(*w);
                } else {
                    if (now - w->window_start >= 1000) {
                        w->window_start = now;
                        w->window_count = 0;
                    }
                    if (++w->window_count > 300)
                        WatchPause(*w); // another mouse in use: look again in a while
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        if (w && msg == WM_TIMER && wp == 1) {
            KillTimer(hwnd, 1);
            WatchRegister(*w, true);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void Watch()
    {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch Razer wake watch");
        MSG msg;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE); // this thread's message queue, for WM_QUIT
        watch_tid = GetCurrentThreadId();
        WatchState w;
        w.impl = this;
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = WatchProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"LightswitchRazerWakeWatch";
        RegisterClassExW(&wc);
        w.hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
        if (!w.hwnd) {
            hdrlog::Write("Razer direct: can't watch for mouse movement (error %lu); sleeping wireless devices are tried every two minutes",
                          GetLastError());
            return;
        }
        SetWindowLongPtrW(w.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&w));
        shared.wake_watch = true;
        PostThreadMessageW(watch_tid, WM_APP, 0, 0); // (watch_wanted may have changed before this)
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (!msg.hwnd && msg.message == WM_APP) {
                // On or off as watch_wanted says (a pause running is over either way)
                KillTimer(w.hwnd, 1);
                bool on = watch_wanted;
                WatchRegister(w, on);
                if (on && !w.registered) {
                    hdrlog::Write("Razer direct: can't watch for mouse movement (raw input, error %lu); sleeping wireless devices "
                                  "are tried every two minutes", GetLastError());
                    break;
                }
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        shared.wake_watch = false;
        WatchRegister(w, false);
        KillTimer(w.hwnd, 1);
        SetWindowLongPtrW(w.hwnd, GWLP_USERDATA, 0);
        DestroyWindow(w.hwnd);
    }

    /// A Razer mouse moved, after a pause or not (watch thread)
    void Moved(uint16_t pid, bool after_pause)
    {
        std::lock_guard lock(mutex);
        for (auto& [key, unit] : units)
            unit->Woke(pid, after_pause);
    }

    void Run()
    {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch Razer direct");
        auto last_scan = clock::time_point();
        std::unique_lock lock(mutex);
        while (!quit) {
            bool on = enabled;
            // Razer's lock only while there is a device of the user's to drive
            bool any_allowed = !allowed.empty();
            auto now = clock::now();
            bool asked = std::exchange(rescan, false);
            bool scan = on && (asked || shared.enumerate_wanted.exchange(false) || now - last_scan > std::chrono::seconds(10));
            lock.unlock();
            // (Neither the lock nor the look at USB is done with the mutex held: the lighting
            // thread hands over colors under it and must never wait for either)
            bool newly_held = false;
            if (!on || !any_allowed)
                LetGo();
            else
                newly_held = Hold();
            std::vector<Found> found;
            if (scan) {
                last_scan = now;
                found = Unit::Enumerate();
            }
            std::vector<std::unique_ptr<Unit>> gone;
            lock.lock();
            if (scan && enabled) {
                // Every Razer device on USB directly, switched on or not: a mouse on its cable that
                // is also paired with a dock (see Unit::on_cable)
                std::map<std::wstring, std::wstring> on_cable;
                for (const Found& f : found) {
                    const Hint* hint = FindHint(f.pid);
                    // (not a mouse's dongle: plugged in, it says nothing of where the mouse is, and
                    // the mouse it serves is of the same model)
                    if (hint && hint->receiver)
                        continue;
                    wchar_t n[160];
                    swprintf(n, 160, L"%ls (%04X)", !f.product.empty() ? f.product.c_str() : hint ? hint->name : L"a Razer device",
                             f.pid);
                    on_cable.emplace(Model(f.pid), n);
                }
                std::set<std::string> present;
                for (Found& f : found) {
                    std::string key = f.key;
                    // Only what the user switched on is opened for commands at all; a device
                    // taken off the list goes below, with the ones that left USB
                    if (!allowed.count(key))
                        continue;
                    present.insert(key);
                    auto it = units.find(key);
                    if (it == units.end())
                        units.emplace(key, std::make_unique<Unit>(shared, std::move(f), true, switched_on, on_cable));
                    else
                        it->second->Update(std::move(f));
                }
                for (auto it = units.begin(); it != units.end();) {
                    if (present.count(it->first)) {
                        ++it;
                        continue;
                    }
                    gone.push_back(std::move(it->second));
                    it = units.erase(it);
                }
                for (auto& [key, unit] : units)
                    unit->SetOnCable(on_cable);
                if (units.empty() && !logged_none)
                    hdrlog::Write("Razer direct: no Razer device switched on (%zu on USB)", found.size());
                logged_none = units.empty();
            }
            // Synapse may have changed the devices before we got the lock: send everything again
            if (newly_held)
                for (auto& [key, unit] : units)
                    unit->Invalidate();
            lock.unlock();
            for (auto& unit : gone)
                for (const auto& info : unit->Infos())
                    hdrlog::Write("Razer direct: %ls gone", info.name.c_str());
            gone.clear(); // (waits for their threads, hence not under the mutex)
            lock.lock();
            // Mouse movement only while it is of use (see Watch); the watch thread is told of a change
            bool relays = false;
            if (enabled)
                for (auto& [key, unit] : units)
                    relays |= unit->Relays();
            if (!quit && watch_wanted.exchange(relays) != relays)
                if (DWORD tid = watch_tid)
                    PostThreadMessageW(tid, WM_APP, 0, 0);
            cond.wait_for(lock, std::chrono::milliseconds(on ? 1000 : idle_pace::kDriverIdleMs),
                          [&] { return quit || (enabled && rescan) || enabled != on; });
        }
        lock.unlock();
        LetGo();
    }
};

Devices::Devices() : impl(std::make_unique<Impl>()) { }
Devices::~Devices() = default;

std::vector<DeviceInfo> Devices::Get() const
{
    std::lock_guard lock(impl->mutex);
    std::vector<DeviceInfo> result;
    if (!impl->enabled)
        return result;
    for (const auto& [key, unit] : impl->units)
        for (auto& info : unit->Infos())
            result.push_back(std::move(info));
    return result;
}

void Devices::SetColors(const std::string& id, const std::vector<uint32_t>& colors, int level)
{
    // "<usb device>" or "<usb device>/<pid>" for what is reached through it
    std::lock_guard lock(impl->mutex);
    auto it = impl->units.find(id.substr(0, id.find('/')));
    if (it != impl->units.end())
        it->second->SetColors(id, colors, level);
}

void Devices::SetLevelNotify(std::function<void()> notify)
{
    std::lock_guard lock(impl->shared.notify_mutex);
    impl->shared.level_notify = std::move(notify);
}

std::vector<std::pair<std::string, int>> Devices::TakeLevelChanges()
{
    std::vector<std::pair<std::string, int>> out;
    std::lock_guard lock(impl->mutex);
    for (auto& [key, unit] : impl->units)
        unit->TakeAdopted(out);
    return out;
}

void Devices::SetEnabled(bool enabled)
{
    {
        std::lock_guard lock(impl->mutex);
        if (impl->enabled == enabled)
            return;
        impl->enabled = enabled;
        hdrlog::Write("Razer direct: %s", enabled ? "on (driving the devices over USB)" : "off (Synapse's SDK)");
        impl->rescan = enabled;
        for (auto& [key, unit] : impl->units)
            unit->SetEnabled(enabled);
    }
    impl->cond.notify_all();
}

void Devices::SetAllowed(const std::set<std::string>& usb_keys, const std::set<std::string>& device_ids)
{
    {
        std::lock_guard lock(impl->mutex);
        if (impl->switched_on != device_ids) {
            impl->switched_on = device_ids;
            for (auto& [key, unit] : impl->units)
                unit->SetSwitchedOn(device_ids);
        }
        if (impl->allowed == usb_keys)
            return;
        impl->allowed = usb_keys;
        impl->rescan = true; // opens the new ones, hands back the ones taken off
    }
    impl->cond.notify_all();
}

void Devices::Reassert(bool back)
{
    std::lock_guard lock(impl->mutex);
    if (!impl->enabled)
        return;
    auto until = clock::now() + reassert_window;
    bool any = false;
    for (auto& [key, unit] : impl->units)
        any |= unit->Reassert(until);
    if (any)
        hdrlog::Write("Razer direct: %s: the Razer devices get their frame again every second for three minutes, "
                      "every five seconds after a slow one (Synapse sets them up again %s)",
                      back ? "somebody is back" : "nobody is looking",
                      back ? "for up to about two minutes after an unlock, a wake or the displays coming on" : "when the PC is locked");
}

void Devices::Rescan()
{
    {
        std::lock_guard lock(impl->mutex);
        impl->rescan = true;
    }
    impl->cond.notify_all();
}

std::vector<UsbDevice> List()
{
    std::vector<UsbDevice> result;
    for (const Found& f : Unit::Enumerate()) {
        UsbDevice d;
        d.key = f.key;
        d.pid = f.pid;
        const Hint* hint = FindHint(f.pid);
        d.name = !f.product.empty() ? f.product : hint ? std::wstring(hint->name) : std::wstring();
        if (d.name.empty()) {
            wchar_t n[32];
            swprintf(n, 32, L"Razer device %04X", f.pid);
            d.name = n;
        }
        d.kind = hint ? hint->kind : KindFromName(d.name);
        // The layout: from the hint table, else from an earlier probe on this account (read only)
        Profile p;
        if (hint) {
            d.rows = OneColour(hint->mode) ? 1 : hint->rows;
            d.cols = OneColour(hint->mode) ? 1 : hint->cols;
        } else if (LoadProfile(f.pid, p) && p.mode != Mode::Unsupported) {
            d.rows = OneColour(p.mode) ? 1 : std::max(p.rows, 1u);
            d.cols = OneColour(p.mode) ? 1 : std::max(p.cols, 1u);
            d.silent = p.silent;
        } else {
            d.probe_needed = true;
        }
        if (hint && LoadProfile(f.pid, p))
            d.silent = p.silent;
        d.no_protocol_interface = std::none_of(f.interfaces.begin(), f.interfaces.end(), [](const Candidate& c) { return c.protocol; });
        result.push_back(std::move(d));
    }
    return result;
}

} // namespace razer_direct
