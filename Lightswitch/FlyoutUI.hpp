// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Shared drawing helpers for the flyout (Windows 11 style controls) */

#ifndef FLYOUTUI_HPP_
#define FLYOUTUI_HPP_

#include "WinSdk.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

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
    D2D1_COLOR_F card_border; ///< a card's hairline edge
    D2D1_COLOR_F shadow;      ///< the soft shadow under a slider's thumb
    D2D1_COLOR_F well;        ///< a recessed track: an off toggle, a choice of segments
    D2D1_COLOR_F control_edge; ///< the hairline edge of a button or an off toggle
    D2D1_COLOR_F knob_on;     ///< a toggle's knob while on
    D2D1_COLOR_F knob_off;    ///< ... and while off
    D2D1_COLOR_F toggle_on;   ///< a toggle's track while on (green)
    D2D1_COLOR_F toggle_on_edge; ///< ... its hairline edge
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

/// A text that was drawn shortened, for want of room (see UiContext::Text)
struct UiCutText
{
    D2D1_RECT_F rect; ///< where, in the flyout
    std::wstring text;
};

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
    std::vector<UiCutText>* cut = nullptr; ///< gets the frame's shortened texts: a tooltip says them whole
    float sight_top = -1e9f, sight_bottom = 1e9f; ///< what of a page that scrolls can be seen
    bool InSight(const D2D1_RECT_F& r) const { return r.bottom + 8.f >= sight_top && r.top - 8.f <= sight_bottom; }

    void Color(const D2D1_COLOR_F& color) const { brush->SetColor(&color); }

    /// One line of text. Where the room is too narrow for it (a long name, another language) it
    /// ends in an ellipsis, and goes into `cut`.
    void Text(const std::wstring& text, IDWriteTextFormat* fmt, const D2D1_RECT_F& rect, const D2D1_COLOR_F& color) const
    {
        if (!fmt || text.empty())
            return;
        Color(color);
        // Measured only where it might not fit: hardly a letter is wider than the font is high
        const float width = rect.right - rect.left;
        if (dwrite && float(text.size()) * fmt->GetFontSize() > width && fmt->GetWordWrapping() == DWRITE_WORD_WRAPPING_NO_WRAP
            && TextLine(text, fmt, rect, width))
            return; // (measured and drawn at once: no more work than DrawText, which lays it out too)
        rt->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt, &rect, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP,
                     DWRITE_MEASURING_MODE_NATURAL);
    }

private:
    /// Draws a text, with an ellipsis where it is too wide for `rect`; false: it couldn't, and nothing is drawn
    bool TextLine(const std::wstring& text, IDWriteTextFormat* fmt, const D2D1_RECT_F& rect, float width) const
    {
        // (too narrow for the ellipsis itself: as before, cut off)
        if (width < fmt->GetFontSize())
            return false;
        IDWriteTextLayout* layout = nullptr;
        if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt, width, rect.bottom - rect.top, &layout)))
            return false;
        // (the width of the whole line, whether or not the format shortens it by itself)
        DWRITE_TRIMMING none = { DWRITE_TRIMMING_GRANULARITY_NONE, 0, 0 };
        layout->SetTrimming(&none, nullptr);
        DWRITE_TEXT_METRICS m = {};
        bool over = SUCCEEDED(layout->GetMetrics(&m)) && m.width > width + 0.75f;
        if (over) {
            IDWriteInlineObject* sign = nullptr;
            dwrite->CreateEllipsisTrimmingSign(fmt, &sign);
            DWRITE_TRIMMING trimming = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            layout->SetTrimming(&trimming, sign);
            layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING); // (it fills its place: it starts where that starts)
            if (sign)
                sign->Release();
            if (cut && cut->size() < 200) {
                D2D1_MATRIX_3X2_F at;
                rt->GetTransform(&at);
                cut->push_back({ D2D1::RectF(rect.left + at._31, rect.top + at._32, rect.right + at._31, rect.bottom + at._32), text });
            }
        }
        rt->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        layout->Release();
        return true;
    }

