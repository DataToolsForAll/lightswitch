// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef UITHEME_HPP_
#define UITHEME_HPP_

#include "FlyoutUI.hpp"
#include "Theme.hpp"

/// The colors of the windows Lightswitch draws itself: the flyouts and the Key colors window
namespace ui_theme {

inline D2D1_COLOR_F UiSysColor(int index, float alpha = 1.f)
{
    COLORREF c = GetSysColor(index);
    return D2D1::ColorF(GetRValue(c) / 255.f, GetGValue(c) / 255.f, GetBValue(c) / 255.f, alpha);
}

/// `backdrop`: Windows draws the window's background, so ours lets it through
inline UiColors MakeColors(bool dark, bool high_contrast, bool backdrop)
{
    auto accent = theme::GetAccentColors();
    UiColors c;
    if (high_contrast) {
        c.fill_background = true;
        c.background = UiSysColor(COLOR_WINDOW);
        c.footer = UiSysColor(COLOR_WINDOW);
        c.separator = UiSysColor(COLOR_WINDOWTEXT);
        c.border = UiSysColor(COLOR_WINDOWTEXT);
        c.text = UiSysColor(COLOR_WINDOWTEXT);
        c.text_secondary = UiSysColor(COLOR_WINDOWTEXT);
        c.text_disabled = UiSysColor(COLOR_GRAYTEXT);
        c.accent = UiSysColor(COLOR_HIGHLIGHT);
        c.text_on_accent = UiSysColor(COLOR_HIGHLIGHTTEXT);
        c.rail = UiSysColor(COLOR_WINDOWTEXT);
        c.thumb = UiSysColor(COLOR_WINDOW);
        c.thumb_border = UiSysColor(COLOR_WINDOWTEXT);
        c.control_fill = UiSysColor(COLOR_WINDOW);
        c.hover_fill = UiSysColor(COLOR_HIGHLIGHT, 0.3f);
        c.pressed_fill = UiSysColor(COLOR_HIGHLIGHT, 0.5f);
        c.focus = UiSysColor(COLOR_WINDOWTEXT);
        c.card = UiSysColor(COLOR_WINDOW);
        c.card_border = UiSysColor(COLOR_WINDOWTEXT);
        c.shadow = UiRGB(0x000000, 0.f);
        c.well = UiSysColor(COLOR_WINDOW);
        c.control_edge = UiSysColor(COLOR_WINDOWTEXT);
        c.knob_on = UiSysColor(COLOR_HIGHLIGHTTEXT);
        c.knob_off = UiSysColor(COLOR_WINDOWTEXT);
        c.toggle_on = UiSysColor(COLOR_HIGHLIGHT);
        c.toggle_on_edge = UiSysColor(COLOR_HIGHLIGHT);
    } else if (dark) {
        c.fill_background = !backdrop;
        c.background = UiRGB(0x2C2C2C);
        c.footer = UiRGB(0x000000, backdrop ? 0.22f : 0.25f);
        c.separator = UiRGB(0x000000, 0.35f);
        c.border = UiRGB(0x454545);
        c.text = UiRGB(0xFFFFFF);
        c.text_secondary = UiRGB(0xFFFFFF, 0.7f);
        c.text_disabled = UiRGB(0xFFFFFF, 0.363f);
        c.accent = UiRGB(accent.light2);
        c.text_on_accent = UiRGB(0x000000);
        c.rail = UiRGB(0xFFFFFF, 0.3f);
        c.thumb = UiRGB(0x454545);
        c.thumb_border = UiRGB(0xFFFFFF, 0.094f);
        c.control_fill = UiRGB(0xFFFFFF, 0.06f);
        c.hover_fill = UiRGB(0xFFFFFF, 0.084f);
        c.pressed_fill = UiRGB(0xFFFFFF, 0.054f);
        c.focus = UiRGB(0xFFFFFF);
        c.card = UiRGB(0xFFFFFF, 0.05f);
        c.card_border = UiRGB(0xFFFFFF, 0.07f);
        c.shadow = UiRGB(0x000000, 0.35f);
        c.well = UiRGB(0x000000, 0.2f);
        c.control_edge = UiRGB(0xFFFFFF, 0.1f);
        c.knob_on = UiRGB(0xFFFFFF);
        c.knob_off = UiRGB(0xFFFFFF, 0.62f);
        c.toggle_on = UiRGB(0x2FA866);
        c.toggle_on_edge = UiRGB(0x6FE0A0, 0.35f);
    } else {
        c.fill_background = !backdrop;
        c.background = UiRGB(0xF9F9F9);
        c.footer = UiRGB(0x000000, 0.04f);
        c.separator = UiRGB(0x000000, 0.08f);
        c.border = UiRGB(0xD6D6D6);
        c.text = UiRGB(0x000000, 0.896f);
        c.text_secondary = UiRGB(0x000000, 0.58f);
        c.text_disabled = UiRGB(0x000000, 0.361f);
        c.accent = UiRGB(accent.dark1);
        c.text_on_accent = UiRGB(0xFFFFFF);
        c.rail = UiRGB(0x000000, 0.25f);
        c.thumb = UiRGB(0xFFFFFF);
        c.thumb_border = UiRGB(0x000000, 0.12f);
        c.control_fill = UiRGB(0x000000, 0.024f);
        c.hover_fill = UiRGB(0x000000, 0.037f);
        c.pressed_fill = UiRGB(0x000000, 0.024f);
        c.focus = UiRGB(0x000000, 0.896f);
        c.card = UiRGB(0xFFFFFF, backdrop ? 0.5f : 0.7f);
        c.card_border = UiRGB(0x000000, 0.06f);
        c.shadow = UiRGB(0x000000, 0.14f);
        c.well = UiRGB(0x000000, 0.05f);
        c.control_edge = UiRGB(0x000000, 0.12f);
        c.knob_on = UiRGB(0xFFFFFF);
        c.knob_off = UiRGB(0x000000, 0.5f);
        c.toggle_on = UiRGB(0x1E8C4E);
        c.toggle_on_edge = UiRGB(0x0B5C2F, 0.35f);
    }
    return c;
}

} // namespace ui_theme

#endif // UITHEME_HPP_
