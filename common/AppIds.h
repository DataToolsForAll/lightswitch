// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Names this program leaves on a PC: registry keys, kernel objects, window classes and the
// autostart entry (the memory sensor helper's names are in MemorySensors.h). Kept in one place
// so none of them can drift apart.
#pragma once

namespace app_ids {

inline constexpr wchar_t product[] = L"Lightswitch";

/// HKCU (the user's settings); "Lighting" below it holds the lighting setup
inline constexpr wchar_t settings_key[] = L"Software\\Lightswitch";
/// The two pages the Help menu opens in the browser
inline constexpr wchar_t web_guide[] = L"https://github.com/DataToolsForAll/lightswitch/blob/main/docs/GUIDE.md";
inline constexpr wchar_t web_releases[] = L"https://github.com/DataToolsForAll/lightswitch/releases";
/// HKLM, written only by an administrator (the memory sensor helper's "MemorySensors" value)
inline constexpr wchar_t machine_key[] = L"SOFTWARE\\Lightswitch";

/// HKLM: what the installer registers (its "InstallLocation" is the installed copy's folder)
inline constexpr wchar_t uninstall_key[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Lightswitch";

/// Value name under HKCU\Software\Microsoft\Windows\CurrentVersion\Run
inline constexpr wchar_t run_value[] = L"Lightswitch";

/// Main window class (found by a second start and by the installer)
inline constexpr wchar_t window_class[] = L"LightswitchWindow";
/// Single instance, per session
inline constexpr wchar_t instance_mutex[] = L"Local\\Lightswitch.SingleInstance.{6915CCF3-6AA5-433D-A7F5-7930861AC04A}";
/// Registered message: a second start asks the running copy to open its flyout
inline constexpr wchar_t show_flyout_message[] = L"Lightswitch.ShowFlyout";

} // namespace app_ids
