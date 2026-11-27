#ifndef LIGHTINGSETUP_HPP_
#define LIGHTINGSETUP_HPP_

#include "lighting/Lighting.hpp"

/// The detailed view: every device and zone found, with its switch, LED count, backend and
/// notes; LED counts for addressable headers, Identify, the Razer and screen options
namespace lighting_setup {
void Show(lighting::Engine& engine);
/// Engine status changed; refresh the window if it's open
void Refresh();
void Close();

/// File dialog for the Universal Screen's picture or GIF; when one is chosen the screen
/// switches to it. True when a file was chosen.
bool PickScreenPicture(HWND owner, lighting::Engine& engine);
/// File dialog and crop picker for the stats page's background; when one is chosen the
/// screen switches to the stats page. True when the setting changed.
bool PickScreenBackground(HWND owner, lighting::Engine& engine);
} // namespace lighting_setup

#endif // LIGHTINGSETUP_HPP_
