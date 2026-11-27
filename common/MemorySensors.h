// SPDX-License-Identifier: GPL-3.0-or-later
/* The memory sensor helper's output: lsw-sensors.exe (running as SYSTEM) writes it, the tray
 * reads it. That is the helper's whole interface; it takes no input from anyone.
 *
 * A named section of exactly 64 bytes, little-endian, no padding:
 *
 *   offset size  field
 *    0     4    magic     'L','S','M','T' (0x544D534C)
 *    4     2    version   1
 *    6     2    size      64 (the size of this block)
 *    8     4    sequence  even when the block is complete; odd while the helper writes it
 *   12     4    count     modules with a sensor, 0..8
 *   16     8    tick      GetTickCount64() of the last reading (milliseconds since start-up;
 *                         the same clock in every session)
 *   24    16    tenths    8 x int16: each module's temperature in tenths of a degree Celsius,
 *                         -32768 for "no reading"; entries from `count` on are -32768
 *   40     8    address   8 x uint8: each module's SMBus address (0x50..0x57), 0 beyond `count`
 *   48     4    status    a Status value
 *   52    12    reserved  zero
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
    uint8_t reserved[12];
};
#pragma pack(pop)
static_assert(sizeof(Block) == 64, "the block is 64 bytes");
static_assert(offsetof(Block, tick) == 16 && offsetof(Block, tenths) == 24 && offsetof(Block, address) == 40
                  && offsetof(Block, status) == 48,
              "layout as documented");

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

} // namespace memsensors
