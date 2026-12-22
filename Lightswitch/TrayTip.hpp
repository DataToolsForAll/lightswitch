// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include <string>
#include <string_view>

#include "WinSdk.h"

/**
 * A tooltip of the program's own for a notification icon, shown while the mouse wheel turns over
 * it. The shell's tooltip can't follow a value that changes with every notch: a new text hides
 * it and shows it again, placed anew each time (it seems to jump and flash), and on a second
 * display's taskbar it keeps the old text. This one changes its text in place and stays where it
 * first appeared: next to the icon, on the side away from the taskbar.
 */
class TrayTip
{
public:
    explicit TrayTip(HWND owner);
    ~TrayTip();
    TrayTip(const TrayTip&) = delete;
    TrayTip& operator=(const TrayTip&) = delete;

    /// Shows `text` (lines split by '\n') by the icon at `icon` (screen pixels), dark or light
    /// as the taskbar is; while shown, a new text changes it where it is
    void Show(std::wstring_view text, const RECT& icon, bool dark);
    void Hide();
    bool Visible() const { return shown; }

    /// Where a tip goes when the shell can't say where the icon is (hidden under the ^ arrow):
    /// the spot on the taskbar's edge by the clock, from the monitor's work area and full area
    static RECT ByTheClock(const RECT& work, const RECT& monitor)
    {
        LONG x = work.right - 1;
        if (work.top > monitor.top)
            return { x, work.top - 1, x + 1, work.top };
        return { x, work.bottom, x + 1, work.bottom + 1 };
    }

private:
    void Create();
    void Place(const RECT& icon);

    HWND owner = nullptr;
    HWND tip = nullptr;
    std::wstring text;
    bool shown = false;
    int theme = -1; ///< the theme set on the tip: 1 dark, 0 light, -1 none yet
    /// Where it was put when it appeared: the edge that faces the icon stays there
    enum class Side { Above, Below, Left, Right } side = Side::Above;
    POINT anchor {};
};
