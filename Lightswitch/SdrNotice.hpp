// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// When to tell other programs that the SDR content brightness has changed. Windows sends no
// message for it, and a Chromium-based program reads the display's SDR white level again only
// on a display change, on being activated, or on a work area setting change: an idle window of
// one kept the old brightness until it was clicked. The brightness worker announces the change
// as a work area setting change, in two ways:
// - to the windows of Chromium-based programs only, once the slider has rested for a moment
//   and at a steady pace during a long drag (never once per step), so an idle one follows the
//   slider. Telling only those costs nothing measurable;
// - to every program, once, after the slider has rested for a second. Every program reacts to a
//   work area change, and that load slowed the brightness writes of a drag from a few
//   milliseconds behind the slider to a tenth of a second when it went to all of them during
//   the drag.

#ifndef SDRNOTICE_HPP_
#define SDRNOTICE_HPP_

#include <algorithm>
#include <chrono>
#include <optional>

class SdrNotice
{
public:
    using clock = std::chrono::steady_clock;
    static constexpr auto quiet = std::chrono::milliseconds(200);   ///< Chromium told: the slider at rest this long
    static constexpr auto spacing = std::chrono::milliseconds(250); ///< at least this between two: at most four a second
    static constexpr auto settle = std::chrono::seconds(1);         ///< every program told: the slider at rest this long

    /// Whom to announce to now
    enum class Send { none, chromium, everyone };

    /// An SDR content brightness write succeeded
    void Written(clock::time_point now)
    {
        if (!chromium_since)
            chromium_since = now;
        last_write = now;
        everyone_owed = true;
    }

    /// When the next announcement is due, whichever comes first (none: nothing written since the
    /// last one to every program)
    std::optional<clock::time_point> DueAt() const
    {
        if (!everyone_owed)
            return std::nullopt;
        auto at = last_write + settle;
        if (auto chromium = ChromiumAt())
            at = std::min(at, *chromium);
        return at;
    }

    /// Whom to announce to now; the writes so far count as announced to them. The one to every
    /// program reaches the Chromium-based ones too, and after it nothing is owed until the next
    /// write.
    Send Take(clock::time_point now)
    {
        if (everyone_owed && now >= last_write + settle) {
            everyone_owed = false;
            chromium_since.reset();
            last_sent = now;
            return Send::everyone;
        }
        if (auto chromium = ChromiumAt(); chromium && now >= *chromium) {
            chromium_since.reset();
            last_sent = now;
            return Send::chromium;
        }
        return Send::none;
    }

private:
    std::optional<clock::time_point> chromium_since; ///< the first write not yet told to Chromium
    clock::time_point last_write {};
    bool everyone_owed = false; ///< a write not yet told to every program
    std::optional<clock::time_point> last_sent;      ///< the last announcement, of either kind

    /// When the Chromium-based programs are due to be told. Never sooner than `spacing` after the
    /// last announcement, also for a write that came just after it and was then left alone
    /// (writes a fifth of a second apart would otherwise be announced five times a second).
    std::optional<clock::time_point> ChromiumAt() const
    {
        if (!chromium_since)
            return std::nullopt;
        auto at = std::min(last_write + quiet, *chromium_since + spacing);
        if (last_sent)
            at = std::max(at, *last_sent + spacing);
        return at;
    }
};

#endif // SDRNOTICE_HPP_
