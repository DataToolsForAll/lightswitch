// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef AVAILABILITY_HPP_
#define AVAILABILITY_HPP_

/**
 * What this PC can use, and what it could at any time before. A control for something this PC has
 * never had (an HDR display, lighting, a Universal Screen) only stands in the way: it is left out,
 * and named under "Not available on this PC" with what would bring it. Something that was there
 * before is only away for now (a monitor switched off, a cable out): its control stays where it
 * was, greyed, so that nothing seems to have vanished. What was sold or given away is only away
 * too, as far as a program can tell: its owner says so under "Not available on this PC" (Forget).
 */
#include "WinSdk.h"

namespace availability {

/// Bits, as they are stored: never give one another meaning
enum Feature : unsigned
{
    Hdr = 1,    ///< a display Windows can switch to HDR
    Lights = 2, ///< any lighting device (or OpenRGB, which brings them)
    Screen = 4, ///< a Lian Li Universal Screen
    Razer = 8,  ///< a Razer device
    SeveralDisplays = 16, ///< more than one display at a time
};
constexpr unsigned kEverything = Hdr | Lights | Screen | Razer | SeveralDisplays;

enum class State
{
    Never, ///< not once so far
    Away,  ///< it was there before
    Here,
};

constexpr State Of(Feature feature, unsigned here, unsigned seen)
{
    return (here & feature) ? State::Here : (seen & feature) ? State::Away : State::Never;
}

/// What an older version's settings tell about this PC, for the first start of a version that
/// remembers: someone who set these up had the thing, even if it is switched off just now
struct Traces
{
    bool hdr_programs = false;       ///< programs listed under HDR for programs
    bool backlight_in_hdr = false;
    bool hdr_hotkey = false;         ///< a shortcut for HDR on / off
    bool device_switches = false;    ///< a lighting device was found once
    bool screen_switch = false;      ///< the Universal Screen was
    bool razer_answers = false;      ///< a Razer device was asked what it can do
    bool linked_displays = false;    ///< Link displays is on
};

/// What goes with a thing whose owner says it is gone: without any lighting device there is no
/// Razer one and no Universal Screen either. What is there now stays.
constexpr unsigned Without(unsigned features, unsigned here, unsigned seen)
{
    if (features & Lights)
        features |= Razer | Screen;
    return seen & (~features | here);
}

constexpr unsigned Inferred(const Traces& t)
{
    return (t.hdr_programs || t.backlight_in_hdr || t.hdr_hotkey ? unsigned(Hdr) : 0u) | (t.device_switches || t.screen_switch ? unsigned(Lights) : 0u)
        | (t.screen_switch ? unsigned(Screen) : 0u) | (t.razer_answers ? unsigned(Razer) : 0u)
        | (t.linked_displays ? unsigned(SeveralDisplays) : 0u);
}

/// What is there now and what was seen so far; new ones are stored as they turn up. A note about
/// this PC, not a setting: export and import leave it out.
class Memory
{
public:
    Memory(); ///< reads what is stored
    ~Memory();
    Memory(const Memory&) = delete;
    Memory& operator=(const Memory&) = delete;
    /// True when the feature's state has changed by it
    bool Note(Feature feature, bool is_here);
    /// This PC never had `features` (bits), but for those that are there now: their owner hasn't
    /// them any more. The next one that turns up is noted as the first was.
    void Forget(unsigned features);
    State Of(Feature feature) const { return availability::Of(feature, here, seen); }
    unsigned Seen() const { return seen; }

private:
    void Store() const;
    /// Tells the sensor helper whether to leave the port of a screen that is gone alone
    void TellHelper();
    unsigned here = 0, seen = 0;
    bool screen_gone = false; ///< its owner said so, and none has turned up since
    HANDLE gone_event = nullptr;
};

} // namespace availability

#endif // AVAILABILITY_HPP_
