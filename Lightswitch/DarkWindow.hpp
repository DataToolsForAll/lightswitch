// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Windows' dark theme for the settings windows, which are made of Windows' standard controls.
// One line in a window (Follow) is all it takes. The controls stay what they are, so the keyboard
// and screen readers notice nothing: only their colors change. In the light theme and in a
// contrast theme nothing here draws or sets anything.

#ifndef DARKWINDOW_HPP_
#define DARKWINDOW_HPP_

#include "WinSdk.h"

#include "WinBuild.h"

#include <string>

namespace dark_window {

/// The colors, all opaque: what Windows 11 uses in its own dark dialogs, close to the flyout's
inline constexpr COLORREF kFace = RGB(0x20, 0x20, 0x20);   ///< the window (light: COLOR_BTNFACE)
inline constexpr COLORREF kField = RGB(0x2B, 0x2B, 0x2B);  ///< fields, lists, a page's upper part (COLOR_WINDOW)
inline constexpr COLORREF kText = RGB(0xFF, 0xFF, 0xFF);
inline constexpr COLORREF kGray = RGB(0x9D, 0x9D, 0x9D);   ///< disabled text, and a hint in an empty field
inline constexpr COLORREF kBorder = RGB(0x8A, 0x8A, 0x8A); ///< around a field

/// Whether the windows are dark. `apps_light`: "Choose your default app mode" in Windows' settings.
/// Windows' own dark controls came with Windows 10 1809 (build 0: not known, so a new one)
constexpr bool Applies(bool apps_light, bool contrast, DWORD build)
{
    return !apps_light && !contrast && (build == 0 || build >= winbuild::Win10_1809);
}

/// A color that a control drew for a white window, for a dark one: its lightness turned round, its
/// hue kept (a blue selection stays blue), white becoming `back` and black `text`
constexpr COLORREF Turned(COLORREF color, COLORREF back, COLORREF text)
{
    int c[] = { GetRValue(color), GetGValue(color), GetBValue(color) };
    int most = c[0] > c[1] ? c[0] : c[1], least = c[0] < c[1] ? c[0] : c[1];
    most = most > c[2] ? most : c[2], least = least < c[2] ? least : c[2];
    int by = 255 - most - least;
    auto one = [&](int v, int from, int to) { return BYTE(from + (to - from) * (v + by) / 255); };
    return RGB(one(c[0], GetRValue(back), GetRValue(text)), one(c[1], GetGValue(back), GetGValue(text)),
               one(c[2], GetBValue(back), GetBValue(text)));
}

/// Applies(), for this PC as it is now
bool Now();

/// Has a window and every control in it, also one made later, follow the theme for as long as it is
/// open. Called once, as soon as the window is there (WM_CREATE, WM_INITDIALOG).
void Follow(HWND window);

/// What a hotkey box says for a key as HKM_GETHOTKEY has it (0: none). The box can't be asked for it
void SetKeyText(std::wstring (*text)(WORD key));

/// Only the title bar, for a window that draws all the rest itself
void TitleBar(HWND window, bool dark);

/// A system color (COLOR_WINDOW, COLOR_BTNFACE, a text) or what stands for it in the dark theme,
/// for a window that paints a part of itself
COLORREF Color(int system_color);
HBRUSH Brush(int system_color); ///< (never deleted by the caller)

} // namespace dark_window

#endif // DARKWINDOW_HPP_
