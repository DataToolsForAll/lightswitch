// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef SMARTLIGHTSWINDOW_HPP_
#define SMARTLIGHTSWINDOW_HPP_

#include "lighting/Lighting.hpp"

/// "Smart lights": finds, pairs, adds and forgets the lights on the home network. Opening it
/// sends nothing; only its buttons do.
namespace smart_lights_window {
void Show(lighting::Engine& engine);
void Close();
/// Tab, Escape and Enter work in it as in a dialog (see lighting_setup::TakesDialogKeys)
bool TakesDialogKeys(HWND window);
} // namespace smart_lights_window

#endif // SMARTLIGHTSWINDOW_HPP_
