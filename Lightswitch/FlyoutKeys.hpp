// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include "WinSdk.h"

/// Keys that work the same wherever the flyout's focus is. Pure, for the unit tests.
namespace flyout_keys {

/// The key that opens the menu of what has the focus: the menu key, or Shift+F10 for the many
/// keyboards without one
inline bool IsMenuKey(WPARAM key, bool shift)
{
    return key == VK_APPS || (key == VK_F10 && shift);
}

/// The tab Ctrl+Tab goes to from the one at `at` of `count`, `back` with Shift; around at the ends
inline int NextTab(int at, int count, bool back)
{
    if (count <= 0)
        return -1;
    if (at < 0 || at >= count)
        return 0;
    return (at + (back ? count - 1 : 1)) % count;
}

} // namespace flyout_keys
