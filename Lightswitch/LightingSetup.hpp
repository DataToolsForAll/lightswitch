// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef LIGHTINGSETUP_HPP_
#define LIGHTINGSETUP_HPP_

#include "lighting/Lighting.hpp"

/// "Lighting setup": every device and zone found, with its switch, LED count,
/// backend and notes; LED counts for addressable headers, Split, Identify, the Razer option;
/// and what repairs things: Rescan, restarting OpenRGB, the log, the self-test
namespace lighting_setup {
/// `seen`: what this PC has ever had (availability::Feature bits)
void Show(lighting::Engine& engine, unsigned seen);
/// With the window open: select this zone's row; `split` also opens its Split dialog, else
/// the keyboard goes to its LED count
void SelectZone(const std::string& zone_key, bool split);
/// Engine status changed; refresh the window if it's open
void Refresh();
void Close();
/// Lighting setup, its Split window or the Stats page window: Tab, Escape and Enter work there
/// as in a dialog (the main message loop passes their keys to IsDialogMessage)
bool TakesDialogKeys(HWND window);

/// "Close them": shows what would be closed of the programs the status names (`program`: only
/// that one, a place in vendor_programs::Table(); SIZE_MAX: every one), as found now, and on a
/// yes closes it (Engine::ClosePrograms). One confirmation at a time; `owner` null puts it over
/// Lighting setup when that is open. False when nothing was started.
bool AskClosePrograms(HWND owner, lighting::Engine& engine, size_t program = SIZE_MAX);

/// File dialog for the Universal Screen's picture or GIF; when one is chosen the screen
/// switches to it. True when a file was chosen.
bool PickScreenPicture(HWND owner, lighting::Engine& engine);
/// File dialog and crop picker for the stats page's background; when one is chosen the
/// screen switches to the stats page. True when the setting changed.
bool PickScreenBackground(HWND owner, lighting::Engine& engine);
namespace stats_options {
/// The stats page's options window (tiles, their order, clock, color), owned by `owner`
void Show(HWND owner, lighting::Engine& engine);
}
} // namespace lighting_setup

#endif // LIGHTINGSETUP_HPP_
