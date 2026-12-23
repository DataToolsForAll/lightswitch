// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include <algorithm>
#include <cstdint>

/**
 * How long the lighting threads rest between two passes when nothing asks for one. Changes (a
 * color, a switch, a device that comes or goes) wake them at once; the passes in between only
 * resend a still color every ten seconds, and notice what Windows and the device programs don't
 * tell. A moving effect sets its own pace. Pure, for the unit tests.
 */
namespace idle_pace {

/// A frame of a moving effect
constexpr unsigned kFrameMs = 33;
/// Somebody looks at the status, or something is still settling
constexpr unsigned kBriskMs = 1000;
/// Nothing has changed for kSettledMs, and no window of the program shows
constexpr unsigned kCalmMs = 5000;
constexpr uint64_t kSettledMs = 60000;
/// The longest a driver's thread with nothing to do rests (it is woken for work before)
constexpr unsigned kDriverIdleMs = 5 * 60 * 1000;
/// How often USB is listed again although Windows tells when a device comes or goes: in case it
/// didn't, and more often while something is there that can drop out by itself
constexpr unsigned kUsbListMs = 5 * 60 * 1000;

/// Whether a program is looked for again (a walk through Windows' list of installed programs): often
/// while it is there or `expected`, seldom while it isn't and nobody waits for it
inline bool LookAgain(bool looked_before, bool found, bool expected, uint64_t since_last_look)
{
    return !looked_before || since_last_look >= (found || expected ? 30000u : 5u * 60 * 1000);
}

/// `changed_at`: when something last changed; `brisk`: something runs that needs every second
inline unsigned Rest(bool animating, bool brisk, uint64_t now, uint64_t changed_at)
{
    if (animating)
        return kFrameMs;
    return brisk || now - changed_at < kSettledMs ? kBriskMs : kCalmMs;
}

/// Wireless devices are given what happens now (the display's colors, the loudness of the music) once
/// a second, not in frames: nothing "animates", but it needs every second. `sounds`: music plays now;
/// `dark`: the lights are out (nobody looks, or Lighting is off), so there is nothing to follow
inline bool WirelessFollows(bool dark, bool screen, bool music, bool sounds)
{
    return !dark && (screen || (music && sounds));
}

/// The OpenRGB thread's while not connected: until the next try, which `next_connect` says
inline unsigned RestUntil(uint64_t now, uint64_t next_connect)
{
    if (next_connect <= now)
        return kBriskMs;
    return unsigned(std::clamp<uint64_t>(next_connect - now, kBriskMs, kDriverIdleMs));
}

} // namespace idle_pace
