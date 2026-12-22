// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "LightingPanel.hpp"
#include "Lang.hpp"
#include "lighting/SwitchOn.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

using lighting::DeviceView;
using lighting::Effect;
using lighting::Group;
using lighting::Look;
using lighting::ZoneView;

static constexpr float pad_x = 16.f;
static constexpr float thumb_outer = 10.f;
static constexpr float toggle_w = 40.f, toggle_h = 20.f;

static constexpr uint32_t swatches[] = { 0xFFFFFF, 0xFFB46B, 0xFF0000, 0xFF6A00, 0xFFD000,
                                         0x00E640, 0x00D8FF, 0x0050FF, 0x8A2BE2, 0xFF2D95 };
static constexpr int num_swatches = sizeof(swatches) / sizeof(swatches[0]);

/* The row under the base colors shows the user's own colors, or one of these palettes.
 * Where a palette is variations of the base colors, a color sits under its base; the others
 * run from one end of their theme to the other. The dark ones are dark on purpose: on LEDs a
 * dark color is a deep, dim one. */
struct Palette
{
    const wchar_t* name;
    uint32_t colors[lighting::custom_color_count];
};
static constexpr Palette palettes[] = {
    { L"Pastel", { 0xFFF6EC, 0xFFD9B5, 0xFF9C9C, 0xFFB88A, 0xFFE88A, 0x8CF5A8, 0x8CEBFF, 0x8CB0FF, 0xC4A0F5, 0xFF9CCB } },
    { L"Neon", { 0xFF0040, 0xFF3800, 0xFF9500, 0xFFF200, 0xB4FF00, 0x00FF6A, 0x00FFE0, 0x00A2FF, 0x9D00FF, 0xFF00D4 } },
    { L"Gothic", { 0x3A3540, 0x4A2A14, 0x8A0000, 0x7A2200, 0x4D3B00, 0x122E10, 0x00332B, 0x00174D, 0x33004D, 0x4D0030 } },
    { L"Sunset", { 0xFFE2B0, 0xFFC466, 0xFFA033, 0xFF7A1A, 0xFF5226, 0xF22E4A, 0xD11F6E, 0xA61C8C, 0x6E1F9E, 0x3C2291 } },
    { L"Ocean", { 0xE6FBFF, 0xA6F0FF, 0x5CE1FF, 0x00CFF5, 0x00A8E6, 0x0080D9, 0x0058C7, 0x0033A6, 0x00C9A7, 0x00EBA0 } },
    { L"Forest", { 0xF0FFC2, 0xC8F03C, 0x8FDC1E, 0x4FC414, 0x14A83C, 0x009E6E, 0x007A5C, 0x1F5C3A, 0xB5822E, 0xFFC25C } },
    { L"Ice", { 0xFFFFFF, 0xECF7FF, 0xD3EBFF, 0xB5DCFF, 0x94CBFF, 0x70BAFF, 0x85E6FF, 0xB0F2FF, 0xC9CCFF, 0xE2D4FF } },
    // From candlelight (1900 K) to daylight (6500 K)
    { L"White tones", { 0xFF8300, 0xFF932C, 0xFFA957, 0xFFB46B, 0xFFC489, 0xFFD1A3, 0xFFDBBA, 0xFFE4CE, 0xFFEFE1, 0xFFF9FD } },
};
static constexpr int num_palettes = int(std::size(palettes));
static constexpr int num_effects = int(std::size(lighting::effect_order));
static constexpr int effects_per_row = 3;

static constexpr wchar_t glyph_chevron_right[] = L"";
static constexpr wchar_t glyph_chevron_down[] = L"";
static constexpr wchar_t glyph_chevron_left[] = L"";
static constexpr wchar_t glyph_brightness[] = L"";
static constexpr wchar_t glyph_lightbulb[] = L"";
static constexpr wchar_t glyph_warning[] = L"";
static constexpr wchar_t glyph_more[] = L"\uE712";
static constexpr wchar_t glyph_info[] = L"";

static uint32_t HueColor(float hue)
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

static float ColorHue(uint32_t rgb)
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

static uint32_t MixWithWhite(uint32_t base, float amount)
{
    uint32_t out = 0;
    for (int shift = 16; shift >= 0; shift -= 8) {
        float b = float((base >> shift) & 0xFF);
        out |= uint32_t(std::lround(std::clamp(255.f + (b - 255.f) * amount, 0.f, 255.f))) << shift;
    }
    return out;
}

/// Is `color` white mixed with `base`? Then how much of the base it has (0..1)
static bool MixAmount(uint32_t color, uint32_t base, float& amount)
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

/// The effects that show the look's color (the others run through every color or follow the display)
static bool UsesColor(Effect e)
{
    return e != Effect::ColorCycle && e != Effect::Rainbow && e != Effect::Screen;
}

/// The effects with a speed slider (Screen follows the display: no speed of its own)
static bool HasSpeed(Effect e)
{
    return lighting::IsAnimated(e) && e != Effect::Screen;
}

static std::string EditorId(int scope, int group, const std::string& key)
{
    return std::to_string(scope) + "|" + std::to_string(group) + "|" + key;
}

static int EffectIndex(Effect e)
{
    for (int i = 0; i < num_effects; i++)
        if (lighting::effect_order[i] == e)
            return i;
    return 0;
}

LightingPanel::LightingPanel(lighting::Engine& engine, Callbacks callbacks)
    : engine(engine), callbacks(std::move(callbacks))
{
    // A text format of its own, so notices can be wrapped and measured while laying out
    if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&dwrite)))) {
        const wchar_t* family = L"Segoe UI";
        IDWriteFontCollection* fonts = nullptr;
        if (SUCCEEDED(dwrite->GetSystemFontCollection(&fonts, FALSE)) && fonts) {
            UINT32 index = 0;
            BOOL exists = FALSE;
            fonts->FindFamilyName(L"Segoe UI Variable Text", &index, &exists);
            if (exists)
                family = L"Segoe UI Variable Text";
            fonts->Release();
        }
        if (SUCCEEDED(dwrite->CreateTextFormat(family, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                               DWRITE_FONT_STRETCH_NORMAL, 12.f, L"", &fmt_wrap))) {
            fmt_wrap->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            fmt_wrap->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            fmt_wrap->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        }
    }
    Refresh();
}

LightingPanel::~LightingPanel()
{
    if (fmt_wrap)
        fmt_wrap->Release();
    if (dwrite)
        dwrite->Release();
}

void LightingPanel::Refresh()
{
    status = engine.GetStatus();
    // The master switch from the engine's own flag: the status follows a moment after a
    // change, and this switch and the one in the flyout's bottom bar must never differ
    status.master = engine.GetMaster();
    main_look = engine.GetLook();
    for (int g = 0; g < lighting::GroupCount; g++)
        group_looks[g] = engine.GetGroupLook(Group(g));
    backlight = engine.GetScreenBacklight();
    custom_colors = engine.GetCustomColors();
    palette = std::clamp(engine.GetColorPalette(), 0, num_palettes);
    heat_source = engine.GetHeatSource();
    heat_range = engine.GetHeatRange();
}

void LightingPanel::OnStatusChanged()
{
    Refresh();
    Changed(true);
}

void LightingPanel::ExpandAll(bool on)
{
    expanded.fill(on);
    Changed(true);
}

void LightingPanel::Changed(bool relayout)
{
    if (relayout && callbacks.relayout)
        callbacks.relayout();
    else if (callbacks.invalidate)
        callbacks.invalidate();
}

const DeviceView* LightingPanel::FindDevice(const std::string& key) const
{
    for (const auto& d : status.devices)
        if (d.key == key)
            return &d;
    return nullptr;
}

const ZoneView* LightingPanel::FindZone(const std::string& key) const
{
    for (const auto& d : status.devices)
        for (const auto& z : d.zones)
            if (z.key == key)
                return &z;
    return nullptr;
}

Look LightingPanel::LookOf(Scope scope, Group group, const std::string& key) const
{
    switch (scope) {
    case Scope::Group:
        return group_looks[int(group)] ? *group_looks[int(group)] : main_look;
    case Scope::Zone:
        if (const auto* z = FindZone(key)) {
            if (z->look)
                return *z->look;
            return group_looks[int(z->group)] ? *group_looks[int(z->group)] : main_look;
        }
        return main_look;
    default:
        return main_look;
    }
}

void LightingPanel::ApplyLook(Scope scope, Group group, const std::string& key, const Look& look)
{
    Look before = LookOf(scope, group, key);
    bool relayout = HasSpeed(before.effect) != HasSpeed(look.effect)
        || lighting::UsesTwoColors(before.effect) != lighting::UsesTwoColors(look.effect)
        || (before.effect == Effect::Heat) != (look.effect == Effect::Heat)
        || (status.screen_colors_failed && (before.effect == Effect::Screen) != (look.effect == Effect::Screen))
        || lighting::IsMusic(before.effect) != lighting::IsMusic(look.effect);
    switch (scope) {
    case Scope::Group:
        relayout |= !group_looks[int(group)].has_value();
        group_looks[int(group)] = look;
        engine.SetGroupLook(group, look);
        break;
    case Scope::Zone:
        for (auto& d : status.devices)
            for (auto& z : d.zones)
                if (z.key == key) {
                    relayout |= !z.look.has_value();
                    z.look = look;
                }
        engine.SetZoneLook(key, look);
        break;
    default:
        main_look = look;
        engine.SetLook(look);
        for (int g = 0; g < lighting::GroupCount; g++) {
            auto updated = engine.GetGroupLook(Group(g));
            if (updated != group_looks[g]) {
                relayout |= group_looks[g].has_value() != updated.has_value() && editor_scope == Scope::Group
                    && editor_group == Group(g);
                group_looks[g] = updated;
            }
        }
        break;
    }
    Changed(relayout);
}

//---------------------------------------------------------------------------
// Layout

float LightingPanel::NoticeHeight(const std::wstring& text, float w)
{
    if (!dwrite || !fmt_wrap)
        return 18.f * (1.f + float(text.size()) * 6.f / std::max(60.f, w));
    IDWriteTextLayout* layout = nullptr;
    float h = 18.f;
    if (SUCCEEDED(dwrite->CreateTextLayout(text.c_str(), UINT32(text.size()), fmt_wrap, w, 1000.f, &layout))) {
        DWRITE_TEXT_METRICS m = {};
        layout->GetMetrics(&m);
        h = m.height;
        layout->Release();
    }
    return h;
}

void LightingPanel::AddNotice(float& y, const std::wstring& text, bool warning, Action action, const std::wstring& button)
{
    float right = width - pad_x;
    float text_left = pad_x + 24.f;
    float h = NoticeHeight(text, right - text_left);
    Element icon { Kind::Icon, D2D1::RectF(pad_x, y, pad_x + 18.f, y + 18.f) };
    icon.text = warning ? glyph_warning : glyph_info;
    icon.secondary = !warning;
    elements.push_back(icon);
    Element e { Kind::Notice, D2D1::RectF(text_left, y, right, y + h) };
    e.text = text;
    e.secondary = !warning;
    elements.push_back(e);
    y += h + 6.f;
    if (action != Action::None && !button.empty()) {
        float bw = std::min(right - text_left, 22.f + 7.f * float(button.size()));
        Element b { Kind::Button, D2D1::RectF(text_left, y, text_left + bw, y + 28.f) };
        b.text = button;
        b.action = action;
        b.interactive = true;
        elements.push_back(b);
        y += 28.f + 6.f;
    }
    y += 4.f;
}

