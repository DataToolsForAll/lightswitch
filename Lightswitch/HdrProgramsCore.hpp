// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include "DisplayHdr.h"

#include <optional>
#include <string>
#include <utility>

namespace hdr_programs {

/**
 * What "HDR for programs" does at each look: on when a listed program appears, and back off when
 * it has ended, but only where HDR was switched on here. Pure, for the unit tests; Watcher feeds it.
 */
struct Core
{
    enum class Why
    {
        None,
        Started,     ///< a listed program runs
        Ended,       ///< it has ended
        EndedByHand, ///< it has ended, and HDR was switched off meanwhile
        Owed,        ///< the switch back off that couldn't be done before
    };
    struct Answer
    {
        std::optional<bool> to; ///< the state HDR is to be switched to now
        Why why = Why::None;
    };

    std::wstring running;     ///< the listed program last seen running; empty while none runs
    std::wstring last;        ///< the program an answer is about
    bool switched_on = false; ///< HDR was switched on here, for `running`
    bool off_owed = false;    ///< the switch back off is still to be done
    bool on_owed = false;     ///< HDR is still to be switched on for `running`: the desktop didn't show
    bool own_switch = false;  ///< a switch asked for here is under way
    bool undoing = false;     ///< that switch is the one back off
    bool retrying = false;    ///< ... tried once more
    bool refused_off = false; ///< the owed switch back off was asked for before, and Windows refused

    /// HDR is on because of a program, and is to be switched off again some time
    bool Owes() const { return switched_on || off_owed; }

    /// `seen`: a listed program that runs now, or empty. `usable`: the desktop shows, rather than the
    /// lock screen, a screen saver or an administrator prompt (Windows refuses to switch HDR then).
    Answer Look(const std::wstring& seen, hdrctl::State hdr, bool usable)
    {
        using hdrctl::State;
        if (!seen.empty()) {
            // No display with HDR is there, a monitor switched off, say: the program counts as
            // started once one is back
            if (running.empty() && hdr == State::Unavailable)
                return {};
            bool due = running.empty() || on_owed;
            running = seen;
            // HDR that is on already is not this one's business
            if (!due || hdr != State::Off) {
                on_owed = on_owed && hdr != State::On;
                return {};
            }
            on_owed = !usable;
            if (on_owed)
                return {};
            last = running;
            off_owed = refused_off = false;
            switched_on = own_switch = true;
            return { true, Why::Started };
        }
        if (running.empty()) {
            if (!off_owed || !usable || hdr == State::Unavailable)
                return {};
            off_owed = false;
            if (hdr != State::On)
                return {};
            own_switch = undoing = true;
            // (owed because the monitor was away: this is the first try)
            retrying = std::exchange(refused_off, false);
            return { false, Why::Owed };
        }
        last = std::move(running);
        running.clear();
        on_owed = false;
        if (!std::exchange(switched_on, false))
            return {};
        if (hdr == State::On) {
            own_switch = undoing = true;
            return { false, Why::Ended };
        }
        if (hdr == State::Off)
            return { std::nullopt, Why::EndedByHand };
        off_owed = true; // (the monitor is off: it comes back with HDR on)
        return {};
    }

    /// A switch has ended. `moved`: a display changed; `refused`: Windows refused one.
    void Finished(bool moved, bool refused, bool usable)
    {
        if (!std::exchange(own_switch, false))
            return;
        bool undo = std::exchange(undoing, false), retry = std::exchange(retrying, false);
        // The switch back off refused: tried again later, once more if the PC was in use already
        if (undo && (!moved || refused) && (!retry || !usable))
            off_owed = refused_off = true;
        // Nothing was switched on, so there is nothing to undo; refused because the desktop has
        // gone meanwhile (locked, a screen saver), it is tried again once it is back
        if (!undo && !moved) {
            switched_on = false;
            on_owed = refused && !usable && !running.empty();
        }
    }
};

/// How a switch over every display went, from what it did on each
struct Outcome
{
    bool moved = false;   ///< a display changed
    bool refused = false; ///< Windows refused one
    /// Nothing changed, and not because everything was there already
    bool Failed() const { return refused && !moved; }
};
template <typename Steps>
Outcome Judge(const Steps& steps)
{
    Outcome o;
    for (const auto& s : steps) {
        o.moved |= s.taken;
        o.refused |= s.sent && !s.taken;
    }
    return o;
}

} // namespace hdr_programs
