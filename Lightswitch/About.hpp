// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// "About Lightswitch": the version, the licence and who makes it.

#ifndef ABOUT_HPP_
#define ABOUT_HPP_

#include "InfoWindow.hpp"

namespace about {

/// What the window shows
info_window::Page AboutPage();

/// Shows it over `owner` (none, or one not to be seen: in the middle of the screen) until it is closed
void Show(HWND owner);

} // namespace about

#endif // ABOUT_HPP_
