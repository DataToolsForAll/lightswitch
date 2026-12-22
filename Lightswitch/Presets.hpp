// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef PRESETS_HPP_
#define PRESETS_HPP_

#include "lighting/Lighting.hpp"

#include <functional>

/**
 * The lighting presets menu, shown from the tray menu ("Lighting presets") and from the
 * Lighting page ("Presets"): the saved presets (click to apply), "Save current lighting as…",
 * and Rename / Delete submenus. Commands come back through the main window's WM_COMMAND.
 */
namespace presets_ui {

constexpr UINT first_id = 0x6000;
constexpr UINT last_id = 0x64FF;

/// A new popup menu with the current presets (the caller destroys it)
HMENU BuildMenu(lighting::Engine& engine);
/// Save, rename and delete ask something first (a name or a confirmation)
bool OpensDialog(UINT id);
/// Handles a command from that menu (asks for names and confirmations); false: not one of ours
/// (`rules_changed`: the scenes by time and event were rewritten, for a scene renamed)
bool Handle(UINT id, HWND owner, lighting::Engine& engine, const std::function<void()>& rules_changed);

} // namespace presets_ui

#endif // PRESETS_HPP_
