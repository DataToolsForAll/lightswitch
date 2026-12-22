// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace lighting {

/**
 * Whose turn it is on a slow bus: a controller OpenRGB reaches over SMBus takes at most four
 * updates a second, one zone each. With several zones changing all the time (an animated look)
 * the turns go round, to the zone that has waited longest, or the first zone would have them all.
 *
 * Pure: the clock comes in, for the unit tests.
 */
class SlowBus
{
public:
    static constexpr uint64_t gap_ms = 250;

    /// Whether this zone's colors may go out now; when not, it waits in line and asks again.
    /// `force`: out of turn (the periodic resend, Identify).
    bool Turn(uint32_t controller, const std::string& zone, uint64_t now, bool force)
    {
        auto& c = controllers[controller];
        if (!force) {
            auto me = c.waiting.try_emplace(zone, Waiting { ++order, now }).first;
            me->second.asked = now;
            if (c.any_sent && now - c.sent < gap_ms)
                return false;
            // (one that has stopped asking, its zone gone from the list, holds nobody up)
            for (const auto& [key, w] : c.waiting)
                if (w.place < me->second.place && now - w.asked < 1000)
                    return false;
        }
        c.waiting.erase(zone);
        c.sent = now;
        c.any_sent = true;
        return true;
    }

    /// The zone has nothing to send any more
    void Leave(uint32_t controller, const std::string& zone)
    {
        if (auto c = controllers.find(controller); c != controllers.end())
            c->second.waiting.erase(zone);
    }

private:
    struct Waiting
    {
        uint64_t place = 0, asked = 0;
    };
    struct Controller
    {
        uint64_t sent = 0;
        bool any_sent = false;
        std::map<std::string, Waiting> waiting;
    };
    std::map<uint32_t, Controller> controllers;
    uint64_t order = 0;
};

} // namespace lighting