void LightingPanel::AddEditor(float& y, Scope scope, Group group, const std::string& key, float left, float right,
                              bool with_brightness)
{
    Look look = LookOf(scope, group, key);
    // Some effects have two colors: which of them the swatches and bars below work on
    if (lighting::UsesTwoColors(look.effect)) {
        float half = (right - left) / 2;
        for (int i = 0; i < 2; i++) {
            Element e { Kind::ColorPick, D2D1::RectF(left + i * half, y, left + (i + 1) * half, y + 28.f), scope, group, key };
            e.index = i;
            e.text = i == 0 ? L"First color" : L"Second color";
            e.interactive = true;
            elements.push_back(e);
        }
        y += 28.f + 10.f;
    }
    // Swatches
    float sw_size = 22.f;
    float gap = ((right - left) - num_swatches * sw_size) / (num_swatches - 1);
    for (int i = 0; i < num_swatches; i++) {
        Element e { Kind::Swatch, D2D1::RectF(left + i * (sw_size + gap), y, left + i * (sw_size + gap) + sw_size, y + sw_size), scope,
                    group, key };
        e.index = i;
        e.interactive = true;
        elements.push_back(e);
    }
    /* The row under them, the same in every editor: the user's own colors, or one of the
     * ready-made palettes. Its name says which, and the arrows go to the next. */
    y += sw_size + 4.f;
    {
        float line = 20.f, cy = y + line / 2;
        Element name { Kind::PaletteName, D2D1::RectF(left, y, right - 52.f, y + line), scope, group, key };
        name.text = palette == 0 ? L"My colors" : palettes[palette - 1].name;
        name.interactive = true;
        elements.push_back(name);
        Element prev { Kind::PalettePrev, D2D1::RectF(right - 48.f, cy - 10.f, right - 24.f, cy + 10.f), scope, group, key };
        prev.interactive = true;
        elements.push_back(prev);
        Element next { Kind::PaletteNext, D2D1::RectF(right - 24.f, cy - 10.f, right, cy + 10.f), scope, group, key };
        next.interactive = true;
        elements.push_back(next);
        y += line + 4.f;
    }
    for (int i = 0; i < lighting::custom_color_count; i++) {
        Element e { palette == 0 ? Kind::CustomSlot : Kind::PaletteColor,
                    D2D1::RectF(left + i * (sw_size + gap), y, left + i * (sw_size + gap) + sw_size, y + sw_size), scope, group, key };
        e.index = i;
        e.interactive = true;
        elements.push_back(e);
    }
    y += sw_size + 10.f;

    // Custom hue
    Element hue { Kind::Hue, D2D1::RectF(left + thumb_outer, y, right - thumb_outer, y + 14.f), scope, group, key };
    hue.interactive = true;
    elements.push_back(hue);
    y += 14.f + 8.f;

    // From white to the full color
    Element saturation { Kind::Saturation, D2D1::RectF(left + thumb_outer, y, right - thumb_outer, y + 14.f), scope, group, key };
    saturation.interactive = true;
    elements.push_back(saturation);
    y += 14.f + 12.f;

    // Effects, three to a row: Static, Breathing, Color cycle / Rainbow, Gradient, Heat / Screen, Beat, Spectrum
    float chip_w = (right - left) / effects_per_row;
    for (int i = 0; i < num_effects; i++) {
        float cx = left + (i % effects_per_row) * chip_w, cy = y + (i / effects_per_row) * 28.f;
        Element e { Kind::Effect, D2D1::RectF(cx, cy, cx + chip_w, cy + 28.f), scope, group, key };
        e.index = i;
        e.text = lighting::EffectShortName(lighting::effect_order[i]);
        e.interactive = true;
        elements.push_back(e);
    }
    y += 28.f * ((num_effects + effects_per_row - 1) / effects_per_row) + 4.f;
    if (look.effect == Effect::Heat) {
        // What Heat follows (two chips, as the effects), then the range and the reading now
        float source_w = (right - left) / 2;
        const wchar_t* source_names[] = { L"GPU", L"CPU" };
        for (int i = 0; i < 2; i++) {
            Element e { Kind::HeatSource, D2D1::RectF(left + source_w * i, y, left + source_w * (i + 1), y + 28.f), scope, group, key };
            e.index = i;
            e.text = source_names[i];
            e.interactive = true;
            elements.push_back(e);
        }
        y += 28.f + 4.f;
        // The two temperatures, each a slider with its value
        auto heat_row = [&](Field field, const wchar_t* label) {
            elements.push_back({ Kind::Caption, D2D1::RectF(left, y, left + 96.f, y + 32.f), scope, group, key, field, 0, Action::None,
                                 label });
            Element s { Kind::Slider, D2D1::RectF(left + 100.f + thumb_outer, y, right - 52.f - thumb_outer, y + 32.f), scope, group,
                        key, field };
            s.interactive = true;
            elements.push_back(s);
            elements.push_back({ Kind::Value, D2D1::RectF(right - 48.f, y, right, y + 32.f), scope, group, key, field });
            y += 32.f;
        };
        heat_row(Field::HeatCool, L"First color at");
        heat_row(Field::HeatHot, L"Second color at");
        const wchar_t* what = heat_source == lighting::HeatSource::Cpu ? L"CPU" : L"GPU";
        std::wstring text = status.heat_celsius >= 0 ? std::wstring(what) + L" now: " + std::to_wstring(status.heat_celsius) + L" °C"
            : status.heat_celsius == lighting::heat_not_read ? std::wstring(what) + L" now: –" // (its first reading, or the lights with it are off)
            : heat_source == lighting::HeatSource::Cpu
                ? std::wstring(L"No CPU temperature available. It needs the sensor helper, MSI Afterburner or LibreHardwareMonitor.")
                : std::wstring(L"No GPU temperature available.");
        float h = NoticeHeight(text, right - left);
        Element note { Kind::Notice, D2D1::RectF(left, y + 2.f, right, y + 2.f + h), scope, group, key };
        note.text = text;
        note.secondary = true;
        elements.push_back(note);
        y += h + 8.f;
    }

    // Screen with no picture to follow: said, since the lights show one plain color then
    if (look.effect == Effect::Screen && status.screen_colors_failed) {
        const std::wstring text = L"Windows gives no picture of the main display now, so the lights show this look's color. It is tried again every "
                                  L"two seconds.";
        float h = NoticeHeight(text, right - left);
        Element note { Kind::Notice, D2D1::RectF(left, y + 2.f, right, y + 2.f + h), scope, group, key };
        note.text = text;
        note.secondary = true;
        elements.push_back(note);
        y += h + 8.f;
    }

    // The same for Beat and Spectrum
    if (lighting::IsMusic(look.effect) && status.no_sound_to_follow) {
        const std::wstring text = T(L"There is no sound to follow now, so the lights show the first color. A program may have the "
                                    L"sound output for itself, or no output is connected.");
        float h = NoticeHeight(text, right - left);
        Element note { Kind::Notice, D2D1::RectF(left, y + 2.f, right, y + 2.f + h), scope, group, key };
        note.text = text;
        note.secondary = true;
        elements.push_back(note);
        y += h + 8.f;
    }

    const float label_w = lighting::IsMusic(look.effect) ? 66.f : 50.f; // ("Reaction" is longer than "Speed")
    auto slider_row = [&](Field field, const wchar_t* label, const wchar_t* icon) {
        if (icon)
            elements.push_back({ Kind::Icon, D2D1::RectF(left, y, left + 20.f, y + 32.f), scope, group, key, field, 0, Action::None, icon });
        else
            elements.push_back({ Kind::Caption, D2D1::RectF(left, y, left + label_w, y + 32.f), scope, group, key, field, 0, Action::None,
                                 label });
        float sl = left + (icon ? 30.f : label_w + 6.f) + thumb_outer;
        Element s { Kind::Slider, D2D1::RectF(sl, y, right - 40.f - thumb_outer, y + 32.f), scope, group, key, field };
        s.interactive = true;
        elements.push_back(s);
        if (field == Field::Brightness)
            elements.push_back({ Kind::Value, D2D1::RectF(right - 36.f, y, right, y + 32.f), scope, group, key, field });
        y += 32.f;
    };
    if (with_brightness)
        slider_row(Field::Brightness, L"Brightness", glyph_brightness);
    // (Screen follows the display: no speed of its own)
    if (HasSpeed(look.effect))
        slider_row(Field::Speed, lighting::IsMusic(look.effect) ? T(L"Reaction") : L"Speed", nullptr);

    // Back to the parent's look
    bool own = scope == Scope::Group ? group_looks[int(group)].has_value()
        : scope == Scope::Zone       ? (FindZone(key) && FindZone(key)->look.has_value())
                                     : false;
    if (own) {
        Element link { Kind::Link, D2D1::RectF(left, y, right, y + 22.f), scope, group, key };
        link.action = Action::UseParent;
        link.text = scope == Scope::Group ? L"Use the main colors" : L"Use the group's colors";
        link.interactive = true;
        elements.push_back(link);
        y += 26.f;
    }
    y += 4.f;
}

/// What a zone's "more" button offers: bit 0 identify (it has to be lit), bit 1 the number of
/// LEDs (an addressable header), bit 2 split into parts (a chain of LEDs, or a part of one)
static unsigned ZoneActions(const DeviceView& d, const ZoneView& z)
{
    return (d.can_identify && z.driven ? 1u : 0u) | (z.resizable ? 2u : 0u) | (z.splittable || !z.whole.empty() ? 4u : 0u);
}

