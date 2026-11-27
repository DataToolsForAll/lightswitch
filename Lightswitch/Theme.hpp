// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// The user's Windows appearance settings, as far as this program follows them: light or dark,
// transparency, high contrast and the accent colour. Read fresh on every call (they are cheap
// registry reads) so a WM_SETTINGCHANGE only has to ask again.

#ifndef THEME_HPP_
#define THEME_HPP_

#include "WinSdk.h"

#include <cstdint>

namespace theme {

/// Whether the shell (taskbar, Start, flyouts) is dark: "Choose your mode" for Windows
bool IsSystemDark();

/// Whether a notification icon needs a light glyph: a dark taskbar, or one in the accent colour
bool TaskbarNeedsLightIcons();

/// "Transparency effects" in the personalisation settings
bool TransparencyEnabled();

/// A high contrast theme is on (then the program draws with the system colours)
bool IsHighContrast();

/// The seven shades Windows derives from the accent colour, lightest first, each 0xRRGGBB
struct AccentColors
{
    uint32_t light3, light2, light1, base, dark1, dark2, dark3;
};
AccentColors GetAccentColors();

/// Makes this process's popup menus dark or light, so they match the taskbar
void MatchMenusToTaskbar(bool dark);

} // namespace theme

#endif // THEME_HPP_