public:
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

    /// One device pixel, in DIPs: the width of a hairline
    float Hair() const { return scale > 0.f ? 1.f / scale : 1.f; }

    /// A card: its fill, and a hairline edge just inside it
    void Card(const D2D1_RECT_F& r, float radius = 8.f) const
    {
        FillRound(r, radius, c->card);
        float h = Hair();
        StrokeRound(D2D1::RectF(r.left + h / 2, r.top + h / 2, r.right - h / 2, r.bottom - h / 2), radius - h / 2,
                    c->card_border, h);
    }

    /// A line across `r` one device pixel thick, on whole pixels (a 1 DIP line at 150% blurs)
    void Hairline(const D2D1_RECT_F& r, const D2D1_COLOR_F& color) const
    {
        float top = std::floor(r.top * scale) / (scale > 0.f ? scale : 1.f);
        FillRect(D2D1::RectF(r.left, top, r.right, top + Hair()), color);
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

    /// A slider's thumb: an accent dot (radius `inner`) in a slim ring, lifted by a soft shadow
    void SliderThumb(float x, float cy, float inner, bool enabled, const D2D1_COLOR_F* fill = nullptr) const
    {
        float ring = inner + 2.5f;
        FillCircle(x, cy + 1.f, ring + 1.f, UiAlpha(c->shadow, 0.5f));
        FillCircle(x, cy + 0.5f, ring + 0.5f, c->shadow);
        FillCircle(x, cy, ring, c->thumb);
        StrokeCircle(x, cy, ring - Hair() / 2, c->thumb_border, Hair());
        FillCircle(x, cy, inner, enabled ? (fill ? *fill : c->accent) : c->text_disabled);
    }

    /// A slider. fraction in 0-1; fill overrides the accent color for the filled part.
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
        SliderThumb(thumb_x, cy, thumb_radius, enabled, fill);
    }

    /**
     * A toggle switch, drawn as a small hardware switch; pos animates 0 (off) to 1 (on). Off: a
     * recessed pill with a hairline edge and a grey knob at the left. On: the pill in green with
     * a white knob at the right. The knob nearly fills the track's height and sits raised on a
     * soft shadow. `knob` above 12 grows it a little (under the mouse); `stretch` widens it while
     * pressed.
     */
    void Toggle(const D2D1_RECT_F& r, float pos, bool enabled, bool hover, float knob = 12.f, float stretch = 0.f) const
    {
        float h = r.bottom - r.top;
        float radius = h / 2;
        float cy = (r.top + r.bottom) / 2;
        float hh = Hair();
        auto edge = D2D1::RectF(r.left + hh / 2, r.top + hh / 2, r.right - hh / 2, r.bottom - hh / 2);
        if (pos < 0.999f) {
            FillRound(r, radius, UiAlpha(c->well, 1.f - pos));
            if (hover && enabled)
                FillRound(r, radius, UiAlpha(c->hover_fill, 1.f - pos));
            StrokeRound(edge, radius - hh / 2, UiAlpha(c->control_edge, (enabled ? 1.f : 0.5f) * (1.f - pos)), hh);
        }
        if (pos > 0.001f) {
            D2D1_COLOR_F on = enabled ? c->toggle_on : c->text_disabled;
            FillRound(r, radius, UiAlpha(on, pos));
            if (hover && enabled)
                FillRound(r, radius, UiAlpha(c->hover_fill, pos));
            StrokeRound(edge, radius - hh / 2, UiAlpha(c->toggle_on_edge, pos), hh);
        }
        float d = h - 6.f + std::clamp(knob - 12.f, 0.f, 2.f) * 0.5f;
        float inset = (h - d) / 2;
        float x0 = r.left + inset + d / 2, x1 = r.right - inset - d / 2;
        float kx = x0 + (x1 - x0) * pos;
        D2D1_COLOR_F off = enabled ? c->knob_off : c->text_disabled;
        D2D1_COLOR_F on = enabled ? c->knob_on : c->background;
        D2D1_COLOR_F k = D2D1::ColorF(off.r + (on.r - off.r) * pos, off.g + (on.g - off.g) * pos,
                                      off.b + (on.b - off.b) * pos, off.a + (on.a - off.a) * pos);
        auto kr = D2D1::RectF(kx - d / 2 - stretch * (1 - pos), cy - d / 2, kx + d / 2 + stretch * pos, cy + d / 2);
        if (enabled)
            FillRound(D2D1::RectF(kr.left, kr.top + 1.f, kr.right, kr.bottom + 1.f), d / 2, c->shadow);
        FillRound(kr, d / 2, k);
    }

    /// A recessed track that holds a choice of segments (tabs, effects)
    void Well(const D2D1_RECT_F& r, float radius = 7.f) const
    {
        FillRound(r, radius, c->well);
        float h = Hair();
        StrokeRound(D2D1::RectF(r.left + h / 2, r.top + h / 2, r.right - h / 2, r.bottom - h / 2), radius - h / 2,
                    c->card_border, h);
    }

    /// One segment of a Well: the chosen one raised (the page's control color, a hairline edge,
    /// a faint shadow), another highlighted under the mouse
    void Segment(const D2D1_RECT_F& r, bool selected, bool hover, float radius = 5.f) const
    {
        if (selected) {
            FillRound(D2D1::RectF(r.left, r.top + 0.5f, r.right, r.bottom + 0.5f), radius, UiAlpha(c->shadow, 0.6f));
            FillRound(r, radius, c->thumb);
            float h = Hair();
            StrokeRound(D2D1::RectF(r.left + h / 2, r.top + h / 2, r.right - h / 2, r.bottom - h / 2), radius - h / 2,
                        c->card_border, h);
        } else if (hover) {
            FillRound(r, radius, c->hover_fill);
        }
    }

    /// A push button's face: a faint fill with a hairline edge
    void Button(const D2D1_RECT_F& r, bool hover, bool pressed, bool enabled = true, float radius = 6.f) const
    {
        D2D1_COLOR_F fill = !enabled ? UiAlpha(c->control_fill, 0.5f)
            : pressed                ? c->pressed_fill
            : hover                  ? c->hover_fill
                                     : c->control_fill;
        FillRound(r, radius, fill);
        float h = Hair();
        StrokeRound(D2D1::RectF(r.left + h / 2, r.top + h / 2, r.right - h / 2, r.bottom - h / 2), radius - h / 2,
                    enabled ? c->control_edge : UiAlpha(c->control_edge, 0.5f), h);
    }

    /// Subtle button background for hover/press states
    void ButtonBack(const D2D1_RECT_F& r, bool hover, bool pressed, float radius = 6.f) const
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