void LightingPanel::AddGroup(float& y, Group g)
{
    float right = width - pad_x;
    struct Member
    {
        const DeviceView* device;
        std::vector<const ZoneView*> zones;
    };
    std::vector<Member> members;
    int on = 0;
    bool any_supported = false;
    for (const auto& d : status.devices) {
        Member m { &d, {} };
        for (const auto& z : d.zones)
            if (z.group == g)
                m.zones.push_back(&z);
        // (a device with no zone known yet, like a dongle before it is opened, under its own group)
        if (m.zones.empty() && !(d.zones.empty() && d.group == g))
            continue;
        bool lit = d.on && (m.zones.empty() || std::any_of(m.zones.begin(), m.zones.end(), [](const ZoneView* z) { return z->on; }));
        on += lit ? 1 : 0;
        any_supported |= d.supported;
        members.push_back(std::move(m));
    }
    if (members.empty())
        return;

    // Header: chevron, name, caption, color swatch, switch
    float top = y, row = 40.f, cy = top + row / 2;
    Element chev { Kind::Chevron, D2D1::RectF(pad_x - 4.f, cy - 12.f, pad_x + 20.f, cy + 12.f), Scope::Group, g };
    chev.interactive = true;
    chev.on = expanded[int(g)];
    elements.push_back(chev);
    float name_left = pad_x + 24.f;
    float tog_left = right - toggle_w;
    float dot_left = tog_left - 36.f;
    Element name { Kind::Name, D2D1::RectF(name_left, top + 2.f, dot_left - 4.f, top + 22.f), Scope::Group, g };
    name.text = lighting::GroupName(g);
    elements.push_back(name);
    wchar_t caption[96];
    size_t n = members.size();
    if (on == 0)
        swprintf(caption, 96, L"%zu device%s · not controlled", n, n == 1 ? L"" : L"s");
    else if (size_t(on) == n)
        swprintf(caption, 96, L"%zu device%s · %s", n, n == 1 ? L"" : L"s", status.master ? L"on" : L"on (lighting off)");
    else
        swprintf(caption, 96, L"%zu devices · %d on", n, on);
    Element cap { Kind::Caption, D2D1::RectF(name_left, top + 21.f, dot_left - 4.f, top + 37.f), Scope::Group, g };
    cap.text = caption;
    cap.secondary = true;
    elements.push_back(cap);
    Element dot { Kind::ColorDot, D2D1::RectF(dot_left, cy - 14.f, dot_left + 28.f, cy + 14.f), Scope::Group, g };
    dot.interactive = true;
    dot.on = editor_scope == Scope::Group && editor_group == g;
    elements.push_back(dot);
    Element tog { Kind::Toggle, D2D1::RectF(tog_left, cy - toggle_h / 2, right, cy + toggle_h / 2), Scope::Group, g };
    tog.on = on > 0;
    tog.enabled = any_supported;
    tog.interactive = true;
    elements.push_back(tog);
    y += row;

    if (editor_scope == Scope::Group && editor_group == g) {
        y += 4.f;
        AddEditor(y, Scope::Group, g, {}, pad_x + 24.f, right, true);
    }
    if (!expanded[int(g)])
        return;

    for (const auto& m : members) {
        const DeviceView& d = *m.device;
        bool single = d.zones.size() == 1 && !m.zones.empty() && !m.zones[0]->backlight;
        // The second line: why it isn't driven, or what it is
        std::wstring line = d.state;
        if (line.empty() && single) {
            const ZoneView& z = *m.zones[0];
            if (z.leds)
                line = std::to_wstring(z.leds) + (z.leds == 1 ? L" LED" : L" LEDs") + (z.layout.empty() ? L"" : L" · " + z.layout);
            else if (z.resizable)
                line = L"Set its LED count with the … button";
        }
        if (line.empty() && !single && !m.zones.empty())
            line = std::to_wstring(m.zones.size()) + (m.zones.size() == 1 ? L" zone" : L" zones");
        if (!d.vendor_app.empty() && d.state.empty())
            line += L" · " + d.vendor_app + L" is running";
        float left = pad_x + 24.f;
        float drow = 42.f;
        float dcy = y + drow / 2;
        float dtog_left = right - toggle_w;
        float ddot_left = dtog_left - 34.f;
        unsigned dacts = single ? ZoneActions(d, *m.zones[0]) : 0;
        float dtext_right = (single ? ddot_left : dtog_left) - 6.f - (dacts ? 28.f : 0.f);
        if (dacts) {
            Element mo { Kind::More, D2D1::RectF(ddot_left - 30.f, dcy - 12.f, ddot_left - 6.f, dcy + 12.f), Scope::Zone, g, m.zones[0]->key };
            mo.index = int(dacts);
            mo.interactive = true;
            elements.push_back(mo);
        }
        Element dn { Kind::Name, D2D1::RectF(left, y + 3.f, dtext_right, y + 22.f), Scope::Device, g, d.key };
        dn.text = d.name;
        dn.enabled = d.supported;
        elements.push_back(dn);
        Element dc { Kind::Caption, D2D1::RectF(left, y + 22.f, dtext_right, y + 38.f), Scope::Device, g, d.key };
        dc.text = line;
        dc.secondary = true;
        elements.push_back(dc);
        if (single && d.direct && d.supported) {
            Element zd { Kind::ColorDot, D2D1::RectF(ddot_left, dcy - 13.f, ddot_left + 26.f, dcy + 13.f), Scope::Zone, g, m.zones[0]->key };
            zd.interactive = true;
            zd.on = editor_scope == Scope::Zone && editor_key == m.zones[0]->key;
            elements.push_back(zd);
        }
        Element dt { Kind::Toggle, D2D1::RectF(dtog_left, dcy - toggle_h / 2, right, dcy + toggle_h / 2), Scope::Device, g, d.key };
        dt.on = d.on;
        dt.enabled = d.supported;
        dt.interactive = d.supported;
        elements.push_back(dt);
        y += drow;
        if (single && editor_scope == Scope::Zone && editor_key == m.zones[0]->key) {
            y += 2.f;
            AddEditor(y, Scope::Zone, g, m.zones[0]->key, left, right, true);
        }
        // A device without direct control: its own modes
        if (!d.direct && !d.modes.empty()) {
            int mode = std::clamp(d.mode, 0, int(d.modes.size()) - 1);
            float mrow = 30.f, mcy = y + mrow / 2;
            elements.push_back({ Kind::Caption, D2D1::RectF(left, y, left + 84.f, y + mrow), Scope::Device, g, d.key, Field::None, 0,
                                 Action::None, L"Built-in mode", true, false, false, true });
            Element prev { Kind::ModePrev, D2D1::RectF(left + 90.f, mcy - 12.f, left + 114.f, mcy + 12.f), Scope::Device, g, d.key };
            prev.interactive = true;
            elements.push_back(prev);
            Element mn { Kind::ModeName, D2D1::RectF(left + 116.f, y, right - 30.f, y + mrow), Scope::Device, g, d.key };
            mn.text = d.modes[mode];
            mn.interactive = true;
            elements.push_back(mn);
            Element next { Kind::ModeNext, D2D1::RectF(right - 26.f, mcy - 12.f, right - 2.f, mcy + 12.f), Scope::Device, g, d.key };
            next.interactive = true;
            elements.push_back(next);
            y += mrow;
        }
        if (single)
            continue;
        for (const ZoneView* zp : m.zones) {
            const ZoneView& z = *zp;
            float zleft = left + 16.f;
            float zrow = 30.f, zcy = y + zrow / 2;
            float ztog_left = right - toggle_w;
            float zdot_left = ztog_left - 32.f;
            std::wstring zcap = z.leds ? std::to_wstring(z.leds) : (z.backlight ? L"" : L"—");
            float cap_w = z.backlight ? 0.f : 44.f;
            unsigned zacts = ZoneActions(d, z);
            float zmore_left = zdot_left - cap_w - 4.f - 24.f;
            if (zacts) {
                Element mo { Kind::More, D2D1::RectF(zmore_left, zcy - 12.f, zmore_left + 24.f, zcy + 12.f), Scope::Zone, g, z.key };
                mo.index = int(zacts);
                mo.interactive = true;
                elements.push_back(mo);
            }
            Element zn { Kind::Name, D2D1::RectF(zleft, y, (zacts ? zmore_left : zdot_left - cap_w) - 4.f, y + zrow), Scope::Zone, g, z.key };
            zn.text = z.name;
            zn.secondary = true; // zones in the lighter weight
            elements.push_back(zn);
            if (cap_w > 0.f) {
                Element zc { Kind::Caption, D2D1::RectF(zdot_left - cap_w - 2.f, y, zdot_left - 4.f, y + zrow), Scope::Zone, g, z.key };
                zc.text = zcap;
                zc.secondary = true;
                elements.push_back(zc);
            }
            if (!z.backlight && d.direct && d.supported) {
                Element zd { Kind::ColorDot, D2D1::RectF(zdot_left, zcy - 12.f, zdot_left + 24.f, zcy + 12.f), Scope::Zone, g, z.key };
                zd.interactive = true;
                zd.on = editor_scope == Scope::Zone && editor_key == z.key;
                elements.push_back(zd);
            }
            Element zt { Kind::Toggle, D2D1::RectF(ztog_left, zcy - toggle_h / 2, right, zcy + toggle_h / 2), Scope::Zone, g, z.key };
            zt.on = z.on;
            zt.enabled = d.supported;
            zt.interactive = d.supported;
            elements.push_back(zt);
            y += zrow;
            if (editor_scope == Scope::Zone && editor_key == z.key) {
                y += 2.f;
                AddEditor(y, Scope::Zone, g, z.key, zleft, right, true);
            }
        }
        y += 4.f;
    }
}

