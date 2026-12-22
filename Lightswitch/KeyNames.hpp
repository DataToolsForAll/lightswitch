// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef KEYNAMES_HPP_
#define KEYNAMES_HPP_

#include "WinSdk.h"

#include "lighting/KeyLayout.hpp"

#include <string>

/// What the keys in the "Key colors" window are called, by the keyboard layout in use. Which key a
/// place is, the lighting knows (KeyLayout.hpp); these ask Windows what is printed on it.
namespace key_names {

/// The short text drawn on a key: "A", "PgUp", "↑"; empty for a key without one (Space)
std::wstring Cap(const lighting::keylayout::Cell& cell, HKL keyboard);

/// The name in full, for tooltips and screen readers: "Page Up", "Number pad 7". An LED that is no
/// key goes by the device's name for it, or as "LED `number`".
std::wstring Full(const lighting::keylayout::Cell& cell, int number, HKL keyboard);

/// The four keys games are played with, as they are printed: WASD, or ZQSD on a French keyboard
std::wstring Wasd(HKL keyboard);

/// Which key a WM_KEYDOWN or WM_KEYUP is about (keylayout::Key::scan), 0: can't be told
unsigned ScanOfMessage(WPARAM key, LPARAM info);

} // namespace key_names

#endif // KEYNAMES_HPP_
