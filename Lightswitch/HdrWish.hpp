// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include "DisplayHdr.h"

#include <optional>
#include <utility>

namespace hdr_wish {

/**
 * Windows refuses to switch HDR (error 5) while the lock screen, a screen saver or an
 * administrator prompt shows. A switch the user asked for just before is remembered then and
 * done once the desktop is back: once, and not when it was switched some other way meanwhile.
 * HDR for programs remembers its own (hdr_programs::Core). Pure, for the unit tests.
 */
class Wish
{
public:
    /// The user asks for a switch. `usable`: the desktop shows.
    void Asked(bool usable)
    {
        wanted.reset();
        asked = true;
        again = false;
        asked_usable = usable;
    }

    /// Another switch begins (HDR for programs): the user's wish, if one waits, still waits
    void OtherAsked() { asked = false; }

    /// That switch has ended. True when it was refused only because the desktop didn't show: it
    /// is tried again, so nothing has to be said about it yet.
    bool Finished(bool to, bool switched, bool usable)
    {
        if (!std::exchange(asked, false) || std::exchange(again, false) || switched || (asked_usable && usable))
            return false;
        wanted = to;
        return true;
    }

    bool Waits() const { return wanted.has_value(); }

    /// The state to switch to now, if one is still to be done. Asked for as the user's own switch
    /// (Asked is called again by it).
    std::optional<bool> Look(hdrctl::State hdr, bool usable)
    {
        if (!wanted || !usable)
            return std::nullopt;
        // (no display with HDR there: it may be a monitor waking up)
        if (hdr == hdrctl::State::Unavailable)
            return std::nullopt;
        bool to = *std::exchange(wanted, std::nullopt);
        if (to == (hdr == hdrctl::State::On))
            return std::nullopt;
        return to;
    }

    /// The switch Look gave has begun: refused again, it isn't tried a third time
    void Again() { again = true; }

private:
    std::optional<bool> wanted;
    bool asked = false, asked_usable = true;
    bool again = false;
};

} // namespace hdr_wish
