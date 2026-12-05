// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef FIRSTRUN_HPP_
#define FIRSTRUN_HPP_

#include "WinSdk.h"

#include <functional>

namespace lighting {
class Engine;
}

/// The short guide shown on the first start, and from the menu afterwards
namespace first_run {

/**
 * Shows the guide (modal). `first_time` words it as a welcome. The autostart box is ticked only
 * when autostart is already on, and applied as the user leaves it. While lighting control is
 * off, a button turns it on (`engine` may be null: then there's no such button);
 * `open_setup` is called when the user chooses to open Lighting setup.
 */
/// `has_screen`: this PC has a Universal Screen (unused: the guide says what the memory
/// temperatures are for on every PC).
void Show(HWND owner, bool first_time, lighting::Engine* engine, std::function<void()> open_setup, bool has_screen);

} // namespace first_run

#endif // FIRSTRUN_HPP_
