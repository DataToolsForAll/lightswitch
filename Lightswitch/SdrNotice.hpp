// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// When to tell Chromium-based programs that the SDR content brightness has changed. Windows
// sends no message for it, and a Chromium-based program (Chrome, Edge, Electron and CEF
// programs, WebView2) reads the display's SDR white level again only on a display change, on
// being activated, or on a work area setting change that reaches the one hidden top-level
// window its browser process watches display changes on: an idle window of one kept the old
// brightness until it was clicked. The brightness worker therefore sends a work area setting
// change to those hidden windows only. Their visible windows gain nothing from it (each would
// only recalculate its frame), and no other program is known to read the level again on it,
// while sending it to every program cost Explorer alone about 0.4 s of CPU each time.
// Two kinds of notice:
// - "moving": while writes keep coming, at most every 250 ms, to the programs that have a
//   Chromium window on screen, so that window follows the slider about four times a second;
// - "rested": once the slider has rested 200 ms, to every Chromium-based program, so all of
//   them are current a moment after it rests (a tray program with nothing on screen, and
//   WebView2 content inside another program's window, follow then). A single step or a wheel
//   notch gives just this one.
// Never two notices of either kind within 250 ms.

#ifndef SDRNOTICE_HPP_
#define SDRNOTICE_HPP_

#include <algorithm>
#include <chrono>
#include <optional>

class SdrNotice
{
public:
    using clock = std::chrono::steady_clock;
    static constexpr auto quiet = std::chrono::milliseconds(200);   ///< "rested": the slider at rest this long
    static constexpr auto spacing = std::chrono::milliseconds(250); ///< at least this between two: at most four a second

    /// Which notice to send now
    enum class Send { none, moving, rested };

    /// An SDR content brightness write succeeded
    void Written(clock::time_point now)
    {
        if (!moving_since)
            moving_since = now;
        last_write = now;
        rested_owed = true;
    }

    /// When the next notice is due, of either kind (none: nothing written since the last
    /// "rested" one)
    std::optional<clock::time_point> DueAt() const
    {
        if (!rested_owed)
            return std::nullopt;
        auto at = RestedAt();
        if (auto moving = MovingAt())
            at = std::min(at, *moving);
        return at;
    }

    /// Which notice to send now; the writes so far count as told to those it reaches. After a
    /// "rested" one nothing is owed until the next write.
    Send Take(clock::time_point now)
    {
        if (!rested_owed)
            return Send::none;
        if (now >= RestedAt()) {
            rested_owed = false;
            moving_since.reset();
            last_sent = now;
            return Send::rested;
        }
        if (auto moving = MovingAt(); moving && now >= *moving) {
            moving_since.reset();
            last_sent = now;
            return Send::moving;
        }
        return Send::none;
    }

    /// Whether a write has not been followed by a "rested" notice yet (sent on the way out)
    bool RestedOwed() const { return rested_owed; }

private:
    std::optional<clock::time_point> moving_since; ///< the first write not yet told by any notice
    clock::time_point last_write {};
    bool rested_owed = false;                  ///< a write not yet followed by a "rested" notice
    std::optional<clock::time_point> last_sent; ///< the last notice, of either kind

    /// Never sooner than `spacing` after the last notice
    clock::time_point Spaced(clock::time_point at) const { return last_sent ? std::max(at, *last_sent + spacing) : at; }

    /// The slider has rested `quiet` (only while a "rested" notice is owed)
    clock::time_point RestedAt() const { return Spaced(last_write + quiet); }

    /// Writes have kept coming for `spacing` since the last notice
    std::optional<clock::time_point> MovingAt() const
    {
        if (!moving_since)
            return std::nullopt;
        return Spaced(*moving_since + spacing);
    }
};

#endif // SDRNOTICE_HPP_
