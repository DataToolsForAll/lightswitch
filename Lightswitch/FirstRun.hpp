// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef FIRSTRUN_HPP_
#define FIRSTRUN_HPP_

#include "InfoWindow.hpp"

#include <string>

/// The short guide shown on the first start, and from the menu afterwards
namespace first_run {

/// What the user chose at its foot
enum class Choice
{
    Nothing,
    OpenFlyout,
    ChooseLights, ///< Lighting setup, where the devices found are listed
};

/// What it says: where the icon is, what a click does, and that nothing happens to the lights
/// until they are switched on. Kept to what a first look needs: the rest is in the guide online.
inline std::wstring GuideText()
{
    return L"Lightswitch is the small sun next to the clock. If you don't see it, it is behind the ^ arrow: drag it "
           L"onto the taskbar to keep it in sight.\n\n"
           L"•  Click it for the tabs: Display (HDR and brightness), Lighting and Audio.\n"
           L"•  Right-click it for scenes, hotkeys and the other settings.\n"
           L"•  Middle-click it to switch HDR.\n\n"
           L"Your lights stay as they are. Lightswitch only controls the ones you switch on, on the Lighting tab, and "
           L"gives them back to their own software when you quit.\n\n"
           L"No account and no tracking, and it never runs with administrator rights.";
}

/// The guide's window (the pictures for review are drawn from this too)
info_window::Page GuidePage(bool first_time, bool starts_at_sign_in, bool tells_of_versions);

/**
 * Shows the guide (modal). `first_time` words it as a welcome. Its two boxes, autostart and "Tell me
 * about new versions", are ticked only when they are on already, and applied as the user leaves them.
 */
Choice Show(HWND owner, bool first_time);

} // namespace first_run

#endif // FIRSTRUN_HPP_