float LightingPanel::Layout(float new_width)
{
    width = new_width;
    bool had_drag = drag >= 0 && drag < static_cast<int>(elements.size());
    Element dragged = had_drag ? elements[drag] : Element { Kind::Slider, {} };
    // (and what is held down: a status change meanwhile must not drop the click)
    bool had_press = pressed >= 0 && pressed < static_cast<int>(elements.size());
    Element held = had_press ? elements[pressed] : Element { Kind::Slider, {} };
    // (and the control the keyboard is on: rows and buttons come and go above it)
    auto stops = Focusable();
    bool had_focus = focus >= 0 && focus < int(stops.size());
    Element focused = had_focus ? elements[stops[focus]] : Element { Kind::Slider, {} };
    elements.clear();
    float y = 10.f;
    float right = width - pad_x;

    // ---- One-line notices: what is missing, what is in the way
    bool any_on = false;
    size_t lamp_devices = 0;
    for (const auto& d : status.devices) {
        for (const auto& z : d.zones)
            any_on |= d.on && z.on;
        if (d.backend == lighting::Backend::LampArray)
            lamp_devices++;
    }
    if (status.devices.empty())
        AddNotice(y, L"No lighting devices found so far; any that turn up appear here. Display and Audio work without them.", false, Action::Rescan, L"Rescan");
    if (status.openrgb_hint)
        AddNotice(y,
                  L"OpenRGB isn't installed. It may be able to control the lighting on hardware found here: "
                      + status.openrgb_hint_text + L".",
                  false, Action::InstallOpenRGB, L"Install OpenRGB");
    else if (status.openrgb_restarting)
        AddNotice(y, status.openrgb_status, false); // (how far the restart is)
    else if (status.openrgb_unresponsive) {
        if (status.openrgb_service || status.openrgb_ours)
            AddNotice(y, L"OpenRGB stopped responding. Restart it with the button below.", true, Action::StartOpenRGB,
                      L"Restart OpenRGB");
        else
            AddNotice(y, L"OpenRGB stopped responding. Restart it yourself.", true);
    }
    else if (status.openrgb_installed && !status.openrgb_connected && !status.openrgb_service && status.openrgb_too_old)
        AddNotice(y,
                  L"This OpenRGB version can't be limited to this PC, so Lightswitch won't start it. "
                  L"Update OpenRGB, or start its server yourself.",
                  true);
    else if (status.openrgb_installed && !status.openrgb_connected && !status.openrgb_service)
    {
        // (Lightswitch starts it once; a copy that ended since is started with the button)
        bool starting = status.master && status.openrgb_autostarting;
        AddNotice(y, starting ? L"Starting OpenRGB for motherboard, memory and other lighting…"
                              : L"OpenRGB is installed but not running. Start it to control motherboard, memory and other lighting.",
                  false, starting ? Action::None : Action::StartOpenRGB, L"Start OpenRGB");
    }
    if (status.openrgb_all_networks)
        AddNotice(y,
                  L"OpenRGB's server is open to your network, not just this PC, so other devices can connect to it "
                  L"unless a firewall blocks port 6742. To change this, set the SDK server host in OpenRGB. "
                  L"Lightswitch still uses it.",
                  true);
    /* (the advice ends in "then press Rescan": the button is right there; for a program
     * "Close them" closes, the button closes it) */
    for (const auto& c : status.conflicts) {
        std::wstring text = c.app + L" " + c.running + L" and may control " + c.holds + L". " + c.advice;
        if (!c.closable) {
            AddNotice(y, text, true, Action::Rescan, L"Rescan");
            // (several notices may have this button: the keyboard's place tells them apart by it)
            elements.back().index = 1 + int(c.program);
        }
        else {
            AddNotice(y, text, true, status.closing ? Action::None : Action::ClosePrograms,
                      c.advice.rfind(L"Close it ", 0) == 0 ? L"Close it" : L"Close them");
            // (the button closes this notice's program only)
            if (!status.closing && !elements.empty() && elements.back().action == Action::ClosePrograms)
                elements.back().index = int(c.program);
        }
    }
    if (status.closing)
        AddNotice(y, L"Closing the other lighting programs…", false);
    else if (!status.close_result.empty())
        AddNotice(y, status.close_result, false);
    if (status.dynamic_lighting && lamp_devices > 0)
        AddNotice(y,
                  L"Windows Dynamic Lighting controls " + std::to_wstring(lamp_devices) + (lamp_devices == 1 ? L" device" : L" devices")
                      + L", so Lightswitch leaves " + (lamp_devices == 1 ? L"it" : L"them") + L" alone.",
                  false, Action::DynamicLightingSettings, L"Open Dynamic Lighting settings");
    if (!status.devices.empty() && !any_on) {
        // All at once, where there are several and no other program is in the way
        size_t n = lighting::WhatSwitchesOn(status.devices).devices;
        bool all = n > 1 && status.conflicts.empty();
        AddNotice(y,
                  all ? L"Each device keeps its own lighting until you switch it on: all at once here, or one by one below."
                      : L"Switch on a device to control it. Until then, each device keeps its own lighting.",
                  false, all ? Action::SwitchOnAll : Action::None, L"Switch on all");
    }
    else if (any_on && !status.master)
        AddNotice(y, L"Lighting is off, so switched-on devices are dark. Quitting Lightswitch hands them back to their own software.", false);

    // ---- The master card: switch, brightness, the main look
    float card_top = y;
    float inner_left = pad_x + 12.f, inner_right = right - 12.f;
    size_t card_index = elements.size();
    elements.push_back({ Kind::Card, D2D1::RectF(pad_x, card_top, right, card_top) });
    y += 10.f;
    Element bulb { Kind::Icon, D2D1::RectF(inner_left, y, inner_left + 20.f, y + 26.f), Scope::Master };
    bulb.text = glyph_lightbulb;
    bulb.on = true;
    elements.push_back(bulb);
    // Scenes (whole lighting set-ups: save, apply, rename, delete) next to the master switch
    float scenes_right = inner_right - toggle_w - 14.f;
    Element name { Kind::Name, D2D1::RectF(inner_left + 26.f, y, scenes_right - 70.f, y + 26.f), Scope::Master };
    name.text = L"Lighting";
    elements.push_back(name);
    Element scenes { Kind::Link, D2D1::RectF(scenes_right - 66.f, y, scenes_right, y + 26.f) };
    scenes.action = Action::Presets;
    scenes.text = L"Scenes…";
    scenes.interactive = true;
    scenes.secondary = true; // right-aligned
    elements.push_back(scenes);
    Element master { Kind::Toggle, D2D1::RectF(inner_right - toggle_w, y + 3.f, inner_right, y + 3.f + toggle_h), Scope::Master };
    master.on = status.master;
    master.interactive = true;
    elements.push_back(master);
    y += 30.f;
    elements.push_back({ Kind::Icon, D2D1::RectF(inner_left, y, inner_left + 20.f, y + 34.f), Scope::Master, Group::Other, {},
                         Field::Brightness, 0, Action::None, glyph_brightness });
    Element slider { Kind::Slider, D2D1::RectF(inner_left + 30.f + thumb_outer, y, inner_right - 40.f - thumb_outer, y + 34.f),
                     Scope::Master, Group::Other, {}, Field::Brightness };
    slider.interactive = true;
    elements.push_back(slider);
    elements.push_back({ Kind::Value, D2D1::RectF(inner_right - 36.f, y, inner_right, y + 34.f), Scope::Master, Group::Other, {},
                         Field::Brightness });
    y += 38.f;
    AddEditor(y, Scope::Master, Group::Other, {}, inner_left, inner_right, false);
    y += 2.f;
    elements[card_index].rect.bottom = y;
    y += 12.f;

    // ---- The groups made from what was found
    bool first = true;
    for (int g = 0; g < lighting::GroupCount; g++) {
        size_t before = elements.size();
        if (!first)
            elements.push_back({ Kind::Separator, D2D1::RectF(pad_x, y + 2.f, right, y + 3.f) });
        float y0 = y;
        y += first ? 0.f : 6.f;
        size_t mark = elements.size();
        AddGroup(y, Group(g));
        if (elements.size() == mark) {
            // Nothing in this group: no separator either
            elements.resize(before);
            y = y0;
            continue;
        }
        first = false;
    }

    y += 8.f;
    // Everything that is set once or repairs something is in one window
    // (in the lighting icon's flyout, "Back into Lightswitch" at the right end of the line: each
    // link has its half, so they don't overlap)
    float half = callbacks.move_back ? (pad_x + right) / 2 : right;
    Element setup { Kind::Link, D2D1::RectF(pad_x, y, half, y + 24.f) };
    setup.action = Action::Setup;
    setup.text = L"Lighting setup…";
    setup.interactive = true;
    elements.push_back(setup);
    if (callbacks.move_back) {
        Element back { Kind::Link, D2D1::RectF(half, y, right, y + 24.f) };
        back.action = Action::MoveBack;
        back.text = L"Back to Lightswitch";
        back.secondary = true; // (right-aligned)
        back.interactive = true;
        elements.push_back(back);
    }
    y += 30.f;

    height = y;
    hover = pressed = -1;
    drag = -1;
    for (size_t i = 0; had_drag && i < elements.size(); i++) {
        const auto& e = elements[i];
        if (e.kind == dragged.kind && e.scope == dragged.scope && e.group == dragged.group && e.key == dragged.key
            && e.field == dragged.field) {
            drag = static_cast<int>(i);
            break;
        }
    }
    for (size_t i = 0; had_press && i < elements.size(); i++) {
        const auto& e = elements[i];
        if (e.kind == held.kind && e.scope == held.scope && e.group == held.group && e.key == held.key && e.field == held.field
            && e.index == held.index && e.action == held.action) {
            pressed = static_cast<int>(i);
            break;
        }
    }
    focus_after = kFocusUntracked;
    if (had_focus) {
        auto now = Focusable();
        focus_after = -1;
        for (size_t i = 0; i < now.size(); i++) {
            const Element& e = elements[now[i]];
            if (e.kind == focused.kind && e.scope == focused.scope && e.group == focused.group && e.key == focused.key
                && e.field == focused.field && e.index == focused.index && e.action == focused.action)
                focus_after = int(i);
        }
        // A button that went away because it was pressed (at once, or when the engine has done
        // what it asked for): the keyboard stays at its place
        if (focus_after < 0 && (key_press || pressed_stop == focus))
            focus_after = kFocusUntracked;
    }
    int count = FocusCount();
    if (focus >= count)
        focus = count - 1;
    return height;
}

//---------------------------------------------------------------------------
// Drawing

