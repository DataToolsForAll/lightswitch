// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef COLORTOOLS_HPP_
#define COLORTOOLS_HPP_

#include "Lang.hpp"
#include "lighting/Lighting.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iterator>

/// The colors and the arithmetic of the color editors (the Lighting page's and the Key colors window's)
namespace color_tools {

inline constexpr uint32_t swatches[] = { 0xFFFFFF, 0xFFB46B, 0xFF0000, 0xFF6A00, 0xFFD000,
                                         0x00E640, 0x00D8FF, 0x0050FF, 0x8A2BE2, 0xFF2D95 };
inline constexpr int num_swatches = int(std::size(swatches));

/* The row under the base colors shows the user's own colors, or one of these palettes.
 * Where a palette is variations of the base colors, a color sits under its base; the others
 * run from one end of their theme to the other. The dark ones are dark on purpose: on LEDs a
 * dark color is a deep, dim one. */
struct Palette
{
    const wchar_t* name; ///< T() where it is shown
    uint32_t colors[lighting::custom_color_count];
};
inline constexpr Palette palettes[] = {
    { TLater(L"Pastel"), { 0xFFF6EC, 0xFFD9B5, 0xFF9C9C, 0xFFB88A, 0xFFE88A, 0x8CF5A8, 0x8CEBFF, 0x8CB0FF, 0xC4A0F5, 0xFF9CCB } }, // lang: a ready-made set of colors; max 24
    { TLater(L"Neon"), { 0xFF0040, 0xFF3800, 0xFF9500, 0xFFF200, 0xB4FF00, 0x00FF6A, 0x00FFE0, 0x00A2FF, 0x9D00FF, 0xFF00D4 } }, // lang: a ready-made set of colors; max 24
    { TLater(L"Gothic"), { 0x3A3540, 0x4A2A14, 0x8A0000, 0x7A2200, 0x4D3B00, 0x122E10, 0x00332B, 0x00174D, 0x33004D, 0x4D0030 } }, // lang: a ready-made set of colors; max 24
    { TLater(L"Sunset"), { 0xFFE2B0, 0xFFC466, 0xFFA033, 0xFF7A1A, 0xFF5226, 0xF22E4A, 0xD11F6E, 0xA61C8C, 0x6E1F9E, 0x3C2291 } }, // lang: a ready-made set of colors; max 24
    { TLater(L"Ocean"), { 0xE6FBFF, 0xA6F0FF, 0x5CE1FF, 0x00CFF5, 0x00A8E6, 0x0080D9, 0x0058C7, 0x0033A6, 0x00C9A7, 0x00EBA0 } }, // lang: a ready-made set of colors; max 24
    { TLater(L"Forest"), { 0xF0FFC2, 0xC8F03C, 0x8FDC1E, 0x4FC414, 0x14A83C, 0x009E6E, 0x007A5C, 0x1F5C3A, 0xB5822E, 0xFFC25C } }, // lang: a ready-made set of colors; max 24
    { TLater(L"Ice"), { 0xFFFFFF, 0xECF7FF, 0xD3EBFF, 0xB5DCFF, 0x94CBFF, 0x70BAFF, 0x85E6FF, 0xB0F2FF, 0xC9CCFF, 0xE2D4FF } }, // lang: a ready-made set of colors; max 24
    // From candlelight (1900 K) to daylight (6500 K)
    { TLater(L"White tones"), { 0xFF8300, 0xFF932C, 0xFFA957, 0xFFB46B, 0xFFC489, 0xFFD1A3, 0xFFDBBA, 0xFFE4CE, 0xFFEFE1, 0xFFF9FD } }, // lang: a ready-made set of colors; max 24
};
inline constexpr int num_palettes = int(std::size(palettes));

inline uint32_t HueColor(float hue)
{
    hue = hue - std::floor(hue);
    float h = hue * 6.f;
    float x = 1.f - std::fabs(std::fmod(h, 2.f) - 1.f);
    float r = 0, g = 0, b = 0;
    switch (static_cast<int>(h) % 6) {
    case 0: r = 1, g = x; break;
    case 1: r = x, g = 1; break;
    case 2: g = 1, b = x; break;
    case 3: g = x, b = 1; break;
    case 4: r = x, b = 1; break;
    default: r = 1, b = x; break;
    }
    return (uint32_t(r * 255) << 16) | (uint32_t(g * 255) << 8) | uint32_t(b * 255);
}

inline float ColorHue(uint32_t rgb)
{
    float r = ((rgb >> 16) & 0xFF) / 255.f, g = ((rgb >> 8) & 0xFF) / 255.f, b = (rgb & 0xFF) / 255.f;
    float mx = std::max({ r, g, b }), mn = std::min({ r, g, b });
    float d = mx - mn;
    if (d <= 0.f)
        return -1.f; // grey: no hue
    float h;
    if (mx == r)
        h = std::fmod((g - b) / d, 6.f);
    else if (mx == g)
        h = (b - r) / d + 2.f;
    else
        h = (r - g) / d + 4.f;
    h /= 6.f;
    return h < 0 ? h + 1.f : h;
}

//---------------------------------------------------------------------------
// A color is a base color mixed with white. The base is one of the swatches, a color the
// user saved, or a point on the color bar; the saturation slider runs from white (0%) to
// the base (100%). Dimming is the brightness slider's job.

inline uint32_t MixWithWhite(uint32_t base, float amount)
{
    uint32_t out = 0;
    for (int shift = 16; shift >= 0; shift -= 8) {
        float b = float((base >> shift) & 0xFF);
        out |= uint32_t(std::lround(std::clamp(255.f + (b - 255.f) * amount, 0.f, 255.f))) << shift;
    }
    return out;
}

/// Is `color` white mixed with `base`? Then how much of the base it has (0..1)
inline bool MixAmount(uint32_t color, uint32_t base, float& amount)
{
    int widest = 0;
    float a = 1.f;
    for (int shift = 16; shift >= 0; shift -= 8) {
        int b = 255 - int((base >> shift) & 0xFF), c = 255 - int((color >> shift) & 0xFF);
        if (b > widest) {
            widest = b;
            a = float(c) / float(b);
        }
    }
    if (widest == 0 || a > 1.004f) // (white is no base to mix; darker than the base is no mix)
        return false;
    a = std::min(a, 1.f);
    uint32_t mix = MixWithWhite(base, a);
    for (int shift = 16; shift >= 0; shift -= 8)
        if (std::abs(int((mix >> shift) & 0xFF) - int((color >> shift) & 0xFF)) > 2)
            return false;
    amount = a;
    return true;
}

/// A color as the base it was mixed from and how much of it there is (0-1)
struct Tint
{
    uint32_t base = 0xFFFFFF;
    float amount = 1.f;
};

/// The base a color most likely comes from, for one nobody remembers the making of
inline Tint FindTint(uint32_t color, const lighting::CustomColors& custom_colors)
{
    // A swatch or a saved color itself: the base, at 100%
    for (uint32_t s : swatches)
        if (s == color)
            return { color, 1.f };
    for (const auto& s : custom_colors)
        if (s && *s == color)
            return { color, 1.f };
    for (const auto& p : palettes)
        for (uint32_t s : p.colors)
            if (s == color)
                return { color, 1.f };
    // A lighter one of them (what a restart leaves of a color made with the slider)
    float amount;
    for (uint32_t s : swatches)
        if (MixAmount(color, s, amount) && amount > 0.02f)
            return { s, amount };
    for (const auto& s : custom_colors)
        if (s && MixAmount(color, *s, amount) && amount > 0.02f)
            return { *s, amount };
    for (const auto& p : palettes)
        for (uint32_t s : p.colors)
            if (MixAmount(color, s, amount) && amount > 0.02f)
                return { s, amount };
    // Anything else: a point on the color bar, as saturated as the color is. (A darker
    // color, which only presets from elsewhere bring, is at full strength once a bar is used.)
    float hue = ColorHue(color);
    if (hue < 0.f)
        return { color, 1.f }; // a grey is its own base
    int mx = std::max({ int(color >> 16) & 0xFF, int(color >> 8) & 0xFF, int(color & 0xFF) });
    int mn = std::min({ int(color >> 16) & 0xFF, int(color >> 8) & 0xFF, int(color & 0xFF) });
    return { HueColor(hue), float(mx - mn) / float(mx) };
}

} // namespace color_tools

#endif // COLORTOOLS_HPP_
