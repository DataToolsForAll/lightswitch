// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef FIRSTRUN_HPP_
#define FIRSTRUN_HPP_

#include "InfoWindow.hpp"
#include "Lang.hpp"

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
/// `hdr`: this PC has, or has had, an HDR display
inline std::wstring GuideText(bool hdr = true)
{
    std::wstring text = T(L"Lightswitch is the small sun next to the clock. If you don't see it, it is behind the ^ arrow: drag it "
                          L"onto the taskbar to keep it in sight.");
    // lang: a line of a list, after a dot; "it" is the icon; the tabs' names are those in the program
    text += std::wstring(L"\n\n•  ") + (hdr ? T(L"Click it for the tabs: Display (HDR and brightness), Lighting and Audio.")
                                            : T(L"Click it for the tabs: Display (brightness), Lighting and Audio."));
    text += std::wstring(L"\n•  ") + T(L"Turn the mouse wheel over it to set the brightness of all displays at once."); // lang: "it" is the icon
    text += std::wstring(L"\n•  ") + T(L"Right-click it for scenes, hotkeys and the other settings."); // lang: "it" is the icon
    if (hdr)
        text += std::wstring(L"\n•  ") + T(L"Middle-click it to switch HDR."); // lang: "it" is the icon
    text += std::wstring(L"\n\n")
        + T(L"Your lights stay as they are. Lightswitch only controls the ones you switch on, on the Lighting tab, and "
            L"gives them back to their own software when you quit.");
    text += std::wstring(L"\n\n") + T(L"No account and no tracking, and it never runs with administrator rights.");
    return text;
}

/// The guide's window (the pictures for review are drawn from this too)
info_window::Page GuidePage(bool first_time, bool starts_at_sign_in, bool tells_of_versions, bool hdr = true);

/**
 * Shows the guide (modal). `first_time` words it as a welcome. Its two boxes, autostart and "Tell me
 * about new versions", are ticked only when they are on already, and applied as the user leaves them.
 */
Choice Show(HWND owner, bool first_time, bool hdr);

} // namespace first_run

#endif // FIRSTRUN_HPP_
