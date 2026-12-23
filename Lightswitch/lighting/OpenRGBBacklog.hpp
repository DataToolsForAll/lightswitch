// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_OPENRGBBACKLOG_HPP_
#define LIGHTING_OPENRGBBACKLOG_HPP_

#include <cstdint>
#include <map>

namespace orgb {

/**
 * How many color updates OpenRGB still has to carry out, by controller. It queues every one, without
 * a limit, and writes them one after the other: an effect sent faster than the hardware takes it
 * keeps running long after another look was chosen (seen: 15 seconds of Rainbow on a mainboard's
 * fans). So the next frame waits until the one before is nearly done; what it shows is newer then.
 *
 * Pure: the clock comes in, for the unit tests.
 */
class Backlog
{
public:
    /// Fewer than this many still to do: the next frame may go out, so the hardware has no pause
    static constexpr unsigned few = 3;
    /// Nothing carried out for this long: the server doesn't say, or lost one. Not waited for longer.
    static constexpr uint64_t lost_ms = 2000;

    void Sent(uint32_t controller, uint64_t now)
    {
        auto& c = controllers[controller];
        if (c.waiting++ == 0)
            c.since = now;
    }
    void Done(uint32_t controller, uint64_t now)
    {
        auto it = controllers.find(controller);
        if (it == controllers.end() || !it->second.waiting)
            return; // (one given up on)
        it->second.waiting--;
        it->second.since = now;
    }
    bool Ready(uint32_t controller, uint64_t now)
    {
        auto it = controllers.find(controller);
        if (it == controllers.end() || it->second.waiting < few)
            return true;
        if (now - it->second.since < lost_ms)
            return false;
        it->second.waiting = 0;
        return true;
    }
    void Clear() { controllers.clear(); }

private:
    struct Controller
    {
        unsigned waiting = 0;
        uint64_t since = 0; ///< the last one carried out, or the first sent after none was left
    };
    std::map<uint32_t, Controller> controllers;
};

} // namespace orgb

#endif // LIGHTING_OPENRGBBACKLOG_HPP_
