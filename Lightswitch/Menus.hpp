// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef MENUS_HPP_
#define MENUS_HPP_

#include "Availability.hpp"

#include <windows.h>

#include <string>
#include <vector>

/**
 * The icon's right-click menu and the flyout's settings menu, put together for this PC each time
 * one opens. Both come from the MENU_TRAY resource, which has every item. What this PC has never
 * had goes from its place to one submenu, "Not available on this PC", with the reason; what is
 * only away for now stays, greyed, and says so.
 */
namespace menus {

/// What decides how the menus look
struct Shape
{
    availability::State hdr = availability::State::Here;
    availability::State lights = availability::State::Here;
    availability::State screen = availability::State::Here;
    availability::State displays = availability::State::Here; ///< more than one of them
    bool hdr_on = false, hdr_switching = false;
    bool monitors = false, monitors_off = false; ///< they can be switched now (a virtual display is there), and are off
    bool night_light = true;          ///< Windows' Night light can be read and switched
    bool lighting = true;             ///< the lighting engine runs
    bool audio_has_icon = false;      ///< audio has an icon of its own, whose menu is the way to it
    bool lighting_has_icon = false;   ///< (its item has to stay then: it is the way back)
    bool sensors_missing = false;     ///< no sensor helper that can be used beside this program
    bool sensors_untrusted = false;   ///< ... since others can change the program's folder
    bool sensors_on = false;          ///< the helper has been switched on: its item is the way to remove it
    bool helper_busy = false;         ///< it is being installed or removed
    bool fans = false;                ///< fan control is unlocked: its submenu goes below the helper's item
};

/// Something this PC can't use, and why
struct Missing
{
    UINT command;
    std::wstring row;    ///< the menu's line: what, and why
    std::wstring detail; ///< said when it is chosen: what would make it available
    /// It was there once (this availability::Feature): `detail` then asks whether it is gone for good
    unsigned forget = 0;
};
std::vector<Missing> NotAvailable(const Shape& shape);

/// The settings button's menu: the Settings items, help, what isn't available, Quit. The caller
/// destroys it. `source`: the resource's popup (Tray::Menu), which is not changed.
HMENU ForButton(HMENU source, const Shape& shape);
/// The icon's right-click menu. `scenes`: the Scenes submenu (may be null), destroyed with it.
HMENU ForIcon(HMENU source, const Shape& shape, HMENU scenes);

} // namespace menus

#endif // MENUS_HPP_
