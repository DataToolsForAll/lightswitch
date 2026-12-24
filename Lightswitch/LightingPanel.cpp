// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "LightingPanel.hpp"
#include "Lang.hpp"
#include "LangUse.hpp"
#include "lighting/LookAdoption.hpp"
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
using namespace color_tools;

static constexpr float pad_x = 16.f;
static constexpr float thumb_outer = 10.f;
static constexpr float toggle_w = 40.f, toggle_h = 20.f;

static constexpr int num_effects = int(std::size(lighting::effect_order));
static constexpr int effects_per_row = 3;

static constexpr wchar_t glyph_chevron_right[] = L"";
static constexpr wchar_t glyph_chevron_down[] = L"";
static constexpr wchar_t glyph_chevron_left[] = L"";
static constexpr wchar_t glyph_brightness[] = L"";
static constexpr wchar_t glyph_lightbulb[] = L"";
static constexpr wchar_t glyph_warning[] = L"";
static constexpr wchar_t glyph_more[] = L"\uE712";
static constexpr wchar_t glyph_follow[] = L"\uE7A7"; // (Undo: an arrow back)
static constexpr wchar_t glyph_info[] = L"";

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

/// "40 °C"
static std::wstring Celsius(int degrees)
{
    return lang::Fill(T(L"%1 °C"), { std::to_wstring(degrees) });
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
                                               DWRITE_FONT_STRETCH_NORMAL, 12.f, lang::Locale(), &fmt_wrap))) {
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
    for (const auto& d : status.devices)
        for (const auto& z : d.zones)
            zones_shown[FoldId(z.group, d.key)] = on;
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

const ZoneView* LightingPanel::SoleZone(Group group) const
{
    const ZoneView* sole = nullptr;
    for (const auto& d : status.devices) {
        if (d.zones.empty() && d.group == group)
            return nullptr; // (its zones aren't known yet)
        for (const auto& z : d.zones)
            if (z.group == group && !z.backlight) {
                if (sole)
                    return nullptr;
                sole = &z;
            }
    }
    return sole;
}

void LightingPanel::Unite(Scope& scope, Group& group, std::string& key) const
{
    if (scope != Scope::Zone)
        return;
    const auto* z = FindZone(key);
    if (z && SoleZone(z->group) == z) {
        scope = Scope::Group;
        group = z->group;
        key.clear();
    }
}

void LightingPanel::DropSoleZoneLook(Group group)
{
    const auto* sole = SoleZone(group);
    if (!sole || !sole->look)
        return;
    const std::string key = sole->key;
    for (auto& d : status.devices)
        for (auto& z : d.zones)
            if (z.key == key)
                z.look.reset();
    engine.SetZoneLook(key, std::nullopt);
}

Look LightingPanel::LookOf(Scope scope, Group group, const std::string& key) const
{
    switch (scope) {
    case Scope::Group:
        // (a look its sole zone was given, before there was one for both, is what shows)
        if (const auto* sole = SoleZone(group); sole && sole->look)
            return LookOf(Scope::Zone, group, sole->key);
        return group_looks[int(group)] ? lighting::adoption::Over(*group_looks[int(group)], main_look) : main_look;
    case Scope::Zone:
        if (const auto* z = FindZone(key)) {
            const auto& own = group_looks[int(z->group)];
            const Look parent = own ? lighting::adoption::Over(*own, main_look) : main_look;
            return z->look ? lighting::adoption::Over(*z->look, parent) : parent;
        }
        return main_look;
    default:
        return main_look;
    }
}

std::string LightingPanel::FoldId(Group group, const std::string& device)
{
    return std::to_string(int(group)) + "|" + device;
}

bool LightingPanel::ZonesShown(Group group, const DeviceView& device) const
{
    if (auto it = zones_shown.find(FoldId(group, device.key)); it != zones_shown.end())
        return it->second;
    return std::count_if(device.zones.begin(), device.zones.end(), [&](const ZoneView& z) { return z.group == group; }) <= 4;
}

/// Whether two looks light a zone differently (a color an effect doesn't use doesn't count)
static bool LooksDiffer(const Look& a, const Look& b)
{
    return a.effect != b.effect || a.brightness != b.brightness || (UsesColor(a.effect) && a.color != b.color)
        || (lighting::UsesTwoColors(a.effect) && a.color2 != b.color2) || (HasSpeed(a.effect) && a.speed != b.speed);
}

bool LightingPanel::Differs(Scope scope, Group group, const std::string& for_key) const
{
    std::string key = for_key;
    Unite(scope, group, key);
    if (scope == Scope::Group) {
        if (LooksDiffer(LookOf(Scope::Group, group, {}), main_look))
            return true;
        return std::any_of(status.devices.begin(), status.devices.end(),
                           [&](const DeviceView& d) { return Differs(Scope::Device, group, d.key); });
    }
    if (scope == Scope::Device) {
        const auto* d = FindDevice(key);
        return d && std::any_of(d->zones.begin(), d->zones.end(),
                                [&](const ZoneView& z) { return z.group == group && z.look && LooksDiffer(LookOf(Scope::Zone, group, z.key),
                                                                                                          LookOf(Scope::Group, group, {})); });
    }
    const auto* z = scope == Scope::Zone ? FindZone(key) : nullptr;
    return z && z->look && LooksDiffer(LookOf(Scope::Zone, z->group, key), LookOf(Scope::Group, z->group, {}));
}

bool LightingPanel::ColorsInside(Group group) const
{
    if (HasOwnColors(Scope::Group, group, {}))
        return true;
    for (const auto& d : status.devices)
        for (const auto& z : d.zones)
            if (z.group == group && !z.backlight && HasOwnColors(Scope::Zone, group, z.key) && Differs(Scope::Zone, group, z.key))
                return true;
    return false;
}

std::string LightingPanel::Differing() const
{
    std::string lines;
    for (int g = 0; g < lighting::GroupCount; g++)
        lines += Differs(Scope::Group, Group(g), {}) ? '1' : '0';
    for (const auto& d : status.devices)
        for (const auto& z : d.zones)
            lines += Differs(Scope::Zone, z.group, z.key) ? '1' : '0';
    return lines;
}

void LightingPanel::FollowMain(Scope scope, Group group, const std::string& for_key)
{
    std::string key = for_key;
    Unite(scope, group, key);
    if (scope == Scope::Group) {
        group_looks[int(group)].reset();
        engine.SetGroupLook(group, std::nullopt);
    }
    for (auto& d : status.devices)
        for (auto& z : d.zones)
            if (z.look && z.group == group && (scope == Scope::Group || (scope == Scope::Device && d.key == key) || (scope == Scope::Zone && z.key == key))) {
                z.look.reset();
                engine.SetZoneLook(z.key, std::nullopt);
            }
    Changed(true);
}

bool LightingPanel::HasOwnLook(Scope scope, Group group, const std::string& for_key) const
{
    std::string key = for_key;
    Unite(scope, group, key);
    if (scope == Scope::Group) {
        const auto* sole = SoleZone(group);
        return group_looks[int(group)] || (sole && sole->look);
    }
    const auto* z = scope == Scope::Zone ? FindZone(key) : nullptr;
    return z && z->look;
}

bool LightingPanel::HasOwnColors(Scope scope, Group group, const std::string& for_key) const
{
    std::string key = for_key;
    Unite(scope, group, key);
    if (scope == Scope::Group) {
        const auto* sole = SoleZone(group);
        return (group_looks[int(group)] && !group_looks[int(group)]->level_only) || (sole && sole->look && !sole->look->level_only);
    }
    const auto* z = FindZone(key);
    return z && z->look && !z->look->level_only;
}

void LightingPanel::ApplyLevel(Scope scope, Group group, const std::string& for_key, int percent)
{
    std::string key = for_key;
    Unite(scope, group, key);
    Look look = LookOf(scope, group, key);
    if (look.brightness == percent)
        return;
    look.brightness = percent;
    if ((scope != Scope::Group && scope != Scope::Zone) || HasOwnColors(scope, group, key)) {
        ApplyLook(scope, group, key, look);
        return;
    }
    look.level_only = true;
    const std::string differing = Differing();
    bool first = false;
    if (scope == Scope::Group) {
        first = !group_looks[int(group)];
        group_looks[int(group)] = look;
        engine.SetGroupLevel(group, percent);
        DropSoleZoneLook(group);
    } else {
        for (auto& d : status.devices)
            for (auto& z : d.zones)
                if (z.key == key) {
                    first |= !z.look;
                    z.look = look;
                }
        engine.SetZoneLevel(key, percent);
    }
    Changed(first || Differing() != differing);
}

void LightingPanel::ApplyLook(Scope scope, Group group, const std::string& for_key, const Look& new_look)
{
    std::string key = for_key;
    Unite(scope, group, key);
    Look before = LookOf(scope, group, key);
    Look look = new_look;
    look.level_only = false;
    const std::string differing = Differing();
    // (its link says "colors" from now on, not "brightness")
    bool relayout = before.level_only || HasSpeed(before.effect) != HasSpeed(look.effect)
        || lighting::UsesTwoColors(before.effect) != lighting::UsesTwoColors(look.effect)
        || (before.effect == Effect::Heat) != (look.effect == Effect::Heat)
        || (status.screen_colors_failed && (before.effect == Effect::Screen) != (look.effect == Effect::Screen))
        || lighting::IsMusic(before.effect) != lighting::IsMusic(look.effect);
    switch (scope) {
    case Scope::Group:
        relayout |= !HasOwnLook(scope, group, key);
        group_looks[int(group)] = look;
        engine.SetGroupLook(group, look);
        DropSoleZoneLook(group);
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
    Changed(relayout || Differing() != differing);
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

/// `text` on one line, in the size of the notices and captions
float LightingPanel::LineWidth(const std::wstring& text)
{
    IDWriteTextLayout* layout = nullptr;
    float w = 0.f;
    if (dwrite && fmt_wrap && SUCCEEDED(dwrite->CreateTextLayout(text.c_str(), UINT32(text.size()), fmt_wrap, 2000.f, 1000.f, &layout))) {
        DWRITE_TEXT_METRICS m = {};
        layout->GetMetrics(&m);
        w = std::ceil(m.width);
        layout->Release();
    }
    return w;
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
        float bw = std::min(right - text_left, 22.f + std::max(7.f * float(button.size()), LineWidth(button)));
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
            e.text = i == 0 ? T(L"First color") : T(L"Second color"); // lang: max 22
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
        name.text = palette == 0 ? T(L"My colors") : T(palettes[palette - 1].name);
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
    constexpr float tile_h = 30.f, tile_gap = 5.f;
    float tile_w = (right - left - tile_gap * (effects_per_row - 1)) / effects_per_row;
    for (int i = 0; i < num_effects; i++) {
        float cx = left + (i % effects_per_row) * (tile_w + tile_gap), cy = y + (i / effects_per_row) * (tile_h + tile_gap);
        Element e { Kind::Effect, D2D1::RectF(cx, cy, cx + tile_w, cy + tile_h), scope, group, key };
        e.index = i;
        e.text = lighting::EffectShortName(lighting::effect_order[i]);
        e.interactive = true;
        elements.push_back(e);
    }
    y += (tile_h + tile_gap) * ((num_effects + effects_per_row - 1) / effects_per_row) + 3.f;
    if (look.effect == Effect::Heat) {
        // What Heat follows (two chips, as the effects), then the range and the reading now
        float source_w = (right - left) / 2;
        const wchar_t* source_names[] = { T(L"GPU"), T(L"CPU") }; // lang: what the lights follow; max 20
        for (int i = 0; i < 2; i++) {
            Element e { Kind::HeatSource, D2D1::RectF(left + source_w * i, y, left + source_w * (i + 1), y + 28.f), scope, group, key };
            e.index = i;
            e.text = source_names[i];
            e.interactive = true;
            elements.push_back(e);
        }
        y += 28.f + 4.f;
        // The two temperatures, each a slider with its value
        const float heat_w = std::clamp(std::max(LineWidth(T(L"First color at")), LineWidth(T(L"Second color at"))) + 2.f, 96.f, 140.f);
        auto heat_row = [&](Field field, const wchar_t* label) {
            elements.push_back({ Kind::Caption, D2D1::RectF(left, y, left + heat_w, y + 32.f), scope, group, key, field, 0, Action::None,
                                 label });
            Element s { Kind::Slider, D2D1::RectF(left + heat_w + 4.f + thumb_outer, y, right - 52.f - thumb_outer, y + 32.f), scope, group,
                        key, field };
            s.interactive = true;
            elements.push_back(s);
            elements.push_back({ Kind::Value, D2D1::RectF(right - 48.f, y, right, y + 32.f), scope, group, key, field });
            y += 32.f;
        };
        heat_row(Field::HeatCool, T(L"First color at")); // lang: a temperature follows, "40 °C"; max 22
        heat_row(Field::HeatHot, T(L"Second color at")); // lang: a temperature follows, "70 °C"; max 22
        const wchar_t* what = heat_source == lighting::HeatSource::Cpu ? T(L"CPU") : T(L"GPU");
        // lang: %1: CPU or GPU; %2: a temperature with its unit
        const wchar_t* now = T(L"%1 now: %2");
        std::wstring text = status.heat_celsius >= 0 ? lang::Fill(now, { what, Celsius(status.heat_celsius) })
            : status.heat_celsius == lighting::heat_not_read ? lang::Fill(now, { what, L"–" }) // (its first reading, or the lights with it are off)
            : heat_source == lighting::HeatSource::Cpu
                ? std::wstring(T(L"No CPU temperature available. It needs the sensor helper, MSI Afterburner or LibreHardwareMonitor."))
                : std::wstring(T(L"No GPU temperature available."));
        float h = NoticeHeight(text, right - left);
        Element note { Kind::Notice, D2D1::RectF(left, y + 2.f, right, y + 2.f + h), scope, group, key };
        note.text = text;
        note.secondary = true;
        elements.push_back(note);
        y += h + 8.f;
    }

    // Screen with no picture to follow: said, since the lights show one plain color then
    if (look.effect == Effect::Screen && status.screen_colors_failed) {
        const std::wstring text = T(L"Windows gives no picture of the main display now, so the lights show this look's color. It is tried again every "
                                    L"two seconds.");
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

    // lang: Reaction: how fast lights that follow the sound change; both: beside a slider; max 16
    const wchar_t* speed_label = lighting::IsMusic(look.effect) ? T(L"Reaction") : T(L"Speed");
    // ("Reaction" is longer than "Speed")
    const float label_w = std::clamp(LineWidth(speed_label) + 2.f, lighting::IsMusic(look.effect) ? 66.f : 50.f, 110.f);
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
        slider_row(Field::Brightness, T(L"Brightness"), glyph_brightness);
    // (Screen follows the display: no speed of its own)
    if (HasSpeed(look.effect))
        slider_row(Field::Speed, speed_label, nullptr);

    // Back to the parent's look
    if (HasOwnLook(scope, group, key)) {
        Scope parent_of = scope;
        Group united_group = group;
        std::string united_key = key;
        Unite(parent_of, united_group, united_key);
        Element link { Kind::Link, D2D1::RectF(left, y, right, y + 22.f), scope, group, key };
        link.action = Action::UseParent;
        link.text = !HasOwnColors(scope, group, key)
            ? (parent_of == Scope::Group ? T(L"Use the main brightness") : T(L"Use the group's brightness"))
            : (parent_of == Scope::Group ? T(L"Use the main colors") : T(L"Use the group's colors"));
        link.interactive = true;
        elements.push_back(link);
        y += 26.f;
    }
    y += 4.f;
}

/// What a zone's "more" button offers: bit 0 identify (it has to be lit), bit 1 the number of
/// LEDs (an addressable header), bit 2 split into parts (a chain of LEDs, or a part of one), bits 3 to 5
/// colors for single keys or LEDs (16: keys; 32: some have one), bit 6 clear those of the whole device
static unsigned ZoneActions(const DeviceView& d, const ZoneView& z)
{
    unsigned keys = lighting::HasKeyColors(d, z) ? 8u | (lighting::HasKeys(d, z) ? 16u : 0u) | (z.key_colors ? 32u : 0u) : 0u;
    if (std::any_of(d.zones.begin(), d.zones.end(), [](const ZoneView& any) { return any.key_colors; }))
        keys |= 64u;
    return (d.can_identify && z.driven ? 1u : 0u) | (z.resizable ? 2u : 0u) | (z.splittable || !z.whole.empty() ? 4u : 0u) | keys;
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
    // (what follows the main look has nothing to go back to)
    auto add_follow = [&](float x, float middle, Scope scope, const std::string& key) {
        Element f { Kind::Follow, D2D1::RectF(x, middle - 12.f, x + 24.f, middle + 12.f), scope, g, key };
        f.interactive = true;
        elements.push_back(f);
    };
    const float lights_w = std::clamp(1.1f * std::max(LineWidth(T(L"Keys")), LineWidth(T(L"LEDs"))) + 14.f, 38.f, 70.f);
    // ("linear", "single" and "matrix" say nothing to most; "3 fans of 40" does)
    auto says_more = [](const std::wstring& layout) { return layout.find_first_of(L"0123456789") != std::wstring::npos; };
    // `counted`: with their number, where nothing else says it
    auto lights_text = [&](const DeviceView& d, const ZoneView& z, bool counted) {
        return lighting::HasKeys(d, z) ? std::wstring(T(L"Keys")) : counted && z.leds ? TN(L"%1 LED|%1 LEDs", z.leds) : std::wstring(T(L"LEDs")); // lang: a small button: a color for each of them; max 8
    };
    auto lights_width = [&](const std::wstring& text) { return std::clamp(1.1f * LineWidth(text) + 14.f, lights_w, 90.f); };
    auto add_lights = [&](float x, float middle, const DeviceView& d, const ZoneView& z, bool counted) {
        const std::wstring text = lights_text(d, z, counted);
        Element k { Kind::Lights, D2D1::RectF(x, middle - 10.f, x + lights_width(text), middle + 10.f), Scope::Zone, g, z.key };
        k.index = lighting::HasKeys(d, z) ? 1 : 0;
        k.text = text;
        k.on = z.key_colors;
        k.interactive = true;
        elements.push_back(k);
        return x;
    };
    const bool group_differs = Differs(Scope::Group, g, {});
    Element name { Kind::Name, D2D1::RectF(name_left, top + 2.f, dot_left - (group_differs ? 32.f : 4.f), top + 22.f), Scope::Group, g };
    name.text = T(lighting::GroupName(g));
    elements.push_back(name);
    std::wstring caption;
    const auto n = static_cast<long long>(members.size());
    if (on == 0)
        caption = TN(L"%1 device · not controlled|%1 devices · not controlled", n); // lang: max 42
    else if (on == n)
        caption = status.master ? TN(L"%1 device · on|%1 devices · on", n) // lang: max 42
                                : TN(L"%1 device · on (lighting off)|%1 devices · on (lighting off)", n); // lang: max 42
    else
        caption = TN(L"%1 device · %2 on|%1 devices · %2 on", n, std::to_wstring(on)); // lang: %2: how many of them are on; max 42
    Element cap { Kind::Caption, D2D1::RectF(name_left, top + 21.f, dot_left - 4.f, top + 37.f), Scope::Group, g };
    cap.text = caption;
    cap.secondary = true;
    elements.push_back(cap);
    if (group_differs)
        add_follow(dot_left - 28.f, cy, Scope::Group, {});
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
        std::wstring line = T(d.state.c_str());
        if (line.empty() && single) {
            const ZoneView& z = *m.zones[0];
            if (z.leds)
                line = TN(L"%1 LED|%1 LEDs", z.leds) + (!says_more(z.layout) ? std::wstring() : std::wstring(L" · ") + T(z.layout.c_str()));
            else if (z.resizable)
                line = T(L"Set its LED count with the … button"); // lang: … is what the button shows; max 44
        }
        if (line.empty() && !single && !m.zones.empty())
            line = TN(L"%1 zone|%1 zones", static_cast<long long>(m.zones.size())); // lang: a part of a device with lights of its own
        if (!d.vendor_app.empty() && d.state.empty())
            line = lang::Fill(T(L"%1 · %2 is running"), { line, d.vendor_app }); // lang: %1: "24 LEDs"; %2: a program's name
        float left = pad_x + 24.f;
        float drow = 42.f;
        float dcy = y + drow / 2;
        float dtog_left = right - toggle_w;
        float ddot_left = dtog_left - 34.f;
        unsigned dacts = single ? ZoneActions(d, *m.zones[0]) : 0;
        // Several zones: they can be put away (a line of the device in each group its zones are in)
        const bool folds = !single && !m.zones.empty() && std::any_of(m.zones.begin(), m.zones.end(), [](const ZoneView* z) { return !z->backlight; });
        const bool open = !folds || ZonesShown(g, d);
        const bool device_differs = single ? Differs(Scope::Zone, g, m.zones[0]->key) : Differs(Scope::Device, g, d.key);
        float dtext_right = (single ? ddot_left : dtog_left) - 6.f - (dacts ? 28.f : 0.f);
        if (device_differs) {
            // (over the group's where the line has no color dot)
            dtext_right = single ? dtext_right - 26.f : dtog_left - 66.f;
            add_follow(dtext_right + 2.f, dcy, single ? Scope::Zone : Scope::Device, single ? m.zones[0]->key : d.key);
        }
        /* "Keys" or "LEDs" beside the name: a color for each, where there is more than one. Where the
         * name leaves no room it gives way. */
        if (single && lighting::HasKeyColors(d, *m.zones[0])) {
            const float text_w = 1.3f * std::max(LineWidth(d.name), 0.8f * LineWidth(line));
            dtext_right = add_lights(std::min(left + text_w + 10.f, dtext_right - lights_w), dcy, d, *m.zones[0], false) - 4.f;
        }
        if (folds) {
            Element fold { Kind::Chevron, D2D1::RectF(pad_x, dcy - 10.f, pad_x + 20.f, dcy + 10.f), Scope::Device, g, d.key };
            fold.interactive = true;
            fold.on = open;
            elements.push_back(fold);
        }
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
            // (the arrows start where the label ends)
            const wchar_t* mode_label = T(L"Built-in mode"); // lang: a label before the name of one of the device's own effects; max 20
            float mode_w = std::clamp(LineWidth(mode_label) + 2.f, 84.f, 130.f);
            elements.push_back({ Kind::Caption, D2D1::RectF(left, y, left + mode_w, y + mrow), Scope::Device, g, d.key, Field::None, 0,
                                 Action::None, mode_label, true, false, false, true });
            Element prev { Kind::ModePrev, D2D1::RectF(left + mode_w + 6.f, mcy - 12.f, left + mode_w + 30.f, mcy + 12.f), Scope::Device, g, d.key };
            prev.interactive = true;
            elements.push_back(prev);
            Element mn { Kind::ModeName, D2D1::RectF(left + mode_w + 32.f, y, right - 30.f, y + mrow), Scope::Device, g, d.key };
            mn.text = d.modes[mode];
            mn.interactive = true;
            elements.push_back(mn);
            Element next { Kind::ModeNext, D2D1::RectF(right - 26.f, mcy - 12.f, right - 2.f, mcy + 12.f), Scope::Device, g, d.key };
            next.interactive = true;
            elements.push_back(next);
            y += mrow;
        }
        if (single || !open)
            continue;
        for (const ZoneView* zp : m.zones) {
            const ZoneView& z = *zp;
            float zleft = left + 16.f;
            float zrow = 30.f, zcy = y + zrow / 2;
            float ztog_left = right - toggle_w;
            float zdot_left = ztog_left - 32.f;
            std::wstring zcap = z.leds ? std::to_wstring(z.leds) : (z.backlight ? L"" : L"—");
            const bool lights = lighting::HasKeyColors(d, z); // (its button says how many there are)
            float cap_w = z.backlight || lights ? 0.f : 44.f;
            unsigned zacts = ZoneActions(d, z);
            float zmore_left = zdot_left - 4.f - 24.f;
            float cap_right = (zacts ? zmore_left : zdot_left) - 4.f;
            if (zacts) {
                Element mo { Kind::More, D2D1::RectF(zmore_left, zcy - 12.f, zmore_left + 24.f, zcy + 12.f), Scope::Zone, g, z.key };
                mo.index = int(zacts);
                mo.interactive = true;
                elements.push_back(mo);
            }
            float zname_right = cap_right - cap_w;
            if (!z.backlight && Differs(Scope::Zone, g, z.key)) {
                zname_right -= 26.f;
                add_follow(zname_right + 2.f, zcy, Scope::Zone, z.key);
            }
            if (lights)
                zname_right = add_lights(std::min(zleft + 1.2f * LineWidth(z.name) + 10.f, zname_right - lights_width(lights_text(d, z, true))), zcy, d, z, true) - 4.f;
            Element zn { Kind::Name, D2D1::RectF(zleft, y, zname_right, y + zrow), Scope::Zone, g, z.key };
            zn.text = z.name;
            zn.secondary = true; // zones in the lighter weight
            elements.push_back(zn);
            if (cap_w > 0.f) {
                Element zc { Kind::Caption, D2D1::RectF(cap_right - cap_w, y, cap_right, y + zrow), Scope::Zone, g, z.key };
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
        AddNotice(y,
                  lights_seen ? T(L"No lighting devices found so far; any that turn up appear here. Display and Audio work without them.")
                              : T(L"No lighting devices found so far. When one turns up, it appears here with its colors, effects and scenes. "
                                  L"Display and Audio work without one."),
                  false, Action::Rescan, T(L"Rescan")); // lang: a button: look for devices again
    if (status.openrgb_hint)
        AddNotice(y,
                  status.openrgb_install_failed
                      ? std::wstring(T(L"OpenRGB was not installed. Check your internet connection and try again, or get it from openrgb.org."))
                      // lang: %1: names: "ASUS, RGB memory"
                      : lang::Fill(T(L"The free program OpenRGB isn't installed. It may be able to control the lighting on hardware found here: %1."),
                                   { status.openrgb_hint_text }),
                  false, Action::InstallOpenRGB, T(L"Install OpenRGB"));
    else if (status.openrgb_restarting)
        AddNotice(y, status.openrgb_status, false); // (how far the restart is)
    else if (status.openrgb_unresponsive) {
        if (status.OpenRgbRowShown())
            AddNotice(y, T(L"OpenRGB stopped responding. Restart it with the button below."), true); // (the page's own, above the bottom bar)
        else
            AddNotice(y, T(L"OpenRGB stopped responding. Restart it yourself."), true);
    }
    else if (status.openrgb_installed && !status.openrgb_connected && !status.openrgb_service && status.openrgb_too_old)
        AddNotice(y,
                  T(L"This OpenRGB version can't be limited to this PC, so Lightswitch won't start it. "
                    L"Update OpenRGB, or start its server yourself."),
                  true);
    else if (status.openrgb_installed && !status.openrgb_connected && !status.openrgb_service)
    {
        // (Lightswitch starts it once; a copy that ended since is started with the button)
        bool starting = status.master && status.openrgb_autostarting;
        AddNotice(y, starting ? T(L"Starting OpenRGB for motherboard, memory and other lighting…")
                              : T(L"OpenRGB is installed but not running. Start it to control motherboard, memory and other lighting."),
                  false, starting ? Action::None : Action::StartOpenRGB, T(L"Start OpenRGB"));
    }
    if (status.openrgb_all_networks)
        AddNotice(y,
                  T(L"OpenRGB's server is open to your network, not just this PC, so other devices can connect to it "
                    L"unless a firewall blocks port 6742. To change this, set the SDK server host in OpenRGB. "
                    L"Lightswitch still uses it."),
                  true);
    /* (the advice ends in "then press Rescan": the button is right there; for a program
     * "Close them" closes, the button closes it) */
    if (status.conflicts.size() > 1) {
        // (said one by one they would push the switch and the colors out of sight)
        std::vector<std::wstring> names;
        for (const auto& c : status.conflicts)
            names.push_back(c.app);
        AddNotice(y,
                  // lang: %1: programs: "Lian Li L-Connect, Alienware Command Center"
                  lang::Fill(T(L"These programs are running and may control devices listed here: %1. Lighting setup says what to do about each."),
                             { lang::List(names) }),
                  true, Action::Setup, T(L"Lighting setup…"));
    }
    for (const auto& c : status.conflicts) {
        if (status.conflicts.size() > 1)
            break;
        // lang: %1: a program; %2: what it controls: "Corsair devices, and Corsair memory and coolers"; %3: whole sentences
        const wchar_t* says = c.windowless ? T(L"%1 runs as background services (no window to quit) and may control %2. %3")
                                           : T(L"%1 is running and may control %2. %3"); // lang: as the one before
        std::wstring text = lang::Fill(says, { c.app, T(c.holds.c_str()), T(c.advice.c_str()) });
        if (!c.closable) {
            AddNotice(y, text, true, Action::Rescan, T(L"Rescan"));
            // (several notices may have this button: the keyboard's place tells them apart by it)
            elements.back().index = 1 + int(c.program);
        }
        else {
            AddNotice(y, text, true, status.closing ? Action::None : Action::ClosePrograms,
                      c.several ? T(L"Close them") : T(L"Close it")); // lang: a button; it: another lighting program
            // (the button closes this notice's program only)
            if (!status.closing && !elements.empty() && elements.back().action == Action::ClosePrograms)
                elements.back().index = int(c.program);
        }
    }
    if (status.closing)
        AddNotice(y, T(L"Closing the other lighting programs…"), false);
    else if (!status.close_result.empty())
        AddNotice(y, status.close_result, false);
    if (status.dynamic_lighting && lamp_devices > 0)
        AddNotice(y,
                  TN(L"Windows Dynamic Lighting controls %1 device, so Lightswitch leaves it alone.|"
                     L"Windows Dynamic Lighting controls %1 devices, so Lightswitch leaves them alone.",
                     static_cast<long long>(lamp_devices)),
                  false, Action::DynamicLightingSettings, T(L"Open Dynamic Lighting settings"));
    if (!status.devices.empty() && !any_on) {
        // All at once, where there are several and no other program is in the way
        size_t n = lighting::WhatSwitchesOn(status.devices).devices;
        bool all = n > 1 && status.conflicts.empty();
        AddNotice(y,
                  all ? T(L"Each device keeps its own lighting until you switch it on: all at once here, or one by one below.")
                      : T(L"Switch on a device to control it. Until then, each device keeps its own lighting."),
                  false, all ? Action::SwitchOnAll : Action::None, T(L"Switch on all")); // lang: a button: all devices
    }
    else if (any_on && !status.master)
        AddNotice(y, T(L"Lighting is off, so switched-on devices are dark. Quitting Lightswitch hands them back to their own software."), false);

    // ---- The master card: switch, brightness, the main look
    const size_t before_card = elements.size();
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
    const wchar_t* scenes_text = T(L"Scenes…"); // lang: opens the menu of saved lighting; max 16
    float scenes_w = std::clamp(LineWidth(scenes_text) + 4.f, 66.f, 130.f);
    /* Everything back to the main look, beside them. Greyed while nothing differs; right after it
     * was pressed it is the way back. */
    const bool match_undo = engine.MatchUndoable();
    const wchar_t* match_text = match_undo ? T(L"Undo") : T(L"Match all"); // lang: a button; max 14
    const float match_right = scenes_right - scenes_w - 12.f;
    const float match_w = std::clamp(1.2f * std::max(LineWidth(T(L"Match all")), LineWidth(T(L"Undo"))) + 6.f, 40.f, 120.f); // (measured in a smaller font)
    const bool match_fits = !status.devices.empty() && match_right - match_w > inner_left + 26.f + 1.25f * LineWidth(T(L"Lighting"));
    Element name { Kind::Name, D2D1::RectF(inner_left + 26.f, y, (match_fits ? match_right - match_w : scenes_right - scenes_w) - 4.f, y + 26.f),
                   Scope::Master };
    name.text = T(L"Lighting");
    elements.push_back(name);
    if (match_fits) {
        Element match { Kind::Link, D2D1::RectF(match_right - match_w, y, match_right, y + 26.f) };
        match.action = match_undo ? Action::UndoMatch : Action::MatchAll;
        match.text = match_text;
        match.secondary = true; // right-aligned
        match.enabled = match_undo || Differing().find('1') != std::string::npos;
        match.interactive = match.enabled;
        elements.push_back(match);
    }
    Element scenes { Kind::Link, D2D1::RectF(scenes_right - scenes_w, y, scenes_right, y + 26.f) };
    scenes.action = Action::Presets;
    scenes.text = scenes_text;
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
    if (status.devices.empty() && !lights_seen) {
        // Never a light on this PC: nothing the card could change (the notice above says when it comes)
        elements.resize(before_card);
        y = card_top;
    }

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
    setup.text = T(L"Lighting setup…"); // lang: max 28
    setup.interactive = true;
    elements.push_back(setup);
    if (callbacks.move_back) {
        Element back { Kind::Link, D2D1::RectF(half, y, right, y + 24.f) };
        back.action = Action::MoveBack;
        back.text = T(L"Back into Lightswitch"); // lang: puts the page back into the main window; max 28
        back.secondary = true; // (right-aligned)
        back.interactive = true;
        elements.push_back(back);
    }
    // The lights on the home network: at the right of that line, or under it where that place is taken
    if (callbacks.open_smart_lights) {
        if (callbacks.move_back)
            y += 24.f;
        else
            elements.back().rect.right = (pad_x + right) / 2;
        bool any = std::any_of(status.devices.begin(), status.devices.end(),
                               [](const DeviceView& d) { return d.backend == lighting::Backend::Network; });
        Element smart { Kind::Link, D2D1::RectF(callbacks.move_back ? pad_x : (pad_x + right) / 2, y, right, y + 24.f) };
        smart.action = Action::SmartLights;
        smart.text = any ? T(L"Smart lights…") : T(L"Find smart lights…");
        smart.secondary = !callbacks.move_back;
        smart.interactive = true;
        elements.push_back(smart);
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
    // A circle or bar blended from one color to another, left to right or (`up`) bottom to top
    auto blend = [&](const D2D1_RECT_F& r, float radius, uint32_t from, uint32_t to, bool up) {
        D2D1_GRADIENT_STOP s[2] = { { 0.f, UiRGB(from) }, { 1.f, UiRGB(to) } };
        ID2D1GradientStopCollection* ramp = nullptr;
        ID2D1LinearGradientBrush* b = nullptr;
        auto props = up ? D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, r.bottom), D2D1::Point2F(0, r.top))
                        : D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, 0), D2D1::Point2F(r.right, 0));
        if (SUCCEEDED(ui.rt->CreateGradientStopCollection(s, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &ramp))
            && SUCCEEDED(ui.rt->CreateLinearGradientBrush(&props, nullptr, ramp, &b))) {
            auto rr = D2D1::RoundedRect(r, radius, radius);
            ui.rt->FillRoundedRectangle(&rr, b);
        }
        if (b)
            b->Release();
        if (ramp)
            ramp->Release();
    };
    // What an effect does, 12 wide and high around x, cy
    auto effect_icon = [&](float x, float cy, Effect effect, const Look& look) {
        const auto edge = UiAlpha(c.text_secondary, 0.6f);
        const auto color = UiRGB(look.color);
        auto box = D2D1::RectF(x - 6.f, cy - 6.f, x + 6.f, cy + 6.f);
        auto bars = [&](std::initializer_list<float> heights, bool two) {
            float left = x - 6.f;
            int i = 0;
            for (float h : heights) {
                auto r = D2D1::RectF(left, cy + 5.5f - h, left + 2.2f, cy + 5.5f);
                ui.FillRound(r, 1.f, two && i >= 2 ? UiRGB(look.color2) : color);
                ui.StrokeRound(r, 1.f, edge, 0.5f);
                left += 3.3f;
                i++;
            }
        };
        switch (effect) {
        case Effect::Breathing: // a glow that comes and goes
            ui.FillCircle(x, cy, 6.f, UiAlpha(color, 0.25f));
            ui.FillCircle(x, cy, 4.2f, UiAlpha(color, 0.5f));
            ui.FillCircle(x, cy, 2.4f, color);
            ui.StrokeCircle(x, cy, 6.f, UiAlpha(c.text_secondary, 0.35f));
            break;
        case Effect::ColorCycle: // one color after the other
            ui.FillCircle(x, cy - 2.6f, 3.f, UiRGB(0xFF3B30));
            ui.FillCircle(x + 2.9f, cy + 2.4f, 3.f, UiRGB(0x34C759));
            ui.FillCircle(x - 2.9f, cy + 2.4f, 3.f, UiRGB(0x0A84FF));
            break;
        case Effect::Rainbow: // all of them side by side
            if (auto* b = rainbow_brush(box)) {
                auto el = D2D1::Ellipse(D2D1::Point2F(x, cy), 6.f, 6.f);
                ui.rt->FillEllipse(&el, b);
                b->Release();
            }
            ui.StrokeCircle(x, cy, 6.f, edge);
            break;
        case Effect::Gradient: // from one color to the other
            blend(box, 6.f, look.color, look.color2, false);
            ui.StrokeCircle(x, cy, 6.f, edge);
            break;
        case Effect::Heat: // a thermometer
            blend(D2D1::RectF(x - 1.7f, cy - 6.5f, x + 1.7f, cy + 4.f), 1.7f, 0x3AA0FF, 0xFF3B30, true);
            ui.FillCircle(x, cy + 3.6f, 3.1f, UiRGB(0x3AA0FF));
            break;
        case Effect::Screen: // a display
            blend(D2D1::RectF(x - 6.5f, cy - 5.f, x + 6.5f, cy + 3.f), 1.5f, 0x5E5CE6, 0x32D7E0, false);
            ui.StrokeRound(D2D1::RectF(x - 6.5f, cy - 5.f, x + 6.5f, cy + 3.f), 1.5f, c.text_secondary);
            ui.FillRound(D2D1::RectF(x - 3.f, cy + 4.6f, x + 3.f, cy + 5.8f), 0.6f, c.text_secondary);
            break;
        case Effect::Beat: // a pulse
            {
                const D2D1_POINT_2F line[] = { { x - 6.5f, cy + 0.5f }, { x - 3.f, cy + 0.5f }, { x - 1.2f, cy - 5.f },
                                               { x + 1.4f, cy + 5.f }, { x + 3.f, cy + 0.5f }, { x + 6.5f, cy + 0.5f } };
                ui.Color(c.text);
                for (size_t i = 1; i < std::size(line); i++)
                    ui.rt->DrawLine(line[i - 1], line[i], ui.brush, 1.3f);
            }
            break;
        case Effect::Spectrum: // low to high notes
            bars({ 5.f, 10.f, 7.f, 11.f }, true);
            break;
        default:
            ui.FillCircle(x, cy, 6.f, color);
            ui.StrokeCircle(x, cy, 6.f, edge);
            break;
        }
    };
    auto focusable = Focusable();
    int focused = show_focus && focus >= 0 && focus < int(focusable.size()) ? focusable[focus] : -1;

    for (size_t i = 0; i < elements.size(); i++) {
        const auto& e = elements[i];
        if (!ui.InSight(e.rect)) // (a hundred zones may be listed: only those in the window are drawn)
            continue;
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
                ui.Text(e.text, ui.fmt_message, r, !e.enabled ? c.text_disabled : hot ? UiAlpha(c.accent, 0.8f) : c.accent);
            }
            break;
        case Kind::Name:
            if (e.secondary)
                ui.Text(e.text, ui.fmt_message, e.rect, e.enabled ? c.text : c.text_disabled);
            else {
                // (a device's number stays in sight: "Corsair Vengeance… (2)")
                const size_t number = e.scope == Scope::Device ? lighting::NumberAt(e.text) : e.text.size();
                const auto& ink = e.enabled ? c.text : c.text_disabled;
                if (number < e.text.size() && ui.Measure(e.text, ui.fmt_name) + 1.f > e.rect.right - e.rect.left) {
                    const std::wstring end = e.text.substr(number + 1);
                    auto rest = e.rect;
                    rest.right -= ui.Measure(end, ui.fmt_name) + 5.f;
                    ui.Text(e.text.substr(0, number), ui.fmt_name, rest, ink);
                    ui.Text(end, ui.fmt_name, D2D1::RectF(rest.right + 4.f, rest.top, e.rect.right + 1.f, rest.bottom), ink);
                } else {
                    ui.Text(e.text, ui.fmt_name, e.rect, ink);
                }
            }
            break;
        case Kind::Caption:
            {
                // Leading, trimmed: the caption format is trailing, so a layout of the caption's width
                float w = std::min(ui.Measure(e.text, ui.fmt_caption) + 1.f, e.rect.right - e.rect.left);
                bool trailing = e.scope == Scope::Zone && e.field == Field::None; // LED counts line up at the right (a slider's label stays left)
                auto r = trailing ? e.rect : D2D1::RectF(e.rect.left, e.rect.top, e.rect.left + w, e.rect.bottom);
                if (!trailing && ui.Measure(e.text, ui.fmt_caption) + 1.f > e.rect.right - e.rect.left)
                    ui.Text(e.text, ui.fmt_caption, e.rect, c.text_secondary); // (trimmed with an ellipsis)
                else
                    ui.Text(e.text, ui.fmt_caption, r, c.text_secondary);
            }
            break;
        case Kind::Icon:
            ui.Text(e.text, ui.fmt_icon_small, e.rect, e.on ? c.accent : (e.secondary ? c.text_secondary : c.text));
            break;
        case Kind::Lights:
            // (in the accent color while some have a color of their own)
            ui.Button(e.rect, hot, down, true, 5.f);
            ui.Text(e.text, ui.fmt_small, e.rect, e.on ? c.accent : hot ? c.text : c.text_secondary);
            break;
        case Kind::Follow:
            ui.ButtonBack(e.rect, hot, down);
            ui.Text(glyph_follow, ui.fmt_icon_small, e.rect, c.accent);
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
                ui.Text(Celsius(e.field == Field::HeatCool ? heat_range.cool : heat_range.hot), ui.fmt_value, e.rect,
                        c.text);
            else
                ui.Text(std::to_wstring(e.field == Field::Backlight ? backlight : look.brightness), ui.fmt_value, e.rect, c.text);
            break;
        case Kind::ColorDot:
            {
                float x = (e.rect.left + e.rect.right) / 2;
                float r = std::min(e.rect.right - e.rect.left, e.rect.bottom - e.rect.top) / 2;
                ui.ButtonBack(D2D1::RectF(x - r, cy - r, x + r, cy + r), hot || e.on, down, r);
                bool own = e.scope == Scope::Group ? ColorsInside(e.group) : HasOwnColors(e.scope, e.group, e.key);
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
                // A button each, with a small picture of what the effect does in the look's own colors
                bool selected = EffectIndex(look.effect) == e.index;
                ui.Button(e.rect, hot, down);
                if (selected) {
                    ui.FillRound(e.rect, 6.f, UiAlpha(c.accent, 0.16f));
                    ui.StrokeRound(D2D1::RectF(e.rect.left + 0.75f, e.rect.top + 0.75f, e.rect.right - 0.75f, e.rect.bottom - 0.75f), 5.25f,
                                   c.accent, 1.5f);
                }
                constexpr float icon_x = 15.f, text_x = 26.f; // (the picture's middle, and where the name starts)
                effect_icon(e.rect.left + icon_x, cy, lighting::effect_order[e.index], look);
                float text_w = std::min(ui.Measure(e.text, ui.fmt_small) + 1.f, e.rect.right - e.rect.left - text_x - 2.f);
                ui.Text(e.text, ui.fmt_small, D2D1::RectF(e.rect.left + text_x, e.rect.top, e.rect.left + text_x + text_w, e.rect.bottom),
                        c.text);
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
            bool own = HasOwnColors(e.scope, e.group, e.key);
            if (e.scope == Scope::Group && !own && ColorsInside(e.group))
                return T(L"A light in this group has its own color, shown by the small dot. Click to change the group's.");
            if (e.scope == Scope::Group)
                return own ? T(L"This group has its own color, shown by the small dot. Click to change it.") : T(L"Give this group its own color");
            return own ? T(L"This zone has its own color, shown by the small dot. Click to change it.") : T(L"Give this zone its own color");
        }
    case Kind::CustomSlot:
        return custom_colors[e.index]
            ? T(L"Saved color. Click to use it. Middle-click to replace it with the current color, or to clear it if they match. Right-click for more.")
            : T(L"Click to save the current color here");
    case Kind::PalettePrev:
    case Kind::PaletteNext:
    case Kind::PaletteName:
        return T(L"Switch between your saved colors and the built-in palettes");
    case Kind::Hue:
        return T(L"Hue");
    case Kind::Saturation:
        return T(L"Saturation, from white to full color");
    case Kind::More:
        if (e.index & 8)
            return e.index & 16 ? T(L"Identify, color single keys and more") : T(L"Identify, color single LEDs and more");
        return T(L"Identify, set the LED count, or split into parts");
    case Kind::Effect:
        switch (lighting::effect_order[e.index]) {
        case Effect::Gradient:
            return T(L"Blends from the first color to the second along the zone");
        case Effect::Heat:
            return T(L"Changes from the first color to the second as the GPU or CPU heats up");
        case Effect::Screen:
            return T(L"Matches the colors on the main display, left to right along the zone");
        case Effect::Beat:
            return T(L"Pulses with the beat of whatever plays on this PC. Strong beats show the second color.");
        case Effect::Spectrum:
            return T(L"Shows whatever plays on this PC, from low notes in the first color to high notes in the second");
        default:
            return {};
        }
    case Kind::Chevron:
        if (e.scope == Scope::Device)
            return e.on ? T(L"Hide this device's zones") : T(L"Show this device's zones");
        return e.on ? T(L"Hide this group's devices") : T(L"Show this group's devices");
    case Kind::Lights:
        return e.index ? T(L"Color single keys") : T(L"Color single LEDs");
    case Kind::Follow:
        // (a light whose group has a look of its own goes back to that)
        return e.scope != Scope::Group && SoleZone(e.group) == nullptr && LooksDiffer(LookOf(Scope::Group, e.group, {}), main_look)
            ? T(L"Follow the group's color, effect and brightness")
            : T(L"Follow the main color, effect and brightness");
    case Kind::Toggle:
        return e.scope == Scope::Master ? T(L"Turn all lighting on or off") : L"";
    case Kind::Link:
        if (e.action == Action::Presets)
            return T(L"Save the current lighting as a scene, or load a saved one");
        if (e.action == Action::MatchAll)
            return T(L"Give every light the main color, effect and brightness");
        if (e.action == Action::UndoMatch)
            return T(L"Bring back the colors from before “Match all”");
        if (e.action == Action::Setup)
            return T(L"Set LED counts, split headers, restart OpenRGB, open the log or run the self-test");
        if (e.action == Action::SmartLights)
            return T(L"WLED, Philips Hue, Nanoleaf and Govee lights on your home network");
        if (e.action == Action::MoveBack)
            return T(L"Move lighting back into the Lightswitch flyout");
        return {};
    case Kind::ModePrev:
    case Kind::ModeNext:
    case Kind::ModeName:
        return T(L"This device has no per-LED control. Choose one of its built-in modes.");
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

std::string LightingPanel::IdOf(const Element& e) const
{
    Scope scope = e.scope;
    Group group = e.group;
    std::string key = e.key;
    Unite(scope, group, key);
    return EditorId(int(scope), int(group), key);
}

bool LightingPanel::OnSecond(const Element& e, const Look& look) const
{
    return lighting::UsesTwoColors(look.effect) && on_second.count(IdOf(e)) != 0;
}

void LightingPanel::SetEdited(const Element& e, Look& look, uint32_t color) const
{
    (OnSecond(e, look) ? look.color2 : look.color) = color;
    if (!UsesColor(look.effect)) // (a color was chosen: show it)
        look.effect = Effect::Static;
}

std::string LightingPanel::MemoId(const Element& e) const
{
    std::string id = IdOf(e);
    return OnSecond(e, LookOf(e.scope, e.group, e.key)) ? id + "|2" : id;
}

LightingPanel::Tint LightingPanel::TintOf(const Element& e, uint32_t color) const
{
    // What this editor made the color from
    auto it = tint_memo.find(MemoId(e));
    if (it != tint_memo.end() && it->second.color == color)
        return it->second.tint;
    return FindTint(color, custom_colors);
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
    else if (choice == 4 && callbacks.key_colors)
        callbacks.key_colors(e.key);
    else if (choice == 5)
        ClearKeyColors(e.key);
    Changed(false);
}

/// No key or LED of the zone's device keeps a color of its own
void LightingPanel::ClearKeyColors(const std::string& zone_key)
{
    for (const auto& d : status.devices) {
        if (std::none_of(d.zones.begin(), d.zones.end(), [&](const ZoneView& z) { return z.key == zone_key; }))
            continue;
        std::vector<std::string> wholes;
        for (const auto& z : d.zones)
            if (z.key_colors)
                wholes.push_back(z.whole.empty() ? z.key : z.whole);
        for (const auto& key : wholes)
            engine.SetKeyColors(key, {});
        break;
    }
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
        if (e.field != Field::Speed) {
            ApplyLevel(e.scope, e.group, e.key, v);
            return;
        }
        l.speed = std::max(1, v);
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
        else if (e.action == Action::Setup && callbacks.open_setup)
            callbacks.open_setup();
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
        else if (e.action == Action::SmartLights && callbacks.open_smart_lights)
            callbacks.open_smart_lights();
        else if (e.action == Action::MoveBack && callbacks.move_back)
            callbacks.move_back();
        else if (e.action == Action::Presets && callbacks.show_presets)
            callbacks.show_presets(e.rect.right - 200.f, e.rect.bottom);
        else if (e.action == Action::MatchAll || e.action == Action::UndoMatch) {
            if (e.action == Action::MatchAll) {
                engine.MatchAll();
                group_looks.fill(std::nullopt);
                for (auto& d : status.devices)
                    for (auto& z : d.zones)
                        z.look.reset();
            } else {
                engine.UndoPreset();
                Refresh();
            }
            Changed(true);
        }
        else if (e.action == Action::UseParent) {
            Scope scope = e.scope;
            Group group = e.group;
            std::string key = e.key;
            Unite(scope, group, key);
            if (scope == Scope::Group) {
                group_looks[int(group)].reset();
                engine.SetGroupLook(group, std::nullopt);
                DropSoleZoneLook(group);
            } else if (scope == Scope::Zone) {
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
            on_second.insert(IdOf(e));
        else
            on_second.erase(IdOf(e));
        Changed(false);
        break;
    case Kind::Lights:
        if (callbacks.key_colors)
            callbacks.key_colors(e.key);
        break;
    case Kind::Follow:
        FollowMain(e.scope, e.group, e.key);
        break;
    case Kind::Chevron:
        if (e.scope == Scope::Device) {
            const auto* d = FindDevice(e.key);
            zones_shown[FoldId(e.group, e.key)] = !e.on;
            // (as for a group)
            if (e.on && d && editor_scope == Scope::Zone && editor_group == e.group
                && std::any_of(d->zones.begin(), d->zones.end(), [&](const ZoneView& z) { return z.key == editor_key; }))
                editor_scope = Scope::None;
            Changed(true);
            break;
        }
        expanded[int(e.group)] = !expanded[int(e.group)];
        // (closed is closed: the color editor of the group, or of one of its lights, goes too)
        if (!expanded[int(e.group)] && editor_scope != Scope::None && editor_group == e.group)
            editor_scope = Scope::None;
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
            if (e.field != Field::Speed) {
                ApplyLevel(e.scope, e.group, e.key, std::clamp(l.brightness + delta, 0, 100));
                break;
            }
            l.speed = std::clamp(l.speed + delta, 1, 100);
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
        return T(lighting::GroupName(e.group));
    for (const auto& d : status.devices) {
        if (e.scope == Scope::Device && d.key == e.key)
            return d.name;
        for (const auto& z : d.zones)
            if (e.scope == Scope::Zone && z.key == e.key)
                return d.zones.size() == 1 ? d.name : lang::List({ d.name, z.name });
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
        // (what it is, and what it belongs to: "Speed, Keyboard")
        auto of = [&who](const std::wstring& what) { return who.empty() ? what : lang::List({ what, who }); };
        // (the line under a group's or a device's name)
        auto with_caption = [&](const std::wstring& name) {
            for (const auto& c : elements)
                if (c.kind == Kind::Caption && c.scope == e.scope && c.group == e.group && c.key == e.key && !c.text.empty())
                    return lang::List({ name, c.text });
            return name;
        };
        auto percent = [&](float fraction) { item.number = std::clamp(int(std::lround(fraction * 100.f)), 0, 100); };
        const uint32_t edited = Edited(e, look);
        switch (e.kind) {
        case Kind::Name:
            item.role = Role::Text;
            item.enabled = true;
            item.name = with_caption(e.text);
            break;
        case Kind::Notice:
            item.role = Role::Text;
            item.name = e.text;
            break;
        case Kind::Chevron:
            item.role = Role::Fold;
            item.name = e.scope == Scope::Device ? lang::Fill(T(L"%1 zones"), { who }) // lang: for screen readers: opens a device's list; %1: its name
                                                 : lang::Fill(T(L"%1 devices"), { who }); // lang: for screen readers: opens a group's list; %1: "Keyboard"
            item.on = e.on;
            break;
        case Kind::Lights:
            item.role = Role::Button;
            item.name = of(e.index ? T(L"Color single keys") : T(L"Color single LEDs"));
            break;
        case Kind::Follow:
            item.role = Role::Button;
            item.name = of(T(L"Follow the main color, effect and brightness"));
            break;
        case Kind::Toggle:
            item.role = Role::Switch;
            item.name = e.scope == Scope::Master ? std::wstring(T(L"All lighting")) : e.scope == Scope::Zone ? who : with_caption(who);
            item.on = e.on;
            break;
        case Kind::Slider:
            item.role = Role::Slider;
            switch (e.field) {
            case Field::Speed:
                item.name = of(lighting::IsMusic(look.effect) ? T(L"Reaction") : T(L"Speed"));
                item.number = look.speed;
                item.low = 1;
                break;
            case Field::Backlight:
                item.name = T(L"Backlight"); // lang: of the small USB screen
                item.number = backlight;
                break;
            case Field::HeatCool:
            case Field::HeatHot:
                item.name = of(e.field == Field::HeatCool ? T(L"First color at") : T(L"Second color at"));
                item.number = e.field == Field::HeatCool ? heat_range.cool : heat_range.hot;
                item.low = lighting::heat_min_celsius;
                item.high = lighting::heat_max_celsius;
                item.value = Celsius(item.number);
                break;
            default:
                item.name = who.empty() ? T(L"Brightness, all lighting") : of(T(L"Brightness"));
                item.number = look.brightness;
                break;
            }
            break;
        case Kind::ColorDot:
            item.role = Role::Fold;
            item.name = of(T(L"Color and effect"));
            item.on = e.on;
            break;
        case Kind::ColorPick:
            item.role = Role::Choice;
            item.name = of(e.text);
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
                    item.name = of(lang::Fill(T(L"Save the current color in slot %1"), { place }));
                    break;
                }
                item.role = Role::Choice;
                item.on = UsesColor(look.effect) && edited == *color;
                item.name = of(e.kind == Kind::Swatch ? lang::Fill(T(L"Color %1"), { reader::ColorName(*color) }) // lang: %1: "red"
                               : e.kind == Kind::CustomSlot
                                   ? lang::Fill(T(L"Saved color %1, %2"), { place, reader::ColorName(*color) }) // lang: %1: its number; %2: "red"
                                   : lang::Fill(T(L"%1 color %2, %3"), // lang: %1: a set of colors: "Pastel"; %2: a number; %3: "red"
                                                { T(palettes[std::max(palette, 1) - 1].name), place, reader::ColorName(*color) }));
            }
            break;
        case Kind::PaletteName:
            item.role = Role::Button;
            item.name = of(T(L"Color set"));
            item.value = e.text;
            break;
        case Kind::Hue:
            item.role = Role::Slider;
            item.name = of(T(L"Hue"));
            percent(std::max(0.f, ColorHue(TintOf(e, edited).base)));
            item.value = reader::ColorName(edited);
            break;
        case Kind::Saturation:
            item.role = Role::Slider;
            item.name = of(T(L"Saturation")); // lang: from white to the full color
            percent(TintOf(e, edited).amount);
            break;
        case Kind::Effect:
            item.role = Role::Choice;
            item.name = of(lang::Fill(T(L"Effect %1"), { e.text })); // lang: %1: "Rainbow"
            item.on = look.effect == lighting::effect_order[e.index];
            break;
        case Kind::HeatSource:
            item.role = Role::Choice;
            item.name = of(lang::Fill(T(L"Heat follows the %1"), { e.text })); // lang: %1: CPU or GPU; Heat: the effect
            item.on = (heat_source == lighting::HeatSource::Cpu) == (e.index == 1);
            break;
        case Kind::ModeName:
            item.role = Role::Button;
            item.name = of(T(L"Built-in mode"));
            item.value = e.text;
            break;
        case Kind::More:
            item.role = Role::Button;
            item.name = of(T(L"More options"));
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
