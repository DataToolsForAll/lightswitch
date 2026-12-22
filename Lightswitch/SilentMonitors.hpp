// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>

namespace brightness {

/**
 * A monitor that answered DDC/CI and is silent now is either switched off, or on and no longer
 * reachable (DDC/CI switched off in its menu, a KVM switch or dock in between). What tells the
 * two apart is somebody using the PC: nobody types and points for long without a picture.
 *
 * Fed at each look that finds no display on, every silent one counted as off; Start at the first
 * of them. Pure, for the unit tests. Times in milliseconds of a clock that doesn't wrap.
 */
class SilentMonitors
{
public:
    enum class Says
    {
        Off,   ///< nobody uses the PC: they are switched off
        Wait,  ///< somebody has just used it: too early to say (keep what was judged before)
        InUse, ///< it is being used: they are on, and their silence means nothing
    };

    void Start(uint64_t now)
    {
        since = now;
        last_input = 0;
        used.clear();
    }

    /// `input_age`: how long ago the keyboard or mouse was last touched
    Says Look(uint64_t now, uint64_t input_age)
    {
        uint64_t input = now > input_age ? now - input_age : 0;
        // (the hand that goes from the mouse to the monitor's button may still move it)
        if (input > since + kHand && input > last_input) {
            last_input = input;
            used.push_back(now);
        }
        while (!used.empty() && now - used.front() > kWindow)
            used.pop_front();
        // One touch in the dark (a bump, the volume keys) is no use of the PC; touches at several
        // looks over a while are
        if (used.size() >= kLooks && used.back() - used.front() >= kSpan)
            return Says::InUse;
        return !used.empty() && input_age < kQuiet ? Says::Wait : Says::Off;
    }

    static constexpr uint64_t kHand = 2000;
    static constexpr uint64_t kQuiet = 10000;
    static constexpr uint64_t kWindow = 30000;
    static constexpr uint64_t kSpan = 8000;
    static constexpr size_t kLooks = 3;

private:
    uint64_t since = 0, last_input = 0;
    std::deque<uint64_t> used; ///< the looks that found it touched anew, of the last kWindow
};

} // namespace brightness
