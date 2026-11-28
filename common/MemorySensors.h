// SPDX-License-Identifier: GPL-3.0-or-later
/* The sensor helper's output: lsw-sensors.exe (running as SYSTEM) writes it, the tray reads it.
 * That is the helper's whole interface; it takes no input from anyone.
 *
 * A named section of 128 bytes, little-endian, no padding. The first 64 bytes are the memory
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
 *   40     8    address   8 x uint8: each module's SMBus address (0x50..0x57), 0 beyond `count`
 *   48     4    status    a Status value
 *   52     2    fan_layout  1 when the fan block below follows; 0 from a helper without one
 *   54     2    fan_size    64 when it does, else 0
 *   56     8    reserved  zero
 *
 * The fan block, at offset 64 (read only when fan_layout is 1 and fan_size 64; the first helper
 * left those bytes zero, so a new tray reads nothing from an old helper):
 *
 *   64     4    magic     'L','S','F','N' (0x4E46534C)
 *   68     2    chip      the Super I/O chip id at 0x2E (0x8696 for an ITE IT8696E), 0 when none
 *                         answered
 *   70     2    port      its environment controller's base port, 0 when not found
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
 *  121     1    cpu_temp* which input is the CPU's, 0xFF for none or not known (an unknown board)
 *  122     1    temp_enable*  the chip's register 0x51 as read (which input has which sensor type)
 *  123     1    temp_ifsel*   the chip's register 0x0A as read (PECI or AMD SB-TSI)
 *  124     4    reserved  zero
 *
 * Old and new side by side: a tray that knows only the speeds checks none of the bytes from 86
 * on apart from the speeds, so it reads its speeds as before; a tray that knows the fields marked
 * * reads them only when `extras` is 1, so beside a helper that left them zero it has none.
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
/// What a DDR5 module's sensor can report and still be believed: -40 to 150 degrees
inline constexpr int16_t min_tenths = -400, max_tenths = 1500;
/// A reading older than this is stale (the helper reads every 5 s)
inline constexpr uint64_t stale_ms = 20000;

enum class Status : uint32_t
{
    Ok = 0,
    Starting = 1,
    NoPawnIO = 2,       ///< PawnIO isn't installed, or its folder isn't administrators-only
    PawnIORefused = 3,  ///< PawnIO wouldn't open
    NoModule = 4,       ///< no SMBus module (SmbusPIIX4.bin) in an administrators-only place
    NoMutex = 5,        ///< the shared SMBus mutex couldn't be had: the bus is left alone
    BusBusy = 6,        ///< another program held the bus for the last reading
    NoSensors = 7,      ///< no DDR5 module with a temperature sensor answered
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
/// What an ITE temperature input can report and be believed (LibreHardwareMonitor's IT87XX.cs:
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
    NoChip = 8,         ///< nothing answered at 0x2E as an ITE chip
    UnknownChip = 9,    ///< a chip answered (its id in `chip`) that this helper doesn't read
    NoController = 10,  ///< an ITE chip, but its environment controller's port didn't check out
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
    uint8_t reserved[8];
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
/// The whole section: what the helper creates and what a new tray maps
struct Section
{
    Block memory;
    FanBlock fans;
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
static_assert(sizeof(Section) == 128 && offsetof(Section, fans) == 64, "the section is 128 bytes");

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
