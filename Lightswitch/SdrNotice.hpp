// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// When to tell other programs that the SDR content brightness has changed. Windows sends no
// message for it, and a Chromium-based program reads the display's SDR white level again only
// on a display change, on being activated, or on a work area setting change: an idle window of
// one kept the old brightness until it was clicked. The brightness worker announces the change
// as a work area setting change once the slider has rested for a moment, and at a steady pace
// during a long drag, never once per step (every top-level window gets the message).

#ifndef SDRNOTICE_HPP_
#define SDRNOTICE_HPP_

#include <algorithm>
#include <chrono>
#include <optional>

class SdrNotice
{
public:
    using clock = std::chrono::steady_clock;
    static constexpr auto quiet = std::chrono::milliseconds(200);   ///< the slider at rest this long
    static constexpr auto spacing = std::chrono::milliseconds(250); ///< at least this between two: at most four a second

    /// An SDR content brightness write succeeded
    void Written(clock::time_point now)
    {
        if (!pending_since)
            pending_since = now;
        last_write = now;
    }

    /// When the announcement is due (none: nothing written since the last one). Never sooner
    /// than `spacing` after the last one, also for a write that came just after it and was then
    /// left alone (writes a fifth of a second apart would otherwise be announced five times a
    /// second).
    std::optional<clock::time_point> DueAt() const
    {
        if (!pending_since)
            return std::nullopt;
        auto at = std::min(last_write + quiet, *pending_since + spacing);
        if (last_sent)
            at = std::max(at, *last_sent + spacing);
        return at;
    }

    /// Whether to announce now; if so, the writes so far count as announced
    bool Take(clock::time_point now)
    {
        auto at = DueAt();
        if (!at || now < *at)
            return false;
        pending_since.reset();
        last_sent = now;
        return true;
    }

private:
    std::optional<clock::time_point> pending_since; ///< the first write not yet announced
    clock::time_point last_write {};
    std::optional<clock::time_point> last_sent; ///< the last announcement
};

#endif // SDRNOTICE_HPP_