void LightingPanel::Draw(const UiContext& ui)
{
    const auto& c = *ui.c;
    ID2D1GradientStopCollection* stops = nullptr;
    {
        D2D1_GRADIENT_STOP s[7];
        for (int i = 0; i < 7; i++) {
            s[i].position = i / 6.f;
            s[i].color = UiRGB(HueColor(i / 6.f));
        }
        ui.rt->CreateGradientStopCollection(s, 7, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &stops);
    }
    auto rainbow_brush = [&](const D2D1_RECT_F& r) -> ID2D1LinearGradientBrush* {
        ID2D1LinearGradientBrush* b = nullptr;
        if (stops) {
            auto props = D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, 0), D2D1::Point2F(r.right, 0));
            ui.rt->CreateLinearGradientBrush(&props, nullptr, stops, &b);
        }
        return b;
    };
    auto dot = [&](float x, float cy, float r, const Look& look) {
        if (look.effect == Effect::ColorCycle || look.effect == Effect::Rainbow) {
            auto rr = D2D1::RectF(x - r, cy - r, x + r, cy + r);
            if (auto* b = rainbow_brush(rr)) {
                auto el = D2D1::Ellipse(D2D1::Point2F(x, cy), r, r);
                ui.rt->FillEllipse(&el, b);
                b->Release();
            }
        } else if (look.effect == Effect::Off) {
            ui.FillCircle(x, cy, r, c.background);
            ui.Color(c.text_secondary);
            ui.rt->DrawLine(D2D1::Point2F(x - r * 0.6f, cy + r * 0.6f), D2D1::Point2F(x + r * 0.6f, cy - r * 0.6f), ui.brush, 1.2f);
        } else {
            ui.FillCircle(x, cy, r, UiRGB(look.color));
        }
        // (a ring that shows on both themes, white included)
        ui.StrokeCircle(x, cy, r + 0.5f, UiAlpha(c.text_secondary, 0.6f));
    };
    auto focusable = Focusable();
    int focused = show_focus && focus >= 0 && focus < int(focusable.size()) ? focusable[focus] : -1;

    for (size_t i = 0; i < elements.size(); i++) {
        const auto& e = elements[i];
        bool hot = static_cast<int>(i) == hover;
        bool down = static_cast<int>(i) == pressed;
        float cy = (e.rect.top + e.rect.bottom) / 2;
        Look look = LookOf(e.scope, e.group, e.key);
        switch (e.kind) {
        case Kind::Card:
            ui.Card(e.rect);
            break;
        case Kind::Separator:
            ui.Hairline(e.rect, c.separator);
            break;
        case Kind::Notice:
            if (fmt_wrap) {
                ui.Color(e.secondary ? c.text_secondary : c.text);
                ui.rt->DrawText(e.text.c_str(), UINT32(e.text.size()), fmt_wrap, &e.rect, ui.brush, D2D1_DRAW_TEXT_OPTIONS_NONE,
                                DWRITE_MEASURING_MODE_NATURAL);
            }
            break;
        case Kind::Button:
            {
                float w = std::min(e.rect.right - e.rect.left, ui.Measure(e.text, ui.fmt_small) + 24.f);
                auto r = D2D1::RectF(e.rect.left, e.rect.top, e.rect.left + w, e.rect.bottom);
                ui.FillRound(r, 4.f, down ? UiAlpha(c.accent, 0.8f) : (hot ? UiAlpha(c.accent, 0.9f) : c.accent));
                ui.Text(e.text, ui.fmt_small, r, c.text_on_accent);
            }
            break;
        case Kind::Link:
            {
                float w = ui.Measure(e.text, ui.fmt_message) + 2.f;
                auto r = e.rect;
                if (e.secondary) // right-aligned
                    r.left = std::max(r.left, r.right - w);
                else
                    r.right = std::min(r.right, r.left + w);
                ui.Text(e.text, ui.fmt_message, r, hot ? UiAlpha(c.accent, 0.8f) : c.accent);
            }
            break;
        case Kind::Name:
            if (e.secondary)
                ui.Text(e.text, ui.fmt_message, e.rect, e.enabled ? c.text : c.text_disabled);
            else
                ui.Text(e.text, ui.fmt_name, e.rect, e.enabled ? c.text : c.text_disabled);
            break;
        case Kind::Caption:
            {
                // Leading, trimmed: the caption format is trailing, so a layout of the caption's width
                float w = std::min(ui.Measure(e.text, ui.fmt_caption) + 1.f, e.rect.right - e.rect.left);
                bool trailing = e.scope == Scope::Zone && e.field == Field::None; // LED counts line up at the right (a slider's label stays left)
                auto r = trailing ? e.rect : D2D1::RectF(e.rect.left, e.rect.top, e.rect.left + w, e.rect.bottom);
                if (!trailing && ui.Measure(e.text, ui.fmt_caption) + 1.f > e.rect.right - e.rect.left)
                    ui.Text(e.text, ui.fmt_message, e.rect, c.text_secondary); // (trimmed with an ellipsis)
                else
                    ui.Text(e.text, ui.fmt_caption, r, c.text_secondary);
            }
            break;
        case Kind::Icon:
            ui.Text(e.text, ui.fmt_icon_small, e.rect, e.on ? c.accent : (e.secondary ? c.text_secondary : c.text));
            break;
        case Kind::More:
            ui.ButtonBack(e.rect, hot, down);
            ui.Text(glyph_more, ui.fmt_icon_small, e.rect, c.text_secondary);
            break;
        case Kind::ColorPick:
            {
                bool selected = OnSecond(e, look) == (e.index == 1);
                if (e.index == 0) {
                    auto track = D2D1::RectF(e.rect.left, e.rect.top, e.rect.left + (e.rect.right - e.rect.left) * 2, e.rect.bottom);
                    ui.Well(track, 6.f);
                }
                auto chip = D2D1::RectF(e.rect.left + 2.f, e.rect.top + 2.f, e.rect.right - 2.f, e.rect.bottom - 2.f);
                if (selected)
                    ui.FillRound(chip, 3.f, c.accent);
                else
                    ui.ButtonBack(chip, hot, down, 3.f);
                // The color itself as a dot, then its name
                float dx = e.rect.left + 16.f;
                ui.FillCircle(dx, cy, 6.f, UiRGB(e.index == 1 ? look.color2 : look.color));
                ui.StrokeCircle(dx, cy, 6.5f, UiAlpha(selected ? c.text_on_accent : c.text_secondary, 0.7f));
                auto label = D2D1::RectF(dx + 6.f, e.rect.top, e.rect.right, e.rect.bottom);
                ui.Text(e.text, ui.fmt_small, label, selected ? c.text_on_accent : c.text);
            }
            break;
        case Kind::Chevron:
            ui.ButtonBack(e.rect, hot, down);
            ui.Text(e.on ? glyph_chevron_down : glyph_chevron_right, ui.fmt_icon_small, e.rect, c.text_secondary);
            break;
        case Kind::Toggle:
            ui.Toggle(e.rect, e.on ? 1.f : 0.f, e.enabled, hot && e.enabled, hot && e.enabled ? 14.f : 12.f);
            break;
        case Kind::Slider:
            {
                float value = e.field == Field::Speed ? look.speed / 100.f
                    : e.field == Field::Backlight     ? backlight / 100.f
                    : e.field == Field::HeatCool      ? HeatT(heat_range.cool)
                    : e.field == Field::HeatHot       ? HeatT(heat_range.hot)
                                                      : look.brightness / 100.f;
                bool active = static_cast<int>(i) == drag;
                float r = active ? 5.f : (hot ? 7.f : 6.f);
                D2D1_COLOR_F fill = c.accent;
                if (e.field == Field::Brightness && UsesColor(look.effect) && look.color != 0xFFFFFF)
                    fill = UiRGB(look.color);
                ui.Slider(e.rect.left, e.rect.right, cy, value, true, r, &fill);
            }
            break;
        case Kind::Value:
            if (e.field == Field::HeatCool || e.field == Field::HeatHot)
                ui.Text(std::to_wstring(e.field == Field::HeatCool ? heat_range.cool : heat_range.hot) + L" °C", ui.fmt_value, e.rect,
                        c.text);
            else
                ui.Text(std::to_wstring(e.field == Field::Backlight ? backlight : look.brightness), ui.fmt_value, e.rect, c.text);
            break;
        case Kind::ColorDot:
            {
                float x = (e.rect.left + e.rect.right) / 2;
                float r = std::min(e.rect.right - e.rect.left, e.rect.bottom - e.rect.top) / 2;
                ui.ButtonBack(D2D1::RectF(x - r, cy - r, x + r, cy + r), hot || e.on, down, r);
                bool own = e.scope == Scope::Group ? group_looks[int(e.group)].has_value()
                                                   : (FindZone(e.key) && FindZone(e.key)->look.has_value());
                dot(x, cy, e.scope == Scope::Zone ? 6.f : 7.f, look);
                if (own)
                    ui.FillCircle(x + 7.f, cy - 7.f, 2.5f, c.accent); // a color of its own
            }
            break;
        case Kind::Swatch:
        case Kind::CustomSlot:
        case Kind::PaletteColor:
            {
                float x = (e.rect.left + e.rect.right) / 2;
                float r = (e.rect.right - e.rect.left) / 2;
                if (e.kind == Kind::CustomSlot && !custom_colors[e.index]) {
                    // An empty slot: a ring with a plus (a click saves the current color in it)
                    auto ink = UiAlpha(c.text_secondary, hot ? 0.9f : 0.5f);
                    ui.StrokeCircle(x, cy, r - 2.5f, ink);
                    ui.Color(ink);
                    ui.rt->DrawLine(D2D1::Point2F(x - 4.f, cy), D2D1::Point2F(x + 4.f, cy), ui.brush, 1.2f);
                    ui.rt->DrawLine(D2D1::Point2F(x, cy - 4.f), D2D1::Point2F(x, cy + 4.f), ui.brush, 1.2f);
                    break;
                }
                uint32_t col = e.kind == Kind::Swatch         ? swatches[e.index]
                    : e.kind == Kind::PaletteColor ? palettes[std::clamp(palette, 1, num_palettes) - 1].colors[e.index]
                                                   : *custom_colors[e.index];
                // (the base stays marked while the saturation slider makes it lighter)
                uint32_t edited = Edited(e, look);
                bool selected = (edited == col || TintOf(e, edited).base == col) && UsesColor(look.effect);
                ui.FillCircle(x, cy, r - (hot ? 1.f : 2.f), UiRGB(col));
                ui.StrokeCircle(x, cy, r - 2.f, c.thumb_border);
                if (selected)
                    ui.StrokeCircle(x, cy, r + 1.f, c.text, 2.f);
            }
            break;
        case Kind::Hue:
            {
                auto bar = D2D1::RectF(e.rect.left - thumb_outer, cy - 4.f, e.rect.right + thumb_outer, cy + 4.f);
                if (auto* b = rainbow_brush(bar)) {
                    auto rr = D2D1::RoundedRect(bar, 4.f, 4.f);
                    ui.rt->FillRoundedRectangle(&rr, b);
                    b->Release();
                }
                float hue = ColorHue(TintOf(e, Edited(e, look)).base);
                if (hue >= 0.f) {
                    float x = e.rect.left + (e.rect.right - e.rect.left) * hue;
                    ui.FillCircle(x, cy, 7.f, c.thumb);
                    ui.StrokeCircle(x, cy, 7.f, UiAlpha(c.text_secondary, 0.6f)); // (shows on both themes, on white too)
                    ui.FillCircle(x, cy, 5.f, UiRGB(Edited(e, look)));
                }
            }
            break;
        case Kind::Saturation:
            {
                Tint tint = TintOf(e, Edited(e, look));
                auto bar = D2D1::RectF(e.rect.left - thumb_outer, cy - 4.f, e.rect.right + thumb_outer, cy + 4.f);
                D2D1_GRADIENT_STOP s[2] = { { 0.f, UiRGB(0xFFFFFF) }, { 1.f, UiRGB(tint.base) } };
                ID2D1GradientStopCollection* ramp = nullptr;
                ID2D1LinearGradientBrush* b = nullptr;
                // (the stops span the track the thumb runs on; the rounded ends take the end colors)
                auto props = D2D1::LinearGradientBrushProperties(D2D1::Point2F(e.rect.left, 0), D2D1::Point2F(e.rect.right, 0));
                if (SUCCEEDED(ui.rt->CreateGradientStopCollection(s, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &ramp))
                    && SUCCEEDED(ui.rt->CreateLinearGradientBrush(&props, nullptr, ramp, &b))) {
                    auto rr = D2D1::RoundedRect(bar, 4.f, 4.f);
                    ui.rt->FillRoundedRectangle(&rr, b);
                    ui.StrokeRound(bar, 4.f, c.thumb_border);
                }
                if (b)
                    b->Release();
                if (ramp)
                    ramp->Release();
                float x = e.rect.left + (e.rect.right - e.rect.left) * tint.amount;
                ui.FillCircle(x, cy, 7.f, c.thumb);
                ui.StrokeCircle(x, cy, 7.f, UiAlpha(c.text_secondary, 0.6f)); // (shows on both themes, on white too)
                ui.FillCircle(x, cy, 5.f, UiRGB(Edited(e, look)));
            }
            break;
        case Kind::HeatSource:
            {
                bool selected = int(heat_source) == e.index;
                if (e.index == 0)
                    ui.Well(D2D1::RectF(e.rect.left, e.rect.top, e.rect.left + (e.rect.right - e.rect.left) * 2, e.rect.bottom), 6.f);
                auto chip = D2D1::RectF(e.rect.left + 2.f, e.rect.top + 2.f, e.rect.right - 2.f, e.rect.bottom - 2.f);
                if (selected)
                    ui.FillRound(chip, 3.f, c.accent);
                else
                    ui.ButtonBack(chip, hot, down, 3.f);
                ui.Text(e.text, ui.fmt_small, e.rect, selected ? c.text_on_accent : c.text);
            }
            break;
        case Kind::Effect:
            {
                bool selected = EffectIndex(look.effect) == e.index;
                float radius = 4.f;
                if (e.index % effects_per_row == 0) {
                    int in_row = std::min(effects_per_row, num_effects - e.index);
                    auto track = D2D1::RectF(e.rect.left, e.rect.top, e.rect.left + (e.rect.right - e.rect.left) * in_row,
                                             e.rect.bottom);
                    ui.Well(track, radius + 2.f);
                }
                auto chip = D2D1::RectF(e.rect.left + 2.f, e.rect.top + 2.f, e.rect.right - 2.f, e.rect.bottom - 2.f);
                if (selected)
                    ui.FillRound(chip, radius - 1.f, c.accent);
                else
                    ui.ButtonBack(chip, hot, down, radius - 1.f);
                ui.Text(e.text, ui.fmt_small, e.rect, selected ? c.text_on_accent : c.text);
            }
            break;
        case Kind::ModePrev:
        case Kind::ModeNext:
            ui.ButtonBack(e.rect, hot, down);
            ui.Text(e.kind == Kind::ModePrev ? glyph_chevron_left : glyph_chevron_right, ui.fmt_icon_small, e.rect, c.text_secondary);
            break;
        case Kind::ModeName:
            ui.ButtonBack(e.rect, hot, down);
            ui.Text(e.text, ui.fmt_small, e.rect, c.text);
            break;
        case Kind::PalettePrev:
        case Kind::PaletteNext:
            ui.ButtonBack(e.rect, hot, down);
            ui.Text(e.kind == Kind::PalettePrev ? glyph_chevron_left : glyph_chevron_right, ui.fmt_icon_small, e.rect, c.text_secondary);
            break;
        case Kind::PaletteName:
            ui.Text(e.text, ui.fmt_message, e.rect, hot ? c.text : c.text_secondary);
            break;
        }
        if (static_cast<int>(i) == focused) {
            float radius = e.kind == Kind::Toggle ? toggle_h / 2 : e.kind == Kind::ColorDot ? 12.f : 4.f;
            auto r = e.rect;
            if (e.kind == Kind::Slider || e.kind == Kind::Hue || e.kind == Kind::Saturation) {
                r.left -= thumb_outer;
                r.right += thumb_outer;
                r.top = cy - 12.f;
                r.bottom = cy + 12.f;
            } else if (e.kind == Kind::Link) {
                float w = ui.Measure(e.text, ui.fmt_message) + 2.f;
                if (e.secondary)
                    r.left = std::max(r.left, r.right - w);
                else
                    r.right = std::min(r.right, r.left + w);
            } else if (e.kind == Kind::Button) {
                r.right = std::min(r.right, r.left + ui.Measure(e.text, ui.fmt_small) + 24.f);
            } else if (e.kind == Kind::PaletteName) {
                r.left -= 4.f;
                r.right = std::min(r.right, r.left + ui.Measure(e.text, ui.fmt_message) + 10.f);
            }
            ui.FocusRect(r, radius);
        }
    }
    if (stops)
        stops->Release();
}

