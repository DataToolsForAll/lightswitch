// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The sensor helper's output: lsw-sensors.exe (running as SYSTEM) writes it, the tray reads it.
 * That is the helper's whole interface; it takes no input from anyone.
 *
 * A named section of 192 bytes, little-endian, no padding. The first 64 bytes are the memory
 * block, laid out exactly as the first helper wrote it (version 1), so a tray from before the fan
 * reading maps those 64 bytes, finds what it always found and never sees the rest:
 *
 *   offset size  field
 *    0     4    magic     'L','S','M','T' (0x544D534C)
 *    4     2    version   1
 *    6     2    size      64 (the size of this memory block, not of the section)
 *    8     4    sequence  even when the whole section is complete; odd while the helper writes it
 *   12     4    count     modules with a sensor, 0..8
 *   16     8    tick      GetTickCount64() of the last reading (milliseconds since start-up;
 *                         the same clock in every session)
 *   24    16    tenths    8 x int16: each module's temperature in tenths of a degree Celsius,
 *                         -32768 for "no reading"; entries from `count` on are -32768
 *   40     8    address   8 x uint8: each module's SMBus address (0x50..0x57; for a DDR4
 *                         module too, whose sensor is at 0x18 plus its place), 0 beyond `count`
 *   48     4    status    a Status value
 *   52     2    fan_layout  1 when the fan block below follows; 0 from a helper without one
 *   54     2    fan_size    64 when it does, else 0
 *   56     2    screen_layout  1 when the screen port block below follows; 0 from a helper without one
 *   58     2    screen_size    64 when it does, else 0
 *   60     4    reserved  zero
 *
 * The fan block, at offset 64 (read only when fan_layout is 1 and fan_size 64; the first helper
 * left those bytes zero, so a new tray reads nothing from an old helper):
 *
 *   64     4    magic     'L','S','F','N' (0x4E46534C)
 *   68     2    chip      the Super I/O chip's id (0x8696 for an ITE IT8696E, 0xD42B for a Nuvoton
 *                         NCT6798D), 0 when none answered
 *   70     2    port      the base port of its monitoring part, 0 when not found
 *   72     8    tick      GetTickCount64() of the last tachometer reading or state
 *   80     4    status    a FanStatus value
 *   84     1    count     tachometers read, 0..8
 *   85     1    cpu       which of them is the CPU fan header, 0xFF for none
 *   86     1    extras    1 when the fields marked * below are filled; 0 from a helper that wrote
 *                         only the speeds (it left them zero)
 *   87     1    pump*     which tachometer is the CPU's second header (CPU_OPT, where an AIO pump
 *                         usually sits), 0xFF for none or not known
 *   88    16    rpm       8 x uint16: revolutions per minute, 0 for a stopped fan, 0xFFFF for "no
 *                         reading" (nothing connected, or switched off); 0xFFFF from `count` on
 *  104     8    percent*  8 x uint8: each tachometer's fan control value (PWM duty) in percent,
 *                         0..100; 0xFF when not known (the board's own automatic control runs it,
 *                         or the chip has no control for it); 0xFF from `count` on
 *  112     8    temp*     8 x int8: the chip's temperature inputs in whole degrees Celsius, 1..126;
 *                         -128 for "no reading"; -128 from `temps` on
 *  120     1    temps*    temperature inputs read, 0..8
 *  121     1    cpu_temp* which input is the CPU's, 0xFF for none or not known. (Where the mainboard's chip
 *                         has no input for it, the helper may add the CPU's own sensor as one, even
 *                         without any chip: then `count` is 0 and `temps` 1)
 *  122     1    temp_enable*  an ITE chip's register 0x51 as read (which input has which sensor type),
 *                         0 for another chip
 *  123     1    temp_ifsel*   an ITE chip's register 0x0A as read (PECI or AMD SB-TSI), 0 for another
 *  124     4    reserved  zero
 *
 * Old and new side by side: a tray that knows only the speeds checks none of the bytes from 86
 * on apart from the speeds, so it reads its speeds as before; a tray that knows the fields marked
 * * reads them only when `extras` is 1, so beside a helper that left them zero it has none.
 *
 * The screen port block, at offset 128: what the helper's reset of the Universal Screen's USB
 * port (lsw-sensors/screen-port.cpp) is doing. Read only when screen_layout is 1 and screen_size
 * 64. A tray from before it maps 128 bytes (or 64) of the section and never sees it; a new tray
 * beside an older helper finds the section too small to map 192 bytes, or screen_layout 0.
 *
 *  128     4    magic     'L','S','U','P' (0x5055534C)
 *  132     1    state     a PortState value
 *  133     1    kind      a PortCase value: what the outage is
 *  134     1    hub       a PortHub value: what the port that is (or was last) reset belongs to
 *  135     1    port      that port's number on it, 0 for none
 *  136     2    cycles    port resets in this outage (or, with state None, in the outage that ended)
 *  138     1    last      the last reset's result: 0 none yet, 1 ok, 2 refused
 *  139     1    reserved  zero
 *  140     4    error     the Win32 error of a refused reset, else 0
 *  144     8    tick      GetTickCount64() of the block's last update (every 5 s while the helper runs)
 *  152     8    since     when this outage was first seen, 0 for none
 *  160     8    last_at   when the last reset was made, 0 for none
 *  168     8    back_at   when the screen was last seen back after an outage, 0 for never
 *  176     4    status    the USB status the hub returned for the last reset
 *  180     2    max       the most resets one outage gets
 *  182     2    reserved  zero
 *  184     8    next_at   when the next reset is due, 0 for none
 *
 * The section lives in a private namespace whose boundary holds the SYSTEM SID. Windows creates
 * a namespace only for a caller whose token holds every SID of its boundary, so no one but SYSTEM
 * can make this one, and no user can plant an object under the section's name or the namespace
 * (a plain Global\ name could be squatted by any user with a mutex or an event, which would keep
 * the helper from starting). The namespace's access list lets interactive users look names up in
 * it and nothing more; the section's lets SYSTEM and Administrators write and interactive users
 * read (and read its owner). The reader treats every field as untrusted: see Validate. */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace memsensors {

/// The private namespace: its boundary is this name plus the SYSTEM SID (both sides build the
/// same descriptor); the helper creates it and holds it while it runs, so only one copy can
inline constexpr wchar_t boundary_name[] = L"Lightswitch.MemorySensors.{9B1E2C57-0E6A-4D5C-8F3B-7A4C1D2E5F60}";
inline constexpr wchar_t namespace_prefix[] = L"Lightswitch.MemorySensors";
/// The section, inside that namespace ("prefix\name" once the namespace is open in this process)
inline constexpr wchar_t section_name[] = L"Lightswitch.MemorySensors\\Block";
/// The scheduled task that starts the helper at sign-in (root folder)
inline constexpr wchar_t task_name[] = L"Lightswitch memory sensors";
/// HKLM\SOFTWARE\Lightswitch, DWORD: 1 while the task is installed (written by the helper only)
inline constexpr wchar_t machine_value[] = L"MemorySensors";
inline constexpr wchar_t helper_exe[] = L"lsw-sensors.exe";

// (The names above still say "memory": the task, the registry value and the section keep the
// names the first helper gave them, so an upgrade finds and replaces what is already there.)

inline constexpr uint32_t magic = 0x544D534C;
inline constexpr uint16_t version = 1;
inline constexpr uint32_t max_modules = 8;
inline constexpr int16_t no_reading = -32768;
/// What a module's sensor can report and still be believed: -40 to 150 degrees
inline constexpr int16_t min_tenths = -400, max_tenths = 1500;
/// A reading older than this is stale (the helper reads every 5 s)
inline constexpr uint64_t stale_ms = 20000;

enum class Status : uint32_t
{
    Ok = 0,
    Starting = 1,
    NoPawnIO = 2,       ///< PawnIO isn't installed, or its folder isn't administrators-only
    PawnIORefused = 3,  ///< PawnIO wouldn't open
    NoModule = 4,       ///< no SMBus module for this chipset (SmbusPIIX4.bin, SmbusI801.bin) in an administrators-only place
    NoMutex = 5,        ///< the shared SMBus mutex couldn't be had: the bus is left alone
    BusBusy = 6,        ///< another program held the bus for the last reading
    NoSensors = 7,      ///< no module with a temperature sensor answered
};

inline constexpr uint32_t fan_magic = 0x4E46534C;
inline constexpr uint16_t fan_layout = 1;
inline constexpr uint32_t max_fans = 8;
inline constexpr uint16_t no_rpm = 0xFFFF;
inline constexpr uint8_t no_cpu_fan = 0xFF;
/// The fastest a tachometer can count on these chips is 1.35e6 / (2 * 64) = 10546 RPM; anything
/// above this is not a reading
inline constexpr uint16_t max_rpm = 20000;
/// The fan block's fields marked * in the layout are filled (see `extras`)
inline constexpr uint8_t fan_extras = 1;
inline constexpr uint8_t no_percent = 0xFF;
inline constexpr uint8_t no_index = 0xFF;
inline constexpr uint32_t max_temps = 8;
inline constexpr int8_t no_temp = -128;
/// What a temperature input can report and be believed (LibreHardwareMonitor's IT87XX.cs:
/// a reading counts when it is above 0 and below 127)
inline constexpr int8_t min_temp = 1, max_temp = 126;

/// Why there is, or isn't, a fan reading (the fan block's status)
enum class FanStatus : uint32_t
{
    Ok = 0,
    Starting = 1,
    NoPawnIO = 2,       ///< PawnIO isn't installed, or its folder isn't administrators-only
    PawnIORefused = 3,  ///< PawnIO wouldn't open
    NoModule = 4,       ///< no LpcIO.bin in an administrators-only place
    ModuleRefused = 5,  ///< PawnIO refused to load LpcIO.bin
    NoMutex = 6,        ///< the shared ISA bus mutex couldn't be had: the chip is left alone
    BusBusy = 7,        ///< another program held the bus for the last reading
    NoChip = 8,         ///< nothing answered as an ITE or a Nuvoton chip
    UnknownChip = 9,    ///< a chip answered (its id in `chip`) that this helper doesn't read
    NoController = 10,  ///< a known chip, but its monitoring part didn't check out or is off
};

#pragma pack(push, 1)
struct Block
{
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint32_t sequence;
    uint32_t count;
    uint64_t tick;
    int16_t tenths[max_modules];
    uint8_t address[max_modules];
    uint32_t status;
    uint16_t fan_layout;
    uint16_t fan_size;
    uint16_t screen_layout;
    uint16_t screen_size;
    uint8_t reserved[4];
};
struct FanBlock
{
    uint32_t magic;
    uint16_t chip;
    uint16_t port;
    uint64_t tick;
    uint32_t status;
    uint8_t count;
    uint8_t cpu;
    uint8_t extras;
    uint8_t pump;
    uint16_t rpm[max_fans];
    uint8_t percent[max_fans];
    int8_t temp[max_temps];
    uint8_t temps;
    uint8_t cpu_temp;
    uint8_t temp_enable;
    uint8_t temp_ifsel;
    uint8_t reserved[4];
};
/// The memory block and the fan block: what a tray from before the screen port block maps
struct Section
{
    Block memory;
    FanBlock fans;
};
struct PortBlock
{
    uint32_t magic;
    uint8_t state;
    uint8_t kind;
    uint8_t hub;
    uint8_t port;
    uint16_t cycles;
    uint8_t last;
    uint8_t reserved0;
    uint32_t error;
    uint64_t tick;
    uint64_t since;
    uint64_t last_at;
    uint64_t back_at;
    uint32_t status;
    uint16_t max;
    uint16_t reserved1;
    uint64_t next_at;
};
/// The whole section: what the helper creates and what a new tray maps
struct FullSection
{
    Section sensors;
    PortBlock port;
};
#pragma pack(pop)
static_assert(sizeof(Block) == 64, "the block is 64 bytes");
static_assert(offsetof(Block, tick) == 16 && offsetof(Block, tenths) == 24 && offsetof(Block, address) == 40
                  && offsetof(Block, status) == 48 && offsetof(Block, fan_layout) == 52,
              "layout as documented");
static_assert(sizeof(FanBlock) == 64 && offsetof(FanBlock, tick) == 8 && offsetof(FanBlock, status) == 16
                  && offsetof(FanBlock, count) == 20 && offsetof(FanBlock, extras) == 22 && offsetof(FanBlock, rpm) == 24
                  && offsetof(FanBlock, percent) == 40 && offsetof(FanBlock, temp) == 48 && offsetof(FanBlock, temps) == 56
                  && offsetof(FanBlock, temp_ifsel) == 59 && offsetof(FanBlock, reserved) == 60,
              "fan layout as documented");
static_assert(sizeof(Section) == 128 && offsetof(Section, fans) == 64, "the two sensor blocks are 128 bytes");
static_assert(offsetof(Block, screen_layout) == 56 && offsetof(Block, reserved) == 60, "screen fields as documented");
static_assert(sizeof(PortBlock) == 64 && offsetof(PortBlock, cycles) == 8 && offsetof(PortBlock, error) == 12
                  && offsetof(PortBlock, tick) == 16 && offsetof(PortBlock, back_at) == 40 && offsetof(PortBlock, status) == 48
                  && offsetof(PortBlock, max) == 52 && offsetof(PortBlock, next_at) == 56,
              "port layout as documented");
static_assert(sizeof(FullSection) == 192 && offsetof(FullSection, port) == 128, "the section is 192 bytes");

inline constexpr uint32_t port_magic = 0x5055534C;
inline constexpr uint16_t screen_layout = 1;

/// What the helper's reset of the Universal Screen's USB port is doing
enum class PortState : uint8_t
{
    None = 0,     ///< the screen is on USB, or no screen was ever seen on this PC
    Waiting = 1,  ///< an outage, not reset yet (Windows' own retries come first) or nothing to reset now
    Cycling = 2,  ///< an outage, reset at least once; more resets are to come
    GaveUp = 3,   ///< every reset of this outage was made; none until the screen's hub runs again or Windows restarts
};
/// What kind of outage it is
enum class PortCase : uint8_t
{
    None = 0,
    FailedOnPort = 1, ///< a device Windows could not set up sits on the port where the screen's hub was
    FailedHub = 2,    ///< the screen's hub itself is listed with a problem
    LcdGone = 3,      ///< the screen's hub runs, its LCD is gone from it (or listed with a problem)
};
/// What the port that is reset belongs to
enum class PortHub : uint8_t
{
    None = 0,
    RootHub = 1,     ///< a USB controller's root hub
    ScreenHub = 2,   ///< the screen's own hub (its LCD's port)
    OtherHub = 3,    ///< another hub the screen's hub sits behind
};

/// What the reader makes of the port block
struct PortReading
{
    bool present = false;  ///< the helper publishes it (one from before it does not)
    bool valid = false;    ///< ...and it is well-formed and fresh
    PortState state = PortState::None;
    PortCase kind = PortCase::None;
    PortHub hub = PortHub::None;
    uint8_t port = 0;
    uint16_t cycles = 0, max = 0;
    uint8_t last = 0;
    uint32_t error = 0, status = 0;
    uint64_t since = 0, last_at = 0, back_at = 0, next_at = 0;
    /// Resets are still to come in this outage
    bool Resetting() const { return valid && (state == PortState::Waiting || state == PortState::Cycling); }
};

/**
 * Judges a copy of the whole section's port block: present only when the memory block's frame is
 * whole and says it follows; its magic; each enumeration a known value; the port number 0 only
 * without a port; the cycles at most `max`; the look's tick not in the future and not older than
 * stale_ms; every other time not in the future.
 */
inline PortReading ValidatePort(const FullSection& s, uint64_t now_tick)
{
    PortReading r;
    const Block& b = s.sensors.memory;
    if (b.magic != magic || b.version != version || b.size != sizeof(Block) || (b.sequence & 1) != 0)
        return r;
    if (b.screen_layout != screen_layout || b.screen_size != sizeof(PortBlock))
        return r;
    const PortBlock& p = s.port;
    if (p.magic != port_magic)
        return r;
    r.present = true;
    if (p.state > uint8_t(PortState::GaveUp) || p.kind > uint8_t(PortCase::LcdGone) || p.hub > uint8_t(PortHub::OtherHub) || p.last > 2)
        return r;
    if ((p.hub == uint8_t(PortHub::None)) != (p.port == 0) || p.cycles > p.max || p.max > 64)
        return r;
    if (p.tick > now_tick || now_tick - p.tick > stale_ms)
        return r;
    for (uint64_t t : { p.since, p.last_at, p.back_at })
        if (t > now_tick)
            return r;
    r.valid = true;
    r.state = PortState(p.state);
    r.kind = PortCase(p.kind);
    r.hub = PortHub(p.hub);
    r.port = p.port;
    r.cycles = p.cycles;
    r.max = p.max;
    r.last = p.last;
    r.error = p.error;
    r.status = p.status;
    r.since = p.since;
    r.last_at = p.last_at;
    r.back_at = p.back_at;
    r.next_at = p.next_at;
    return r;
}

/// What the reader makes of a block
struct Reading
{
    bool valid = false;          ///< the block is well-formed and fresh
    Status status = Status::Starting;
    uint32_t count = 0;
    int16_t tenths[max_modules] = {};
    /// The hottest module in whole degrees, or -1 when there is none
    int HottestDegrees() const
    {
        int best = -1000;
        for (uint32_t i = 0; i < count; i++)
            if (tenths[i] != no_reading && tenths[i] > best)
                best = tenths[i];
        if (best == -1000)
            return -1;
        return best >= 0 ? (best + 5) / 10 : -((-best + 5) / 10);
    }
};

/**
 * Judges a copy of the block (already copied out of the section) against the clock `now_tick`.
 * Every field is checked: magic, version and size exactly; the sequence even; the count at most
 * 8; the tick not in the future and not older than stale_ms; each reading either "no reading"
 * or -40..150 degrees; the entries past the count empty; the status a known value.
 */
inline Reading Validate(const Block& b, uint64_t now_tick)
{
    Reading r;
    if (b.magic != magic || b.version != version || b.size != sizeof(Block) || (b.sequence & 1) != 0)
        return r;
    if (b.status > uint32_t(Status::NoSensors) || b.count > max_modules)
        return r;
    if (b.tick > now_tick || now_tick - b.tick > stale_ms)
        return r;
    for (uint32_t i = 0; i < max_modules; i++) {
        int16_t t = b.tenths[i];
        if (i >= b.count) {
            if (t != no_reading)
                return r;
            continue;
        }
        if (t != no_reading && (t < min_tenths || t > max_tenths))
            return r;
    }
    r.valid = true;
    r.status = Status(b.status);
    r.count = b.count;
    memcpy(r.tenths, b.tenths, sizeof(r.tenths));
    return r;
}

/// What the reader makes of the fan block
struct FanReading
{
    bool present = false;        ///< the helper has a fan block at all (an old helper has none)
    bool valid = false;          ///< ...and it is well-formed and fresh
    FanStatus status = FanStatus::Starting;
    uint16_t chip = 0, port = 0;
    uint32_t count = 0;
    uint8_t cpu = no_cpu_fan;
    uint16_t rpm[max_fans] = {};
    bool extras = false;         ///< the helper filled the fields below (percentages, temperatures)
    uint8_t pump = no_index;
    uint8_t percent[max_fans] = {};
    uint32_t temps = 0;
    uint8_t cpu_temp = no_index;
    int8_t temp[max_temps] = {};
    uint8_t temp_enable = 0, temp_ifsel = 0;
    /// The CPU fan's speed in RPM (0 when it stands still), or -1 when there is no reading
    int CpuRpm() const
    {
        if (!valid || cpu >= count || rpm[cpu] == no_rpm)
            return -1;
        return rpm[cpu];
    }
    /// A tachometer's fan control value in percent, or -1 when it is not known
    int Percent(uint8_t index) const
    {
        if (!valid || !extras || index >= count || percent[index] == no_percent)
            return -1;
        return percent[index];
    }
    int CpuPercent() const { return Percent(cpu); }
    int PumpPercent() const { return Percent(pump); }
    /// The CPU's temperature input in whole degrees, or -1 when there is none (or the board is
    /// not one whose CPU input is known)
    int CpuTemperature() const
    {
        if (!valid || !extras || cpu_temp >= temps || temp[cpu_temp] == no_temp)
            return -1;
        return temp[cpu_temp];
    }
};

/**
 * Judges a copy of the whole section. The memory block's own frame first (magic, version, size,
 * an even sequence: the one sequence covers both blocks), then the fan block: present only when
 * the memory block says it follows; its magic; its status a known value; the count at most 8; the
 * CPU index inside the count or "none"; its own tick not in the future and not older than
 * stale_ms; each speed either "no reading" or at most max_rpm; the entries past the count empty.
 * Then the fields marked * in the layout, only when `extras` says they are filled (0 or 1, nothing
 * else): the pump index inside the count or "none"; each percentage 0..100 or "not known"; the
 * number of temperature inputs at most 8; the CPU input inside it or "none"; each temperature
 * min_temp..max_temp or "no reading"; the entries past either count empty. Anything amiss in them
 * makes the whole fan block invalid, as a bad speed does.
 * The memory block's tick and readings play no part: either reading works without the other.
 */
inline FanReading ValidateFans(const Section& s, uint64_t now_tick)
{
    FanReading r;
    const Block& b = s.memory;
    if (b.magic != magic || b.version != version || b.size != sizeof(Block) || (b.sequence & 1) != 0)
        return r;
    if (b.fan_layout != fan_layout || b.fan_size != sizeof(FanBlock))
        return r;
    const FanBlock& f = s.fans;
    if (f.magic != fan_magic)
        return r;
    r.present = true;
    if (f.status > uint32_t(FanStatus::NoController) || f.count > max_fans || (f.cpu != no_cpu_fan && f.cpu >= f.count))
        return r;
    if (f.tick > now_tick || now_tick - f.tick > stale_ms)
        return r;
    for (uint32_t i = 0; i < max_fans; i++) {
        uint16_t v = f.rpm[i];
        if (i >= f.count ? v != no_rpm : v != no_rpm && v > max_rpm)
            return r;
    }
    if (f.extras > fan_extras)
        return r;
    if (f.extras == fan_extras) {
        if ((f.pump != no_index && f.pump >= f.count) || f.temps > max_temps || (f.cpu_temp != no_index && f.cpu_temp >= f.temps))
            return r;
        for (uint32_t i = 0; i < max_fans; i++) {
            uint8_t p = f.percent[i];
            if (i >= f.count ? p != no_percent : p != no_percent && p > 100)
                return r;
        }
        for (uint32_t i = 0; i < max_temps; i++) {
            int8_t t = f.temp[i];
            if (i >= f.temps ? t != no_temp : t != no_temp && (t < min_temp || t > max_temp))
                return r;
        }
        r.extras = true;
        r.pump = f.pump;
        memcpy(r.percent, f.percent, sizeof(r.percent));
        r.temps = f.temps;
        r.cpu_temp = f.cpu_temp;
        memcpy(r.temp, f.temp, sizeof(r.temp));
        r.temp_enable = f.temp_enable;
        r.temp_ifsel = f.temp_ifsel;
    }
    r.valid = true;
    r.status = FanStatus(f.status);
    r.chip = f.chip;
    r.port = f.port;
    r.count = f.count;
    r.cpu = f.cpu;
    memcpy(r.rpm, f.rpm, sizeof(r.rpm));
    return r;
}

} // namespace memsensors
