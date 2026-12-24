// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef AWAYRULES_HPP_
#define AWAYRULES_HPP_

/**
 * When the lights go dark because nobody can see them, by the two options in the settings menu:
 * locked or asleep, and the monitors off. Pure, for the unit tests.
 */
namespace away {

struct Now
{
    bool locked = false;       ///< the session is locked
    bool suspending = false;   ///< the PC is going to sleep, or asleep
    bool ending = false;       ///< signing out or shutting down
    bool displays_off = false; ///< Windows has switched the displays off
    bool none_on = false;      ///< no monitor is on (their own buttons, or only a virtual display is left)
    bool others_turn = false;  ///< another person's session uses the PC and its lights
    bool lit = true;           ///< Lighting is on
};

struct Options
{
    bool locked_or_asleep = true;
    bool monitors_off = true;
};

/// Whether the monitors are worth asking: the option is on, and only their answer can still change something
inline bool Watch(const Now& n, const Options& o)
{
    return o.monitors_off && n.lit && !n.suspending && !n.ending && !n.displays_off && !n.others_turn
        && !(n.locked && o.locked_or_asleep);
}

/// Whether the lights are to be dark. (Asleep, the monitors are off too, so either option counts.)
inline bool Dark(const Now& n, const Options& o)
{
    return (o.locked_or_asleep && (n.locked || n.suspending || n.ending))
        || (o.monitors_off && (n.displays_off || n.suspending || n.none_on))
        || ((o.locked_or_asleep || o.monitors_off) && n.others_turn);
}

/// Whether nobody is at the PC, whatever the options say
inline bool Nobody(const Now& n)
{
    return n.locked || n.suspending || n.ending || n.displays_off || n.none_on || n.others_turn;
}

} // namespace away

#endif // AWAYRULES_HPP_
