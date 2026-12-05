// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Whether the displays' work areas really changed. A WM_SETTINGCHANGE for SPI_SETWORKAREA also
// comes when nothing about them did: the brightness worker broadcasts one to every program once
// the slider has rested a second after an SDR content brightness change (see SdrNotice.hpp), and
// a window that re-themes on every setting change would then redraw for nothing each time.

#ifndef WORKAREA_HPP_
#define WORKAREA_HPP_

#include "WinSdk.h"

#include <vector>

class WorkAreaWatch
{
public:
    WorkAreaWatch() : areas(Read()) { }

    /// Whether the work areas differ from the last look (and remembers these)
    bool Changed()
    {
        auto now = Read();
        bool changed = now.size() != areas.size();
        for (size_t i = 0; !changed && i < now.size(); i++)
            changed = !EqualRect(&now[i], &areas[i]);
        areas = std::move(now);
        return changed;
    }

private:
    std::vector<RECT> areas;

    static std::vector<RECT> Read()
    {
        std::vector<RECT> out;
        EnumDisplayMonitors(
            nullptr, nullptr,
            [](HMONITOR monitor, HDC, LPRECT, LPARAM param) -> BOOL {
                MONITORINFO mi { sizeof(mi) };
                if (GetMonitorInfoW(monitor, &mi))
                    reinterpret_cast<std::vector<RECT>*>(param)->push_back(mi.rcWork);
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&out));
        return out;
    }
};

#endif // WORKAREA_HPP_
