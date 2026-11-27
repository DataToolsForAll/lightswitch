// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// The running tray program: a hidden window that owns the notification icon, HDR, the
// brightness service, the lighting engine and the flyout, and answers the icon's menu.

#ifndef APP_HPP_
#define APP_HPP_

#include "WinSdk.h"

namespace app {

/// Creates the hidden main window (class app_ids::window_class), and with it everything the
/// program runs. The program then lives in the message loop until the window is destroyed.
HWND CreateMainWindow();

} // namespace app

#endif // APP_HPP_