//---------------------------------------------------------------------------
// Input

int LightingPanel::HitTest(float x, float y) const
{
    for (int i = static_cast<int>(elements.size()) - 1; i >= 0; i--) {
        const auto& e = elements[i];
        if (!e.interactive)
            continue;
        auto r = e.rect;
        if (e.kind == Kind::Slider || e.kind == Kind::Hue || e.kind == Kind::Saturation) {
            r.left -= thumb_outer + 4.f;
            r.right += thumb_outer + 4.f;
            // (the hue and the saturation bar sit close together: theirs stop half way between)
            float reach = e.kind == Kind::Slider ? 14.f : 11.f;
            float mid = (r.top + r.bottom) / 2;
            r.top = std::min(r.top, mid - reach);
            r.bottom = std::max(r.bottom, mid + reach);
        }
        if (e.kind == Kind::Toggle) {
            r.left -= 6.f;
            r.right += 4.f;
            r.top -= 8.f;
            r.bottom += 8.f;
        }
        if (UiContains(r, x, y))
            return i;
    }
    return -1;
}

std::wstring LightingPanel::TipAt(float x, float y) const
{
    int hit = HitTest(x, y);
    if (hit < 0 || !elements[hit].enabled || drag >= 0)
        return {};
    const auto& e = elements[hit];
    switch (e.kind) {
    case Kind::ColorDot:
        {
            bool own = e.scope == Scope::Group ? group_looks[int(e.group)].has_value() : (FindZone(e.key) && FindZone(e.key)->look.has_value());
            const wchar_t* what = e.scope == Scope::Group ? L"group" : L"zone";
            return own ? std::wstring(L"This ") + what + L" has its own color, shown by the small dot. Click to change it."
                       : std::wstring(L"Give this ") + what + L" its own color";
        }
    case Kind::CustomSlot:
        return custom_colors[e.index]
            ? L"Saved color. Click to use it. Middle-click to replace it with the current color, or to clear it if they match. Right-click for more."
            : L"Click to save the current color here";
    case Kind::PalettePrev:
    case Kind::PaletteNext:
    case Kind::PaletteName:
        return L"Switch between your saved colors and the built-in palettes";
    case Kind::Hue:
        return L"Hue";
    case Kind::Saturation:
        return L"Saturation, from white to full color";
    case Kind::More:
        return L"Identify, set the LED count, or split into parts";
    case Kind::Effect:
        switch (lighting::effect_order[e.index]) {
        case Effect::Gradient:
            return L"Blends from the first color to the second along the zone";
        case Effect::Heat:
            return L"Changes from the first color to the second as the GPU or CPU heats up";
        case Effect::Screen:
            return L"Matches the colors on the main display, left to right along the zone";
        case Effect::Beat:
            return T(L"Pulses with the beat of whatever plays on this PC. Strong beats show the second color.");
        case Effect::Spectrum:
            return T(L"Shows whatever plays on this PC, from low notes in the first color to high notes in the second");
        default:
            return {};
        }
    case Kind::Chevron:
        return e.on ? L"Hide this group's devices" : L"Show this group's devices";
    case Kind::Toggle:
        return e.scope == Scope::Master ? L"Turn all lighting on or off" : L"";
    case Kind::Link:
        if (e.action == Action::Presets)
            return L"Save the current lighting as a scene, or load a saved one";
        if (e.action == Action::Setup)
            return L"Set LED counts, split headers, restart OpenRGB, open the log or run the self-test";
        if (e.action == Action::MoveBack)
            return L"Move lighting back into the Lightswitch flyout";
        return {};
    case Kind::ModePrev:
    case Kind::ModeNext:
    case Kind::ModeName:
        return L"This device has no per-LED control. Choose one of its built-in modes.";
    default:
        return {};
    }
}

void LightingPanel::MouseMove(float x, float y)
{
    if (drag >= 0) {
        DragTo(elements[drag], x);
        return;
    }
    int hit = HitTest(x, y);
    if (hit >= 0 && !elements[hit].enabled)
        hit = -1;
    if (hit != hover) {
        hover = hit;
        Changed(false);
    }
}

void LightingPanel::MouseLeave()
{
    if (hover != -1 && drag < 0) {
        hover = -1;
        Changed(false);
    }
}

bool LightingPanel::OnSecond(const Element& e, const Look& look) const
{
    return lighting::UsesTwoColors(look.effect) && on_second.count(EditorId(int(e.scope), int(e.group), e.key)) != 0;
}

void LightingPanel::SetEdited(const Element& e, Look& look, uint32_t color) const
{
    (OnSecond(e, look) ? look.color2 : look.color) = color;
    if (!UsesColor(look.effect)) // (a color was chosen: show it)
        look.effect = Effect::Static;
}

std::string LightingPanel::MemoId(const Element& e) const
{
    std::string id = EditorId(int(e.scope), int(e.group), e.key);
    return OnSecond(e, LookOf(e.scope, e.group, e.key)) ? id + "|2" : id;
}

