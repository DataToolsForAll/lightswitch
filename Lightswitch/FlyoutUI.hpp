// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Shared drawing helpers for the flyout (Windows 11 style controls) */

#ifndef FLYOUTUI_HPP_
#define FLYOUTUI_HPP_

#include "WinSdk.h"

#include <algorithm>
#include <cstdint>
#include <string>

#include <d2d1.h>
#include <dwrite.h>

struct UiColors
{
    bool fill_background = true;
    D2D1_COLOR_F background;
    D2D1_COLOR_F footer;
    D2D1_COLOR_F separator;
    D2D1_COLOR_F border;
    D2D1_COLOR_F text;
    D2D1_COLOR_F text_secondary;
    D2D1_COLOR_F text_disabled;
    D2D1_COLOR_F accent;
    D2D1_COLOR_F text_on_accent;
    D2D1_COLOR_F rail;
    D2D1_COLOR_F thumb;
    D2D1_COLOR_F thumb_border;
    D2D1_COLOR_F control_fill;
    D2D1_COLOR_F hover_fill;
    D2D1_COLOR_F pressed_fill;
    D2D1_COLOR_F focus;
    D2D1_COLOR_F card;
};

inline D2D1_COLOR_F UiRGB(uint32_t rgb, float alpha = 1.f)
{
    return D2D1::ColorF(((rgb >> 16) & 0xff) / 255.f, ((rgb >> 8) & 0xff) / 255.f, (rgb & 0xff) / 255.f, alpha);
}

inline D2D1_COLOR_F UiAlpha(D2D1_COLOR_F c, float alpha)
{
    c.a *= alpha;
    return c;
}

