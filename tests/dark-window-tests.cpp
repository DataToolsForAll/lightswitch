// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The settings windows' dark theme (Lightswitch/DarkWindow.hpp): when it is used, and that its
 * colors can be read: 4.5 to 1 for text, 3 to 1 for the line around a field. */

#include "DarkWindow.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

int failed = 0;

void Check(bool ok, const char* what)
{
    if (!ok) {
        failed++;
        std::printf("FAIL: dark windows: %s\n", what);
    }
}

/// The contrast of two colors as WCAG 2 reckons it, 1 to 21
double Contrast(COLORREF a, COLORREF b)
{
    auto light = [](COLORREF c) {
        auto part = [](int v) {
            double s = v / 255.;
            return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * part(GetRValue(c)) + 0.7152 * part(GetGValue(c)) + 0.0722 * part(GetBValue(c));
    };
    double x = light(a) + 0.05, y = light(b) + 0.05;
    return std::max(x, y) / std::min(x, y);
}

} // namespace

int DarkWindowTests()
{
    using namespace dark_window;
    Check(Applies(false, false, winbuild::Win10_1809) && Applies(false, false, winbuild::Win11_24H2), "dark apps: dark windows");
    Check(Applies(false, false, 0), "a Windows that doesn't say its build is a new one");
    Check(!Applies(true, false, winbuild::Win11_24H2), "light apps: light windows");
    Check(!Applies(false, true, winbuild::Win11_24H2) && !Applies(true, true, winbuild::Win11_24H2), "a contrast theme: Windows' own colors");
    Check(!Applies(false, false, winbuild::Win10_1803), "before Windows had dark controls: light");

    for (COLORREF back : { kFace, kField }) {
        Check(Contrast(kText, back) >= 7, "text");
        Check(Contrast(kGray, back) >= 4.5, "gray text");
        Check(Contrast(kText, back) > 2 * Contrast(kGray, back), "gray text is told from the other");
        Check(Contrast(kBorder, back) >= 3, "the line around a field");
    }

    // The hotkey box and the time field: what they draw for a white window, turned round
    const auto turned = [](COLORREF c) { return Turned(c, kField, kText); };
    const COLORREF white = RGB(255, 255, 255), black = RGB(0, 0, 0), selection = RGB(0, 0x78, 0xD7), gray = RGB(0x6D, 0x6D, 0x6D);
    Check(turned(white) == kField && turned(black) == kText, "white and black change places");
    Check(Contrast(turned(white), turned(selection)) >= 4.5, "text in the selected part");
    Check(Contrast(turned(selection), turned(white)) >= 3, "the selected part itself");
    Check(GetBValue(turned(selection)) > GetRValue(turned(selection)) + 100, "the selection stays blue");
    Check(Contrast(turned(gray), kField) >= 4.5, "gray text stays readable");
    for (COLORREF c : { RGB(255, 0, 0), RGB(0, 255, 0), RGB(0, 0, 255), RGB(255, 255, 0), RGB(1, 254, 128) }) {
        COLORREF t = turned(c);
        Check(GetRValue(t) >= GetRValue(kField) && GetGValue(t) >= GetGValue(kField) && GetBValue(t) >= GetBValue(kField), "nothing runs over");
    }
    return failed;
}