LightingPanel::Tint LightingPanel::TintOf(const Element& e, uint32_t color) const
{
    // What this editor made the color from
    auto it = tint_memo.find(MemoId(e));
    if (it != tint_memo.end() && it->second.color == color)
        return it->second.tint;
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

uint32_t LightingPanel::WithHue(const Element& e, uint32_t color, float hue)
{
    Tint tint = TintOf(e, color);
    // White, or a base with no color to it, has no saturation worth keeping: the full color then
    if (tint.amount < 0.05f || ColorHue(tint.base) < 0.f)
        tint.amount = 1.f;
    tint.base = HueColor(hue);
    uint32_t out = MixWithWhite(tint.base, tint.amount);
    tint_memo[MemoId(e)] = { out, tint };
    return out;
}

uint32_t LightingPanel::WithAmount(const Element& e, uint32_t color, float amount)
{
    Tint tint = TintOf(e, color);
    tint.amount = std::clamp(amount, 0.f, 1.f);
    uint32_t out = MixWithWhite(tint.base, tint.amount);
    tint_memo[MemoId(e)] = { out, tint };
    return out;
}

void LightingPanel::UseBase(const Element& e, uint32_t color)
{
    tint_memo[MemoId(e)] = { color, { color, 1.f } };
    Look l = LookOf(e.scope, e.group, e.key);
    SetEdited(e, l, color);
    ApplyLook(e.scope, e.group, e.key, l);
}

void LightingPanel::SetSlot(int slot, std::optional<uint32_t> color)
{
    if (slot < 0 || slot >= lighting::custom_color_count)
        return;
    custom_colors[slot] = color;
    engine.SetCustomColor(slot, color);
    Changed(false);
}

void LightingPanel::StepPalette(int delta)
{
    int n = num_palettes + 1;
    palette = ((palette + (delta > 0 ? 1 : -1)) % n + n) % n;
    engine.SetColorPalette(palette);
    Changed(true);
}

bool LightingPanel::MButtonUp(float x, float y)
{
    int hit = HitTest(x, y);
    if (hit < 0 || !elements[hit].enabled || elements[hit].kind != Kind::CustomSlot)
        return false;
    Element e = elements[hit];
    uint32_t current = Edited(e, LookOf(e.scope, e.group, e.key));
    if (custom_colors[e.index] && *custom_colors[e.index] == current)
        SetSlot(e.index, std::nullopt);
    else
        SetSlot(e.index, current);
    return true;
}

void LightingPanel::SlotMenu(const Element& slot)
{
    Element e = slot; // (the menu runs a message loop: the elements may be laid out anew meanwhile)
    if (e.kind != Kind::CustomSlot || !callbacks.slot_menu)
        return;
    int choice = callbacks.slot_menu(e.rect.left, e.rect.bottom + 2.f, custom_colors[e.index].has_value());
    if (choice == 1)
        SetSlot(e.index, Edited(e, LookOf(e.scope, e.group, e.key)));
    else if (choice == 2)
        SetSlot(e.index, std::nullopt);
}

void LightingPanel::ZoneMenu(const Element& more)
{
    Element e = more; // (the menu runs a message loop: the elements may be laid out anew meanwhile)
    if (e.kind != Kind::More || !callbacks.zone_menu)
        return;
    int choice = callbacks.zone_menu(e.rect.left, e.rect.bottom + 2.f, unsigned(e.index));
    if (choice == 1)
        engine.Identify(e.key);
    else if ((choice == 2 || choice == 3) && callbacks.zone_setup)
        callbacks.zone_setup(e.key, choice == 3);
    Changed(false);
}

bool LightingPanel::RButtonUp(float x, float y)
{
    int hit = HitTest(x, y);
    if (hit < 0 || !elements[hit].enabled)
        return false;
    if (elements[hit].kind == Kind::CustomSlot)
        SlotMenu(elements[hit]);
    else if (elements[hit].kind == Kind::More)
        ZoneMenu(elements[hit]);
    else
        return false;
    return true;
}

/// Where a Heat temperature sits on its slider (0-1)
float LightingPanel::HeatT(int celsius)
{
    return float(celsius - lighting::heat_min_celsius) / float(lighting::heat_max_celsius - lighting::heat_min_celsius);
}

/// Sets one of Heat's two temperatures; the other moves along when they'd come closer than the gap
void LightingPanel::SetHeat(Field field, int celsius)
{
    using namespace lighting;
    HeatRange r = heat_range;
    if (field == Field::HeatCool) {
        r.cool = std::clamp(celsius, heat_min_celsius, heat_max_celsius - heat_min_gap);
        r.hot = std::max(r.hot, r.cool + heat_min_gap);
    } else {
        r.hot = std::clamp(celsius, heat_min_celsius + heat_min_gap, heat_max_celsius);
        r.cool = std::min(r.cool, r.hot - heat_min_gap);
    }
    if (r == heat_range)
        return;
    heat_range = r;
    engine.SetHeatRange(r);
    Changed(false);
}

void LightingPanel::DragTo(const Element& e, float x)
{
    float t = std::clamp((x - e.rect.left) / std::max(1.f, e.rect.right - e.rect.left), 0.f, 1.f);
    if (e.kind == Kind::Slider && (e.field == Field::HeatCool || e.field == Field::HeatHot)) {
        int v = lighting::heat_min_celsius + static_cast<int>(std::lround(t * (lighting::heat_max_celsius - lighting::heat_min_celsius)));
        SetHeat(e.field, v);
        return;
    }
    if (e.kind == Kind::Slider && e.field == Field::Backlight) {
        int v = static_cast<int>(std::lround(t * 100.f));
        if (v != backlight) {
            backlight = v;
            engine.SetScreenBacklight(v);
            Changed(false);
        }
        return;
    }
    Look look = LookOf(e.scope, e.group, e.key);
    Look l = look;
    if (e.kind == Kind::Slider) {
        int v = static_cast<int>(std::lround(t * 100.f));
        if (e.field == Field::Speed)
            l.speed = std::max(1, v);
        else
            l.brightness = v;
    } else if (e.kind == Kind::Hue || e.kind == Kind::Saturation) {
        uint32_t edited = Edited(e, look);
        SetEdited(e, l, e.kind == Kind::Hue ? WithHue(e, edited, t) : WithAmount(e, edited, t));
    }
    if (!(l == look))
        ApplyLook(e.scope, e.group, e.key, l);
}

bool LightingPanel::LButtonDown(float x, float y)
{
    int hit = HitTest(x, y);
    if (hit < 0)
        return false;
    const auto& e = elements[hit];
    if (!e.enabled)
        return false;
    pressed = hit;
    show_focus = false;
    if (e.kind == Kind::Slider || e.kind == Kind::Hue || e.kind == Kind::Saturation) {
        drag = hit;
        DragTo(e, x);
    }
    Changed(false);
    return true;
}

void LightingPanel::LButtonUp(float x, float y)
{
    int was_pressed = pressed;
    bool was_drag = drag >= 0;
    pressed = -1;
    drag = -1;
    if (!was_drag && was_pressed >= 0 && was_pressed < int(elements.size()) && HitTest(x, y) == was_pressed)
        Activate(elements[was_pressed]);
    else
        Changed(false);
}

void LightingPanel::Activate(const Element& e)
{
    if (!e.enabled)
        return;
    switch (e.kind) {
    case Kind::Button:
        if (e.action == Action::StartOpenRGB)
            engine.StartOpenRGB();
        else if (e.action == Action::Rescan)
            engine.RescanDevices();
        else if (e.action == Action::SwitchOnAll) {
            for (lighting::Group g : lighting::WhatSwitchesOn(status.devices).groups)
                engine.SetGroupOn(g, true);
        }
        else if (e.action == Action::InstallOpenRGB && callbacks.install_openrgb)
            callbacks.install_openrgb();
        else if (e.action == Action::DynamicLightingSettings)
            lighting::Engine::OpenDynamicLightingSettings();
        else if (e.action == Action::ClosePrograms && callbacks.close_programs)
            callbacks.close_programs(size_t(e.index));
        Changed(false);
        break;
    case Kind::Link:
        if (e.action == Action::Setup && callbacks.open_setup)
            callbacks.open_setup();
        else if (e.action == Action::MoveBack && callbacks.move_back)
            callbacks.move_back();
        else if (e.action == Action::Presets && callbacks.show_presets)
            callbacks.show_presets(e.rect.right - 200.f, e.rect.bottom);
        else if (e.action == Action::UseParent) {
            if (e.scope == Scope::Group) {
                group_looks[int(e.group)].reset();
                engine.SetGroupLook(e.group, std::nullopt);
            } else if (e.scope == Scope::Zone) {
                for (auto& d : status.devices)
                    for (auto& z : d.zones)
                        if (z.key == e.key)
                            z.look.reset();
                engine.SetZoneLook(e.key, std::nullopt);
            }
            Changed(true);
        }
        break;
    case Kind::More:
        ZoneMenu(e);
        break;
    case Kind::ColorPick:
        if (e.index == 1)
            on_second.insert(EditorId(int(e.scope), int(e.group), e.key));
        else
            on_second.erase(EditorId(int(e.scope), int(e.group), e.key));
        Changed(false);
        break;
    case Kind::Chevron:
        expanded[int(e.group)] = !expanded[int(e.group)];
        Changed(true);
        break;
    case Kind::Toggle:
        {
            bool on = !e.on;
            switch (e.scope) {
            case Scope::Master:
                engine.SetMaster(on);
                status.master = on;
                break;
            case Scope::Group:
                engine.SetGroupOn(e.group, on);
                for (bool spare = on && lighting::SparesUntested(e.group, status.devices); auto& d : status.devices) {
                    if (spare && d.untested)
                        continue;
                    bool in = d.zones.empty() && d.group == e.group, others = false;
                    for (auto& z : d.zones) {
                        if (z.group == e.group) {
                            z.on = on;
                            in = true;
                        } else {
                            others |= z.on;
                        }
                    }
                    if (in && d.supported && (on || !others))
                        d.on = on;
                }
                if (on)
                    status.master = true;
                break;
            case Scope::Device:
                engine.SetDeviceOn(e.key, on);
                for (auto& d : status.devices)
                    if (d.key == e.key) {
                        d.on = on;
                        if (on && std::none_of(d.zones.begin(), d.zones.end(), [](const ZoneView& z) { return z.on; }))
                            for (auto& z : d.zones)
                                z.on = true;
                    }
                if (on)
                    status.master = true;
                break;
            case Scope::Zone:
                engine.SetZoneOn(e.key, on);
                for (auto& d : status.devices)
                    for (auto& z : d.zones)
                        if (z.key == e.key) {
                            z.on = on;
                            if (on)
                                d.on = true;
                        }
                if (on)
                    status.master = true;
                break;
            default:
                break;
            }
            Changed(true);
        }
        break;
    case Kind::ColorDot:
        if (editor_scope == e.scope && editor_group == e.group && editor_key == e.key) {
            editor_scope = Scope::None;
        } else {
            editor_scope = e.scope;
            editor_group = e.group;
            editor_key = e.key;
        }
        Changed(true);
        break;
    case Kind::Swatch:
        UseBase(e, swatches[e.index]);
        break;
    case Kind::CustomSlot:
        // A saved color is used; an empty slot takes the editor's color
        if (custom_colors[e.index])
            UseBase(e, *custom_colors[e.index]);
        else
            SetSlot(e.index, Edited(e, LookOf(e.scope, e.group, e.key)));
        break;
    case Kind::PaletteColor:
        if (palette >= 1 && palette <= num_palettes)
            UseBase(e, palettes[palette - 1].colors[e.index]);
        break;
    case Kind::PalettePrev:
    case Kind::PaletteNext:
    case Kind::PaletteName:
        StepPalette(e.kind == Kind::PalettePrev ? -1 : 1);
        break;
    case Kind::Effect:
        {
            Look l = LookOf(e.scope, e.group, e.key);
            l.effect = lighting::effect_order[e.index];
            ApplyLook(e.scope, e.group, e.key, l);
        }
        break;
    case Kind::HeatSource:
        heat_source = e.index == 1 ? lighting::HeatSource::Cpu : lighting::HeatSource::Gpu;
        engine.SetHeatSource(heat_source);
        status.heat_celsius = lighting::heat_not_read; // (until the new source's first reading)
        Changed(true);
        break;
    case Kind::ModePrev:
    case Kind::ModeNext:
    case Kind::ModeName:
        Step(e, e.kind == Kind::ModePrev ? -1 : 1);
        break;
    default:
        Changed(false);
        break;
    }
}

void LightingPanel::Step(const Element& e, int delta)
{
    switch (e.kind) {
    case Kind::Slider:
        {
            if (e.field == Field::HeatCool || e.field == Field::HeatHot) {
                SetHeat(e.field, (e.field == Field::HeatCool ? heat_range.cool : heat_range.hot) + delta);
                break;
            }
            if (e.field == Field::Backlight) {
                int v = std::clamp(backlight + delta, 0, 100);
                backlight = v;
                engine.SetScreenBacklight(v);
                Changed(false);
                break;
            }
            Look l = LookOf(e.scope, e.group, e.key);
            if (e.field == Field::Speed)
                l.speed = std::clamp(l.speed + delta, 1, 100);
            else
                l.brightness = std::clamp(l.brightness + delta, 0, 100);
            ApplyLook(e.scope, e.group, e.key, l);
        }
        break;
    case Kind::Hue:
        {
            Look l = LookOf(e.scope, e.group, e.key);
            uint32_t edited = Edited(e, l);
            float hue = std::max(0.f, ColorHue(TintOf(e, edited).base)) + std::clamp(delta, -100, 100) / 100.f;
            SetEdited(e, l, WithHue(e, edited, hue - std::floor(hue)));
            ApplyLook(e.scope, e.group, e.key, l);
        }
        break;
    case Kind::Saturation:
        {
            Look l = LookOf(e.scope, e.group, e.key);
            uint32_t edited = Edited(e, l);
            SetEdited(e, l, WithAmount(e, edited, TintOf(e, edited).amount + std::clamp(delta, -100, 100) / 100.f));
            ApplyLook(e.scope, e.group, e.key, l);
        }
        break;
    case Kind::Effect:
        {
            Look l = LookOf(e.scope, e.group, e.key);
            int i = std::clamp(EffectIndex(l.effect) + (delta > 0 ? 1 : -1), 0, num_effects - 1);
            l.effect = lighting::effect_order[i];
            ApplyLook(e.scope, e.group, e.key, l);
        }
        break;
    case Kind::ModePrev:
    case Kind::ModeNext:
    case Kind::ModeName:
        if (const auto* d = FindDevice(e.key); d && !d->modes.empty()) {
            int n = int(d->modes.size());
            int mode = ((std::max(d->mode, 0) + (delta > 0 ? 1 : -1)) % n + n) % n;
            engine.SetDeviceMode(e.key, mode);
            for (auto& dv : status.devices)
                if (dv.key == e.key)
                    dv.mode = mode;
            Changed(true);
        }
        break;
    default:
        break;
    }
}

bool LightingPanel::Wheel(float x, float y, int delta)
{
    int hit = HitTest(x, y);
    if (hit < 0 || (elements[hit].kind != Kind::Slider && elements[hit].kind != Kind::Saturation) || !elements[hit].enabled)
        return false;
    wheel_accum += delta;
    int steps = wheel_accum / WHEEL_DELTA;
    if (steps == 0)
        return true;
    wheel_accum -= steps * WHEEL_DELTA;
    Step(elements[hit], steps * 5);
    return true;
}

//---------------------------------------------------------------------------
// Keyboard

std::vector<int> LightingPanel::Focusable() const
{
    std::vector<int> list;
    for (int i = 0; i < int(elements.size()); i++) {
        const auto& e = elements[i];
        // (the mode name and the arrows are one stop: the name)
        if (e.interactive && e.enabled && e.kind != Kind::ModePrev && e.kind != Kind::ModeNext && e.kind != Kind::PalettePrev
            && e.kind != Kind::PaletteNext)
            list.push_back(i);
    }
    return list;
}

int LightingPanel::FocusCount() const
{
    return int(Focusable().size());
}

void LightingPanel::SetFocus(int index, bool show)
{
    if (focus == index && show_focus == show)
        return;
    if (focus != index)
        pressed_stop = -1;
    focus = index;
    show_focus = show;
}

D2D1_RECT_F LightingPanel::FocusRect(int index) const
{
    auto list = Focusable();
    if (index < 0 || index >= int(list.size()))
        return {};
    return elements[list[index]].rect;
}

void LightingPanel::KeyActivate(int index)
{
    auto list = Focusable();
    if (index < 0 || index >= int(list.size()))
        return;
    Element e = elements[list[index]];
    if (e.kind == Kind::Slider || e.kind == Kind::Hue || e.kind == Kind::Saturation)
        return;
    key_press = true;
    pressed_stop = e.kind == Kind::Button ? index : -1;
    Activate(e);
    key_press = false;
}

bool LightingPanel::KeyMenu(int index)
{
    auto list = Focusable();
    if (index < 0 || index >= int(list.size()))
        return false;
    if (elements[list[index]].kind == Kind::CustomSlot)
        SlotMenu(elements[list[index]]);
    else if (elements[list[index]].kind == Kind::More)
        ZoneMenu(elements[list[index]]);
    else
        return false;
    return true;
}

bool LightingPanel::KeyDelete(int index)
{
    auto list = Focusable();
    if (index < 0 || index >= int(list.size()) || elements[list[index]].kind != Kind::CustomSlot)
        return false;
    SetSlot(elements[list[index]].index, std::nullopt);
    return true;
}

bool LightingPanel::KeyStep(int index, int delta)
{
    auto list = Focusable();
    if (index < 0 || index >= int(list.size()))
        return false;
    Element e = elements[list[index]];
    switch (e.kind) {
    case Kind::Slider:
    case Kind::Hue:
    case Kind::Saturation:
        Step(e, delta);
        return true;
    case Kind::Effect:
    case Kind::ModeName:
        Step(e, delta);
        return true;
    case Kind::PaletteName:
        StepPalette(delta);
        return true;
    default:
        return false;
    }
}

//---------------------------------------------------------------------------
// Screen readers

/// What a control belongs to, by name: a group, a device, a device's zone ("" for the main look)
std::wstring LightingPanel::WhoFor(const Element& e) const
{
    if (e.scope == Scope::Group)
        return lighting::GroupName(e.group);
    for (const auto& d : status.devices) {
        if (e.scope == Scope::Device && d.key == e.key)
            return d.name;
        for (const auto& z : d.zones)
            if (e.scope == Scope::Zone && z.key == e.key)
                return d.zones.size() == 1 ? d.name : d.name + L", " + z.name;
    }
    return {};
}

std::vector<reader::Item> LightingPanel::Describe() const
{
    using reader::Role;
    std::vector<reader::Item> items;
    const auto stops = Focusable();
    for (int i = 0; i < int(elements.size()); i++) {
        const Element& e = elements[i];
        auto at = std::find(stops.begin(), stops.end(), i);
        // (a device that can't be driven has no control, only its name and why)
        bool only_named = e.kind == Kind::Name && e.scope == Scope::Device && !e.enabled;
        if (at == stops.end() && e.kind != Kind::Notice && !only_named)
            continue;
        reader::Item item;
        item.rect = e.rect;
        item.enabled = e.enabled;
        item.stop = at == stops.end() ? -1 : int(at - stops.begin());
        item.id = L"l" + std::to_wstring(int(e.kind)) + L"." + std::to_wstring(int(e.scope)) + L"." + std::to_wstring(int(e.group))
            + L"." + std::to_wstring(int(e.field)) + L"." + std::to_wstring(e.index) + L"." + std::to_wstring(int(e.action)) + L"."
            + std::wstring(e.key.begin(), e.key.end());
        const Look look = LookOf(e.scope, e.group, e.key);
        const std::wstring who = WhoFor(e);
        const std::wstring of = who.empty() ? L"" : L", " + who;
        // (the line under a group's or a device's name)
        auto caption = [&] {
            for (const auto& c : elements)
                if (c.kind == Kind::Caption && c.scope == e.scope && c.group == e.group && c.key == e.key && !c.text.empty())
                    return L", " + c.text;
            return std::wstring();
        };
        auto percent = [&](float fraction) { item.number = std::clamp(int(std::lround(fraction * 100.f)), 0, 100); };
        const uint32_t edited = Edited(e, look);
        switch (e.kind) {
        case Kind::Name:
            item.role = Role::Text;
            item.enabled = true;
            item.name = e.text + caption();
            break;
        case Kind::Notice:
            item.role = Role::Text;
            item.name = e.text;
            break;
        case Kind::Chevron:
            item.role = Role::Fold;
            item.name = who + L" devices";
            item.on = e.on;
            break;
        case Kind::Toggle:
            item.role = Role::Switch;
            item.name = e.scope == Scope::Master ? std::wstring(L"All lighting") : who + (e.scope == Scope::Zone ? L"" : caption());
            item.on = e.on;
            break;
        case Kind::Slider:
            item.role = Role::Slider;
            switch (e.field) {
            case Field::Speed:
                item.name = (lighting::IsMusic(look.effect) ? T(L"Reaction") : L"Speed") + of;
                item.number = look.speed;
                item.low = 1;
                break;
            case Field::Backlight:
                item.name = L"Backlight";
                item.number = backlight;
                break;
            case Field::HeatCool:
            case Field::HeatHot:
                item.name = (e.field == Field::HeatCool ? L"First color at" : L"Second color at") + of;
                item.number = e.field == Field::HeatCool ? heat_range.cool : heat_range.hot;
                item.low = lighting::heat_min_celsius;
                item.high = lighting::heat_max_celsius;
                item.value = std::to_wstring(item.number) + L" °C";
                break;
            default:
                item.name = L"Brightness" + (of.empty() ? L", all lighting" : of);
                item.number = look.brightness;
                break;
            }
            break;
        case Kind::ColorDot:
            item.role = Role::Fold;
            item.name = L"Color and effect" + of;
            item.on = e.on;
            break;
        case Kind::ColorPick:
            item.role = Role::Choice;
            item.name = e.text + of;
            item.on = OnSecond(e, look) == (e.index == 1);
            break;
        case Kind::Swatch:
        case Kind::PaletteColor:
        case Kind::CustomSlot:
            {
                std::optional<uint32_t> color = e.kind == Kind::Swatch ? std::optional(swatches[e.index])
                    : e.kind == Kind::PaletteColor                      ? std::optional(palettes[std::max(palette, 1) - 1].colors[e.index])
                                                                        : custom_colors[e.index];
                const std::wstring place = std::to_wstring(e.index + 1);
                if (!color) {
                    item.role = Role::Button;
                    item.name = L"Save the current color in slot " + place + of;
                    break;
                }
                item.role = Role::Choice;
                item.on = UsesColor(look.effect) && edited == *color;
                item.name = (e.kind == Kind::Swatch ? L"Color " + reader::ColorName(*color)
                             : e.kind == Kind::CustomSlot
                                 ? L"Saved color " + place + L", " + reader::ColorName(*color)
                                 : palettes[std::max(palette, 1) - 1].name + std::wstring(L" color ") + place + L", " + reader::ColorName(*color))
                    + of;
            }
            break;
        case Kind::PaletteName:
            item.role = Role::Button;
            item.name = L"Color set" + of;
            item.value = e.text;
            break;
        case Kind::Hue:
            item.role = Role::Slider;
            item.name = L"Hue" + of;
            percent(std::max(0.f, ColorHue(TintOf(e, edited).base)));
            item.value = reader::ColorName(edited);
            break;
        case Kind::Saturation:
            item.role = Role::Slider;
            item.name = L"Saturation" + of;
            percent(TintOf(e, edited).amount);
            break;
        case Kind::Effect:
            item.role = Role::Choice;
            item.name = L"Effect " + e.text + of;
            item.on = look.effect == lighting::effect_order[e.index];
            break;
        case Kind::HeatSource:
            item.role = Role::Choice;
            item.name = L"Heat follows the " + e.text + of;
            item.on = (heat_source == lighting::HeatSource::Cpu) == (e.index == 1);
            break;
        case Kind::ModeName:
            item.role = Role::Button;
            item.name = L"Built-in mode" + of;
            item.value = e.text;
            break;
        case Kind::More:
            item.role = Role::Button;
            item.name = L"More options" + of;
            break;
        default:
            item.role = Role::Button;
            item.name = e.text;
            break;
        }
        items.push_back(std::move(item));
    }
    return items;
}
