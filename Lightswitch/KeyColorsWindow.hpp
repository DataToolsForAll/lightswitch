// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef KEYCOLORSWINDOW_HPP_
#define KEYCOLORSWINDOW_HPP_

#include "lighting/Lighting.hpp"

#include <string>

/// The "Key colors" window: gives single keys of a keyboard, or single LEDs of any other zone, a
/// color of their own on top of the zone's look. One at a time, on the UI thread.
namespace key_colors_window {

/// Opens it for a zone or a part of one; the one that is open is brought forward, or gives way
/// (asking first when it has changes)
void Show(lighting::Engine& engine, std::string zone_key);

/// The lighting's state may have changed: the device came or went, a scene was applied
void Refresh();

/// The program speaks another language: the window with its title and the keys' names, too. (It isn't
/// closed: it may hold changes.)
void LanguageChanged();

/// Before the engine goes: closes without asking
void Close();

/// Draws the window's contents in several states, with made-up devices, into PNG files in `dir`, and
/// adds what a screen reader is told of them to `read_out` (testing aid: no window, no engine)
bool RenderPreviews(const std::wstring& dir, std::string& read_out);

} // namespace key_colors_window

#endif // KEYCOLORSWINDOW_HPP_
