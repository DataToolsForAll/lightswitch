// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The sensor helper's one write that is not a sensor reading: resetting the USB port of this PC's
 * Lian Li Universal Screen when the screen drops off USB. See screen-port.cpp. */
#pragma once

#include "MemorySensors.h"

#include <cstdint>
#include <string>
#include <vector>

namespace screenport {

/// The one port the helper may reset right now; kind None when there is none
struct Target
{
    memsensors::PortCase kind = memsensors::PortCase::None;
    memsensors::PortHub hub_kind = memsensors::PortHub::None;
    uint8_t port = 0;         ///< the port's number on `hub`
    std::wstring hub;         ///< the hub whose port it is (instance id, as the device tree lists it)
    std::wstring device;      ///< what is on that port, or was: the failed device, the screen's hub, or its LCD
    std::wstring screen_hub;  ///< the screen's hub it is tied to
    explicit operator bool() const { return kind != memsensors::PortCase::None; }
};

/// What a look at the device tree found
struct Look
{
    bool screen_seen = false;  ///< a hub that has (or had) the screen's LCD or ring on it is in the tree
    bool hub_running = false;  ///< ...and one of them runs
    bool back = false;         ///< ...with its LCD running on it: the screen is on USB
    Target target;
    /// Where Windows' own entries place the screen's hub (its parent hub and its port there, and
    /// its own id), for the helper's memory of it; empty when they identify none
    std::wstring seen_parent, seen_hub;
    uint8_t seen_port = 0;
    bool from_memory = false;  ///< Windows identifies no hub of the screen: what is said comes from the helper's memory
    bool forget = false;       ///< ...and something else works on the remembered port now: the screen was moved or removed
    /// Every hub that is a Universal Screen's (running or not), and those whose screen is on USB now
    std::vector<std::wstring> hubs, on_usb;
    std::vector<std::wstring> notes; ///< why, line by line (only when asked for)
};

/// Looks at Windows' device tree and, only when that identifies no hub of the screen, at the
/// helper's memory of where it was (ScreenPortMemory.h); changes nothing. `own`: only the screen
/// with this hub is looked after (one of two, see Screens); empty: any, and none while one is on USB
Look Find(bool explain, const std::wstring& own = {});

/// The hubs of two Universal Screens of this PC, once seen on USB at the same time; empty when there never were two
std::vector<std::wstring> ReadPair();
/// Whether both of `pair` can be looked after by what `look` found: Windows still lists both as a
/// screen's, and no screen is on USB in a third place (one was moved: which one, nobody can tell)
bool BothKnown(const std::vector<std::wstring>& pair, const Look& look);

/// Windows re-enumerated the target's hub or its controller less than `window_ms` ago
bool RecentlyReset(const Target& target, uint64_t window_ms);

struct CycleResult
{
    bool ok = false;
    uint32_t error = 0;   ///< Win32 error when refused
    uint32_t status = 0;  ///< the USB status the hub returned
};

/// The one write: IOCTL_USB_HUB_CYCLE_PORT for target.port on target.hub
CycleResult Cycle(const Target& target);

/// The schedule: looks every 30 s (every 5 s for two minutes after a reset), resets on the
/// schedule in screen-port.cpp, keeps the block the tray reads and keeps the memory of the port
class Watch
{
public:
    /// The most resets in one outage, and in any 24 hours
    static constexpr uint16_t max_resets = 27;
    /// `remembers`: keeps the memory of the port (one place, so one of two screens does)
    explicit Watch(bool remembers = true) : remembers(remembers) { }
    /// Called every few seconds from the helper's loop. True when it has looked (then see Last).
    bool Tick(uint64_t now);
    const memsensors::PortBlock& Block() const { return block; }
    const Look& Last() const { return last; }
    /// The hub of the screen it looks after; empty: whichever there is
    std::wstring own;

private:
    bool remembers;
    Look last;
    memsensors::PortBlock block = {};
    uint64_t next_look = 0;        ///< (always 0 before the first)
    uint64_t last_tick = 0;        ///< the previous call: a long gap is the PC asleep
    memsensors::PortCase seen_kind = memsensors::PortCase::None;
    uint64_t seen_since = 0;       ///< when the present kind of outage was first seen
    uint64_t first_cycle_at = 0;
    uint64_t nothing_since = 0;    ///< an outage with resets made, but nothing to reset since then
    /// When the last 27 resets were made, whatever outage they were in (0: none): with the oldest
    /// of them less than 24 hours ago, no reset is made. Only a new start of the helper clears it.
    uint64_t made[max_resets] = {};
    unsigned made_next = 0;        ///< the oldest of `made`, written over by the next reset
    bool gave_up = false;
    bool hub_was_running = false;
    /// The memory of the screen's port (ScreenPortMemory.h) as last read or written
    std::wstring memory_hub, memory_screen_hub;
    uint8_t memory_port = 0;
    uint64_t memory_seen = 0;
    bool memory_read = false;

    void Follow(uint64_t now, bool looked);
    void EndOutage();
    /// Writes where Windows' entries place the screen's hub when that differs from the memory (or
    /// only its Seen, once a day), and deletes the memory when the look says to forget it
    void Remember(const Look& look);
};

/**
 * This PC's one or two Universal Screens, each with a Watch and so with the schedule and the limits
 * of its own. A second screen is one that was on USB at the same time as another: Windows goes on
 * listing the place a single screen was moved away from, and that is not a second one. The two are
 * remembered beside the port (as "Screens"), since the usual drop is one that doesn't come up when
 * the PC starts.
 */
class Screens
{
public:
    void Tick(uint64_t now);
    /// What the tray reads: the screen that has an outage; with none, the one that had the last
    const memsensors::PortBlock& Block() const { return (shows_second ? second : first).Block(); }

private:
    Watch first, second { false };
    std::vector<std::wstring> pair;
    bool pair_read = false, both = false, shows_second = false;
};

} // namespace screenport