inline bool UiContains(const D2D1_RECT_F& r, float x, float y)
{
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

/// Everything needed to draw one frame
struct UiContext
{
    ID2D1RenderTarget* rt = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    IDWriteFactory* dwrite = nullptr;
    IDWriteTextFormat* fmt_name = nullptr;     ///< 14px semibold, leading, trimmed
    IDWriteTextFormat* fmt_caption = nullptr;  ///< 12px, trailing
    IDWriteTextFormat* fmt_value = nullptr;    ///< 14px, trailing
    IDWriteTextFormat* fmt_icon = nullptr;     ///< icon font 16px, centered
    IDWriteTextFormat* fmt_icon_small = nullptr;
    IDWriteTextFormat* fmt_message = nullptr;  ///< 14px, leading, trimmed
    IDWriteTextFormat* fmt_small = nullptr;    ///< 12px, centered
    const UiColors* c = nullptr;
    float scale = 1.f;

    void Color(const D2D1_COLOR_F& color) const { brush->SetColor(&color); }

    void Text(const std::wstring& text, IDWriteTextFormat* fmt, const D2D1_RECT_F& rect, const D2D1_COLOR_F& color) const
    {
        if (!fmt || text.empty())
            return;
        Color(color);
        rt->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt, &rect, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP,
                     DWRITE_MEASURING_MODE_NATURAL);
    }

    float Measure(const std::wstring& text, IDWriteTextFormat* fmt, float max_width = 1000.f) const
    {
        if (!fmt || text.empty() || !dwrite)
            return 0.f;
        IDWriteTextLayout* layout = nullptr;
        if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt, max_width, 100.f, &layout)))
            return 0.f;
        DWRITE_TEXT_METRICS m = {};
        layout->GetMetrics(&m);
        layout->Release();
        return m.widthIncludingTrailingWhitespace;
    }

    void FillRect(const D2D1_RECT_F& r, const D2D1_COLOR_F& color) const
    {
        Color(color);
        rt->FillRectangle(&r, brush);
    }

    void FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& color) const
    {
        Color(color);
        auto rr = D2D1::RoundedRect(r, radius, radius);
        rt->FillRoundedRectangle(&rr, brush);
    }

    void StrokeRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& color, float width = 1.f) const
    {
        Color(color);
        auto rr = D2D1::RoundedRect(r, radius, radius);
        rt->DrawRoundedRectangle(&rr, brush, width, nullptr);
    }

    void FillCircle(float x, float y, float r, const D2D1_COLOR_F& color) const
    {
        Color(color);
        auto e = D2D1::Ellipse(D2D1::Point2F(x, y), r, r);
        rt->FillEllipse(&e, brush);
    }

    void StrokeCircle(float x, float y, float r, const D2D1_COLOR_F& color, float width = 1.f) const
    {
        Color(color);
        auto e = D2D1::Ellipse(D2D1::Point2F(x, y), r, r);
        rt->DrawEllipse(&e, brush, width, nullptr);
    }

    /// Windows 11 slider. fraction in 0-1; fill overrides the accent color for the filled part.
    void Slider(float x0, float x1, float cy, float fraction, bool enabled, float thumb_radius,
                const D2D1_COLOR_F* fill = nullptr) const
    {
        constexpr float outer = 10.f, rail_h = 4.f;
        fraction = std::clamp(fraction, 0.f, 1.f);
        float thumb_x = x0 + (x1 - x0) * fraction;
        auto rail = D2D1::RectF(x0 - outer + 2.f, cy - rail_h / 2, x1 + outer - 2.f, cy + rail_h / 2);
        FillRound(rail, rail_h / 2, enabled ? c->rail : UiAlpha(c->text_disabled, 0.6f));
        if (enabled && thumb_x > rail.left) {
            auto filled = rail;
            filled.right = thumb_x;
            FillRound(filled, rail_h / 2, fill ? *fill : c->accent);
        }
        FillCircle(thumb_x, cy, outer, c->thumb);
        StrokeCircle(thumb_x, cy, outer - 0.5f, c->thumb_border);
        FillCircle(thumb_x, cy, thumb_radius, enabled ? (fill ? *fill : c->accent) : c->text_disabled);
    }

    /// Windows 11 toggle switch; pos animates 0 (off) to 1 (on)
    void Toggle(const D2D1_RECT_F& r, float pos, bool enabled, bool hover, float knob = 12.f) const
    {
        float radius = (r.bottom - r.top) / 2;
        float cy = (r.top + r.bottom) / 2;
        if (pos > 0.001f)
            FillRound(r, radius, UiAlpha(enabled ? c->accent : c->text_disabled, pos));
        if (pos < 0.999f) {
            FillRound(r, radius, UiAlpha(hover && enabled ? c->hover_fill : c->control_fill, 1.f - pos));
            auto b = D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f);
            StrokeRound(b, radius - 0.5f, UiAlpha(enabled ? c->text_secondary : c->text_disabled, 1.f - pos));
        }
        float x0 = r.left + radius, x1 = r.right - radius;
        float kx = x0 + (x1 - x0) * pos;
        D2D1_COLOR_F off = enabled ? c->text_secondary : c->text_disabled;
        D2D1_COLOR_F on = enabled ? c->text_on_accent : c->background;
        D2D1_COLOR_F k = D2D1::ColorF(off.r + (on.r - off.r) * pos, off.g + (on.g - off.g) * pos,
                                      off.b + (on.b - off.b) * pos, off.a + (on.a - off.a) * pos);
        FillCircle(kx, cy, knob / 2, k);
    }

    /// Subtle button background for hover/press states
    void ButtonBack(const D2D1_RECT_F& r, bool hover, bool pressed, float radius = 4.f) const
    {
        if (pressed)
            FillRound(r, radius, c->pressed_fill);
        else if (hover)
            FillRound(r, radius, c->hover_fill);
    }

    void FocusRect(const D2D1_RECT_F& r, float radius) const
    {
        StrokeRound(D2D1::RectF(r.left - 3, r.top - 3, r.right + 3, r.bottom + 3), radius + 3, c->focus, 2.f);
    }
};

#endif // FLYOUTUI_HPP_
