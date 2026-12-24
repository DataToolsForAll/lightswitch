// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef KEYCOLORSVIEW_HPP_
#define KEYCOLORSVIEW_HPP_

#include "Access.hpp"
#include "ColorTools.hpp"
#include "FlyoutKeys.hpp"
#include "FlyoutUI.hpp"
#include "KeyNames.hpp"
#include "Lang.hpp"
#include "lighting/KeyEditor.hpp"
#include "lighting/Lighting.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace key_colors_window {

using lighting::KeyEditor;
using lighting::KeyZone;
using lighting::keycolors::none;
using lighting::keylayout::Kind;
using lighting::keylayout::Pick;
using namespace color_tools;

inline constexpr UINT_PTR timer_pressing = 1, timer_drag = 2;
/// "Press a key" ends that long after the last key, so that it never traps the keyboard
inline constexpr UINT pressing_ms = 6000;

// In DIPs
inline constexpr float pad = 16.f, gap = 6.f, swatch = 26.f, row_gap = 6.f;
inline constexpr float footer_h = 56.f, button_h = 32.f, chip_h = 28.f, header_h = 26.f, bar_h = 26.f;
inline constexpr float thumb_r = 7.f;
inline constexpr float least_w = 600.f, least_h = 400.f;
/// From this width on the bars stand beside the swatches
inline constexpr float wide_w = 600.f;
/// Up to this many LEDs are all told to screen readers, of more those in view
inline constexpr int max_told = 512;
inline constexpr wchar_t glyph_down[] = L"\uE70D"; // ChevronDown

template<typename T> void Release(T*& p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

enum class Part
{
    Pick,
    Colored, ///< selects what has a color of its own
    SelectNone,
    Press,   ///< press a key to select it
    Keys,    ///< all the keys: one stop, with a cell of its own
    Swatch,  ///< the base colors, and black after them
    Slot,    ///< the user's colors, or a palette's
    Row,     ///< which colors the slots show
    Hue,
    Saturation,
    Clear,
    ClearAll,
    Undo,
    Redo,
    Save,
    Cancel,
};

struct Element
{
    Part part;
    int index = 0;
    D2D1_RECT_F rect {};
    int stop = 0; ///< Tab goes from one stop to the next; arrows move among elements that share one
    std::wstring text;
    bool enabled = true;
};

struct PickText
{
    Pick pick;
    const wchar_t* id;
};
inline constexpr PickText keyboard_picks[] = { { Pick::All, L"all" },          { Pick::Letters, L"letters" },
                                        { Pick::Numbers, L"numbers" },  { Pick::Wasd, L"wasd" },
                                        { Pick::Arrows, L"arrows" },    { Pick::FunctionKeys, L"function" },
                                        { Pick::Modifiers, L"modifiers" }, { Pick::Numpad, L"numpad" } };
inline constexpr PickText led_picks[] = { { Pick::All, L"all" },
                                   { Pick::EveryOther, L"every-other" },
                                   { Pick::FirstHalf, L"first-half" },
                                   { Pick::SecondHalf, L"second-half" } };

/// What the view below asks of its window and the lighting. All on the window's thread.
class Owner
{
public:
    virtual ~Owner() = default;
    virtual std::optional<KeyZone> Zone() = 0; ///< as it is now; nothing: it isn't connected
    virtual lighting::CustomColors CustomColors() = 0;
    virtual void SetCustomColor(int slot, std::optional<uint32_t> color) = 0;
    virtual int Palette() = 0;
    virtual void SetPalette(int palette) = 0;
    /// The colors show on the device without being stored; nothing: the stored ones again
    virtual void Show(std::optional<lighting::keycolors::Colors> colors) = 0;
    virtual void Store(const lighting::keycolors::Colors& colors) = 0;
    virtual void Redraw() = 0;
    virtual void Capture(bool on) = 0;
    virtual void SetTimer(UINT_PTR id, UINT ms) = 0; ///< 0 ms: stops it
    virtual void HideTip() = 0;
    /// The menus open under `at` and return what was chosen: 1 and up, 0 for nothing
    virtual int RowMenu(const D2D1_RECT_F& at, int palette) = 0;
    virtual int SlotMenu(const D2D1_RECT_F& at, bool can_save, bool filled) = 0;
    /// `ask`: about changes that aren't stored. The view may be gone when this returns.
    virtual void Close(bool ask) = 0;
};

/**
 * What is in the window and what happens to it: laid out, drawn, and told of the mouse, the keyboard
 * and screen readers. It has no window handle: what it needs of one, and of the lighting, it asks
 * its Owner for, so the unit tests and the design previews run it without either.
 */
class View final : public reader::Host
{
public:
    /// `o`: null for a picture
    View(KeyZone z, Owner* o)
        : owner(o), zone(std::move(z)), editor(zone.layout, zone.colors), language(GetKeyboardLayout(0))
    {
        Names();
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d);
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&dwrite));
        CreateFormats();
    }
    ~View() override
    {
        for (IDWriteTextFormat** f : { &fmt_heading, &fmt_name, &fmt_text, &fmt_chip, &fmt_note, &fmt_icon, &fmt_cap[0], &fmt_cap[1],
                                       &fmt_cap[2] })
            Release(*f);
        Release(ellipsis);
        Release(dwrite);
        Release(d2d);
    }
    View(const View&) = delete;
    View& operator=(const View&) = delete;

    float Scale() const { return float(dpi) / 96.f; }
    //-----------------------------------------------------------------------
    // State

    /// Changes that Save would store
    bool Changed() const { return editor.Colors() != Trimmed(zone.colors); }

    void Update()
    {
        if (!owner)
            return;
        custom_colors = owner->CustomColors();
        palette = std::clamp(owner->Palette(), 0, num_palettes);
        auto now = owner->Zone();
        connected = now.has_value();
        if (now) {
            bool changed = Changed();
            bool other_layout = !Same(now->layout, zone.layout);
            zone.device = now->device, zone.name = now->name;
            zone.keyboard = now->keyboard, zone.shown = now->shown;
            if (other_layout) {
                zone.layout = now->layout;
                editor.SetLayout(std::move(now->layout));
                cell = 0;
                Names();
            }
            // (a scene brought other colors: they are shown, unless the user is in the middle of changing them)
            if (!changed && Trimmed(now->colors) != Trimmed(zone.colors))
                editor.Restart(now->colors);
            zone.colors = std::move(now->colors);
        }
        Relayout();
    }

    void SetColors(const UiColors& c, bool contrast)
    {
        colors = c;
        colors.fill_background = true;
        high_contrast = contrast;
        Invalidate();
    }

    /// The room there is, in DIPs, at so many pixels to an inch
    void SetSize(float width, float height, UINT to_dpi)
    {
        dpi = to_dpi;
        client_w = width;
        client_h = height;
        Relayout();
    }

    void Relayout()
    {
        Layout();
        Invalidate();
    }

    /// For the previews: as if the device were there, or not
    void SetConnected(bool on) { connected = on; }
    bool Pressing() const { return pressing; }
    const KeyEditor& Editor() const { return editor; }
    /// Where the keyboard shows it is (the previews)
    void ShowFocus(int at)
    {
        cell = std::clamp(at, 0, std::max(Count() - 1, 0));
        show_focus = true;
        Reveal(cell);
    }
    void Select(Pick pick)
    {
        editor.SelectPick(pick, false);
        Relayout();
    }
    const std::vector<Element>& Elements() const { return elements; }
    ID2D1Factory* Factory() const { return d2d; }

    //-----------------------------------------------------------------------
    // Drawing

    void Draw(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* with)
    {
        rt->Clear(colors.background);
        UiContext ui;
        ui.rt = rt;
        ui.brush = with;
        ui.dwrite = dwrite;
        ui.fmt_name = fmt_name;
        ui.fmt_message = fmt_text;
        ui.fmt_small = fmt_chip;
        ui.fmt_icon_small = fmt_icon;
        ui.c = &colors;
        ui.scale = Scale();
        const auto& c = colors;
        if (heading_rect.bottom > heading_rect.top)
            ui.Text(Heading(), fmt_heading, heading_rect, c.text);
        if (note_rect.bottom > note_rect.top)
            ui.Text(note, fmt_note, note_rect, c.text_secondary);
        DrawKeys(ui);
        ui.FillRect(D2D1::RectF(0, client_h - footer_h, client_w, client_h), c.footer);
        ui.Hairline(D2D1::RectF(0, client_h - footer_h, client_w, client_h), c.separator);
        ui.Text(Summary(), fmt_name, summary_rect, c.text);
        for (size_t i = 0; i < elements.size(); i++)
            DrawElement(ui, elements[i], int(i) == hover, int(i) == pressed);
    }

private:
    void Invalidate() const
    {
        if (owner)
            owner->Redraw();
    }

    Owner* owner;
    UINT dpi = 96;
    KeyZone zone;
    KeyEditor editor;
    HKL language;
    std::vector<std::wstring> caps, names; ///< by cell
    bool connected = true;
    lighting::CustomColors custom_colors;
    int palette = 0;
    /// What the bars made the present color from, so that it can be gone back to from white
    struct
    {
        uint32_t color = none;
        Tint tint;
    } memo;

    // The keyboard: on an element, or on a cell when that is Part::Keys
    Part focus = Part::Keys;
    int focus_index = 0;
    int cell = 0;
    int anchor = 0; ///< where Shift extends the selection from
    bool show_focus = false;
    bool pressing = false; ///< the keys pressed are selected instead of doing what they do
    bool pressed_any = false;
    bool note_held = false; ///< the click that ended it is still down: its line stays, so nothing moves under the mouse

    int hover = -1, pressed = -1, hover_cell = -1;
    enum class Drag
    {
        None,
        Keys,
        Bar
    } drag = Drag::None;
    float from_x = 0, from_y = 0; ///< where a drag over the keys began, in keys
    float to_x = 0, to_y = 0;     ///< ... and where it is now
    std::vector<bool> base;       ///< what was selected then and stays so
    int wheel = 0;

    float client_w = 900, client_h = 540;
    float size = 40; ///< of a key
    float scroll_x = 0, scroll_y = 0;
    std::vector<Element> elements;
    D2D1_RECT_F heading_rect {}, note_rect {}, area {}, summary_rect {};
    std::wstring note, tip_text;
    UiColors colors {};
    bool high_contrast = false;

    ID2D1Factory* d2d = nullptr;
    IDWriteFactory* dwrite = nullptr;
    IDWriteInlineObject* ellipsis = nullptr;
    IDWriteTextFormat *fmt_heading = nullptr, *fmt_name = nullptr, *fmt_text = nullptr, *fmt_chip = nullptr, *fmt_note = nullptr,
                      *fmt_icon = nullptr, *fmt_cap[3] = {};

    static lighting::keycolors::Colors Trimmed(lighting::keycolors::Colors c)
    {
        lighting::keycolors::Trim(c);
        return c;
    }

    static bool Same(const lighting::keylayout::Layout& a, const lighting::keylayout::Layout& b)
    {
        return a.keys == b.keys
            && std::equal(a.cells.begin(), a.cells.end(), b.cells.begin(), b.cells.end(), [](const auto& p, const auto& q) {
                   return p.led == q.led && p.x == q.x && p.y == q.y && p.w == q.w && p.h == q.h && p.scan == q.scan
                       && p.name == q.name;
               });
    }

    const std::vector<lighting::keylayout::Cell>& Cells() const { return editor.GetLayout().cells; }
    int Count() const { return int(Cells().size()); }

    void Names()
    {
        caps.clear();
        names.clear();
        // (a part's LEDs are counted from its own first one, as its row on the Lighting page does)
        int first = 0;
        if (!Cells().empty())
            first = std::min_element(Cells().begin(), Cells().end(), [](const auto& a, const auto& b) { return a.led < b.led; })->led;
        for (const auto& c : Cells()) {
            names.push_back(key_names::Full(c, c.led - first + 1, language));
            std::wstring cap = key_names::Cap(c, language);
            if (cap.empty() && c.kind == Kind::None)
                cap = std::to_wstring(c.led - first + 1);
            caps.push_back(std::move(cap));
        }
    }

public:
    /// The keyboard's language or the program's: the keys' names are in either
    void LanguageChanged()
    {
        language = GetKeyboardLayout(0);
        Names();
        Relayout();
    }

private:
    //-----------------------------------------------------------------------
    // Words

    std::wstring Heading() const { return zone.name.empty() || zone.name == zone.device ? zone.device : zone.device + L" – " + zone.name; }

    std::wstring Note() const
    {
        if (!connected)
            return zone.keyboard ? T(L"This keyboard isn’t connected now. Save keeps its colors for when it is back.")
                                 : T(L"This device isn’t connected now. Save keeps its colors for when it is back.");
        if (pressing || note_held)
            return T(L"Press the keys you want to select. This ends when you click, or a few seconds after the last key.");
        if (!zone.shown && zone.keyboard && !editor.GetLayout().keys)
            return T(L"This keyboard isn’t lit now. Which LED is under which key may only show once it is switched on.");
        if (!zone.shown)
            return zone.keyboard
                ? T(L"This keyboard isn’t lit now, so its colors show once it is. Select keys, then choose a color.")
                : T(L"These LEDs aren’t lit now, so their colors show once they are. Select LEDs, then choose a color.");
        if (zone.keyboard && editor.GetLayout().shared)
            return T(L"On this keyboard, neighboring keys share a light and change together. Drag a box around keys or click one, then choose a color. Ctrl adds more.");
        return zone.keyboard ? T(L"Drag a box around keys or click one, then choose a color. Ctrl adds more. The other keys keep the look.")
                             : T(L"Drag a box around LEDs or click one, then choose a color. Ctrl adds more. The other LEDs keep the look.");
    }

    std::wstring Summary() const
    {
        size_t n = editor.SelectedCount();
        if (n == 0)
            return zone.keyboard ? T(L"No key selected") : T(L"No LED selected");
        if (n == 1)
            for (int i = 0; i < Count(); i++)
                if (editor.Selected(size_t(i)))
                    return lang::Fill(T(L"%1 selected"), { names[size_t(i)] });
        return lang::Fill(zone.keyboard ? T(L"%1 keys selected") : T(L"%1 LEDs selected"), { std::to_wstring(n) });
    }

    std::wstring PickName(Pick p) const
    {
        switch (p) {
        case Pick::All: return T(L"All");
        case Pick::Letters: return T(L"Letters");
        case Pick::Numbers: return T(L"Numbers");
        case Pick::Wasd: return key_names::Wasd(language);
        case Pick::Arrows: return T(L"Arrows");
        case Pick::FunctionKeys: return T(L"F keys");
        case Pick::Modifiers: return T(L"Modifiers");
        case Pick::Numpad: return T(L"Number pad");
        case Pick::EveryOther: return T(L"Every other");
        case Pick::FirstHalf: return T(L"First half");
        case Pick::SecondHalf: return T(L"Second half");
        }
        return {};
    }

    const PickText* Picks(int& count) const
    {
        bool keys = editor.GetLayout().keys;
        count = keys ? int(std::size(keyboard_picks)) : int(std::size(led_picks));
        return keys ? keyboard_picks : led_picks;
    }

    std::wstring RowName() const { return palette == 0 ? std::wstring(T(L"My colors")) : std::wstring(lang::Text(palettes[palette - 1].name)); }

    std::wstring CellColor(int i) const
    {
        uint32_t c = editor.ColorOf(size_t(i));
        return c == none ? std::wstring(T(L"shows the look")) : reader::ColorName(c);
    }

    //-----------------------------------------------------------------------
    // Layout

    IDWriteTextFormat* Format(const wchar_t* family, float points, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align,
                              bool trim, bool wrap = false)
    {
        IDWriteTextFormat* f = nullptr;
        if (!dwrite
            || FAILED(dwrite->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, points,
                                               L"", &f)))
            return nullptr;
        f->SetTextAlignment(align);
        f->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (trim) {
            if (!ellipsis)
                dwrite->CreateEllipsisTrimmingSign(f, &ellipsis);
            DWRITE_TRIMMING trimming = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            f->SetTrimming(&trimming, ellipsis);
        }
        return f;
    }

    bool HasFont(const wchar_t* name) const
    {
        IDWriteFontCollection* fonts = nullptr;
        if (!dwrite || FAILED(dwrite->GetSystemFontCollection(&fonts, FALSE)))
            return false;
        UINT32 index = 0;
        BOOL there = FALSE;
        fonts->FindFamilyName(name, &index, &there);
        fonts->Release();
        return there != FALSE;
    }

    void CreateFormats()
    {
        // (the flyout's fonts)
        const wchar_t* text = HasFont(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
        const wchar_t* icons = HasFont(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
        constexpr auto normal = DWRITE_FONT_WEIGHT_NORMAL, strong = DWRITE_FONT_WEIGHT_SEMI_BOLD;
        constexpr auto left = DWRITE_TEXT_ALIGNMENT_LEADING, middle = DWRITE_TEXT_ALIGNMENT_CENTER;
        fmt_heading = Format(text, 18.f, strong, left, true);
        fmt_name = Format(text, 14.f, strong, left, true);
        fmt_text = Format(text, 13.f, normal, left, true);
        fmt_chip = Format(text, 13.f, normal, middle, true);
        fmt_note = Format(text, 12.f, normal, left, false, true);
        fmt_icon = Format(icons, 10.f, normal, middle, false);
        fmt_cap[0] = Format(text, 12.f, normal, middle, false);
        fmt_cap[1] = Format(text, 10.f, normal, middle, false);
        fmt_cap[2] = Format(text, 8.f, normal, middle, false);
    }

    float TextHeight(const std::wstring& s, float width) const
    {
        IDWriteTextLayout* l = nullptr;
        if (!dwrite || !fmt_note
            || FAILED(dwrite->CreateTextLayout(s.c_str(), UINT32(s.size()), fmt_note, std::max(width, 1.f), 1000.f, &l)))
            return 16.f;
        DWRITE_TEXT_METRICS m = {};
        l->GetMetrics(&m);
        l->Release();
        return std::ceil(m.height);
    }

    float TextWidth(const std::wstring& s, IDWriteTextFormat* f) const
    {
        UiContext ui;
        ui.dwrite = dwrite;
        return std::ceil(ui.Measure(s, f));
    }

    void Layout()
    {
        LayoutAs(false);
        if (area.bottom - area.top < 100.f)
            LayoutAs(true);
        if (area.bottom > swatches_top) // (not even then: the colors would lie over the keys)
            LayoutAs(true, true);
    }
    float swatches_top = 0;

    /// `compact`: for a small or highly scaled display. The keys get the room of the heading (the
    /// window was opened for that device) and of the line that says what is selected, which goes to
    /// the foot. `no_note`: nor is there room for what is out of the ordinary; a screen reader still says it.
    void LayoutAs(bool compact, bool no_note = false)
    {
        std::optional<std::pair<Part, int>> was_hover;
        if (hover >= 0 && hover < int(elements.size()))
            was_hover = { elements[size_t(hover)].part, elements[size_t(hover)].index };
        elements.clear();
        const float left = pad, right = std::max(client_w - pad, left + 100.f);
        bool any = editor.SelectedCount() > 0;
        uint32_t current = none;
        bool has_color = editor.CommonColor(current) && current != none;
        int stop = 0;

        float y = 12.f;
        heading_rect = compact ? D2D1_RECT_F {} : D2D1::RectF(left, y, right, y + 26.f);
        y += compact ? 0.f : 28.f;
        note = Note();
        // (what is out of the ordinary is said wherever there is room)
        if (compact && connected && zone.shown && !pressing && !note_held) {
            note.clear();
            note_rect = {};
        } else if (no_note) {
            note_rect = {};
        } else {
            float h = TextHeight(note, right - left);
            note_rect = D2D1::RectF(left, y, right, y + h + 1.f);
            y += h + 8.f;
        }

        // The ready-made selections, in as many rows as they need
        float x = left;
        auto chip = [&](Part part, int index, std::wstring text, bool enabled = true) {
            float w = TextWidth(text, fmt_chip) + 22.f;
            if (x > left && x + w > right) {
                x = left;
                y += chip_h + row_gap;
            }
            elements.push_back({ part, index, D2D1::RectF(x, y, std::min(x + w, right), y + chip_h), stop, std::move(text), enabled });
            x += w + gap;
        };
        int count = 0;
        const PickText* picks = Picks(count);
        for (int i = 0; i < count; i++)
            chip(Part::Pick, i, PickName(picks[i].pick));
        const bool any_colored = editor.AnyColored();
        chip(Part::Colored, 0, T(L"Colored"), any_colored); // lang: a button: selects the keys or LEDs with a color of their own; max 12
        chip(Part::SelectNone, 0, T(L"None"), any);
        if (editor.GetLayout().keys) {
            x += 10.f;
            chip(Part::Press, 0, T(L"Press a key"));
        }
        stop++;
        y += chip_h + 10.f;

        // From below: the buttons, the colors, and what is left is the keys'
        bool wide = client_w >= wide_w;
        const float line_h = compact ? 0.f : header_h;
        const float colors_w = 11 * swatch + 10 * gap;
        float tools_h = line_h + 2 * swatch + row_gap + (wide ? 0.f : 2 * bar_h + 8.f);
        float tools = client_h - footer_h - 12.f - tools_h;
        area = D2D1::RectF(left, y, right, std::max(tools - 6.f, y + 40.f));
        elements.push_back({ Part::Keys, 0, area, stop++, {} });

        y = swatches_top = tools;
        summary_rect = D2D1::RectF(left, y, right, y + 22.f);
        y += line_h;
        for (int i = 0; i <= num_swatches; i++) {
            float at = left + float(i) * (swatch + gap);
            elements.push_back({ Part::Swatch, i, D2D1::RectF(at, y, at + swatch, y + swatch), stop, {}, any });
        }
        float second = y + swatch + row_gap;
        for (int i = 0; i < lighting::custom_color_count; i++) {
            float at = left + float(i) * (swatch + gap);
            // (an empty slot saves the present color: it needs one)
            bool empty = palette == 0 && !custom_colors[size_t(i)];
            elements.push_back({ Part::Slot, i, D2D1::RectF(at, second, at + swatch, second + swatch), stop, {}, empty ? has_color : any });
        }
        float at = left + float(lighting::custom_color_count) * (swatch + gap);
        elements.push_back({ Part::Row, 0, D2D1::RectF(at, second, at + swatch, second + swatch), stop++, {} });
        float label = std::max(TextWidth(T(L"Hue"), fmt_text), TextWidth(T(L"Saturation"), fmt_text)) + 18.f;
        float bars_left = wide ? left + colors_w + 28.f : left;
        float bars_y = wide ? y : second + swatch + 8.f;
        float bars_step = wide ? swatch + row_gap : bar_h;
        for (int i = 0; i < 2; i++) {
            float by = bars_y + float(i) * bars_step;
            elements.push_back({ i ? Part::Saturation : Part::Hue, 0,
                                 D2D1::RectF(bars_left + label + thumb_r, by, right - thumb_r, by + (wide ? swatch : bar_h)), stop++,
                                 i ? T(L"Saturation") : T(L"Hue"), any });
        }

        // The buttons at the foot
        y = client_h - footer_h + (footer_h - button_h) / 2;
        auto width_of = [&](const wchar_t* text) { return std::max(TextWidth(text, fmt_chip) + 28.f, 64.f); };
        x = left;
        auto from_left = [&](Part part, const wchar_t* text, bool enabled) {
            float w = width_of(text);
            elements.push_back({ part, 0, D2D1::RectF(x, y, x + w, y + button_h), stop++, text, enabled });
            x += w + 8.f;
        };
        bool colored = false;
        for (int i = 0; i < Count() && !colored; i++)
            colored = editor.Selected(size_t(i)) && editor.ColorOf(size_t(i)) != none;
        from_left(Part::Clear, T(L"Clear"), colored);
        from_left(Part::ClearAll, T(L"Clear all"), any_colored); // lang: a button: no key or LED keeps a color of its own; max 14
        from_left(Part::Undo, T(L"Undo"), editor.CanUndo());
        from_left(Part::Redo, T(L"Redo"), editor.CanRedo());
        float cancel = std::max(width_of(T(L"Cancel")), 72.f), save = std::max(width_of(T(L"Save")), 72.f);
        elements.push_back({ Part::Save, 0, D2D1::RectF(right - cancel - 8.f - save, y, right - cancel - 8.f, y + button_h), stop++,
                             T(L"Save") });
        if (compact)
            summary_rect = D2D1::RectF(x + 8.f, y, std::max(x + 8.f, right - cancel - save - 20.f), y + button_h);
        elements.push_back({ Part::Cancel, 0, D2D1::RectF(right - cancel, y, right, y + button_h), stop++, T(L"Cancel") });

        // The keys
        const auto& l = editor.GetLayout();
        size = lighting::keylayout::CellSize(l, area.right - area.left - 16.f, area.bottom - area.top - 16.f);
        // (drawn on whole pixels, so that the gaps between keys are all the same)
        size = std::max(1.f, std::floor(size * Scale())) / Scale();
        ClampScroll();
        cell = std::clamp(cell, 0, std::max(Count() - 1, 0));
        anchor = std::clamp(anchor, 0, std::max(Count() - 1, 0));

        hover = -1;
        if (was_hover)
            hover = IndexOf(was_hover->first, was_hover->second);
    }

    int IndexOf(Part part, int index) const
    {
        for (size_t i = 0; i < elements.size(); i++)
            if (elements[i].part == part && elements[i].index == index)
                return int(i);
        return -1;
    }

    float ContentW() const { return editor.GetLayout().width * size; }
    float ContentH() const { return editor.GetLayout().height * size; }
    float ViewW() const { return area.right - area.left - 16.f; }
    float ViewH() const { return area.bottom - area.top - 16.f; }
    void ClampScroll()
    {
        scroll_x = std::clamp(scroll_x, 0.f, std::max(0.f, ContentW() - ViewW()));
        scroll_y = std::clamp(scroll_y, 0.f, std::max(0.f, ContentH() - ViewH()));
    }
    /// Where the layout's corner is drawn: in the middle while it fits
    D2D1_POINT_2F Origin() const
    {
        auto whole = [this](float v) { return std::floor(v * Scale()) / Scale(); };
        return { whole(area.left + 8.f + std::max(0.f, (ViewW() - ContentW()) / 2) - scroll_x),
                 whole(area.top + 8.f + std::max(0.f, (ViewH() - ContentH()) / 2) - scroll_y) };
    }
    D2D1_RECT_F CellRect(int i) const
    {
        const auto& c = Cells()[size_t(i)];
        auto o = Origin();
        return D2D1::RectF(o.x + c.x * size, o.y + c.y * size, o.x + (c.x + c.w) * size, o.y + (c.y + c.h) * size);
    }
    int CellAt(float x, float y) const
    {
        if (!UiContains(area, x, y))
            return -1;
        for (int i = 0; i < Count(); i++)
            if (UiContains(CellRect(i), x, y))
                return i;
        return -1;
    }
    /// Scrolls so that a cell can be seen
    void Reveal(int i)
    {
        if (i < 0 || i >= Count())
            return;
        const auto& c = Cells()[size_t(i)];
        scroll_y = std::clamp(scroll_y, (c.y + c.h) * size - ViewH(), std::max(c.y * size, (c.y + c.h) * size - ViewH()));
        scroll_x = std::clamp(scroll_x, (c.x + c.w) * size - ViewW(), std::max(c.x * size, (c.x + c.w) * size - ViewW()));
        ClampScroll();
    }

    //-----------------------------------------------------------------------
    // Drawing the parts

    /// Black or white, whichever can be read on a color
    static uint32_t InkOn(uint32_t c)
    {
        return (c >> 16 & 255) * 299 + (c >> 8 & 255) * 587 + (c & 255) * 114 > 140000 ? 0x000000 : 0xFFFFFF;
    }

    void DrawKeys(const UiContext& ui) const
    {
        const auto& c = colors;
        ui.Card(area);
        auto clip = D2D1::RectF(area.left + 1.f, area.top + 1.f, area.right - 1.f, area.bottom - 1.f);
        ui.rt->PushAxisAlignedClip(&clip, D2D1_ANTIALIAS_MODE_ALIASED);
        IDWriteTextFormat* cap = size >= 36.f ? fmt_cap[0] : size >= 28.f ? fmt_cap[1] : size >= 20.f ? fmt_cap[2] : nullptr;
        float between = size >= 24.f ? 1.5f : 1.f; // half the gap between two keys
        float radius = std::min(5.f, size / 6.f);
        for (int i = 0; i < Count(); i++) {
            auto r = CellRect(i);
            if (r.bottom < area.top || r.top > area.bottom || r.right < area.left || r.left > area.right)
                continue;
            r = D2D1::RectF(r.left + between, r.top + between, r.right - between, r.bottom - between);
            bool selected = editor.Selected(size_t(i));
            uint32_t color = editor.ColorOf(size_t(i));
            float hair = ui.Hair();
            if (selected) {
                // A frame around the key with a gap inside it: it shows on a key of any color
                float w = size >= 24.f ? 2.f : 1.5f;
                ui.StrokeRound(D2D1::RectF(r.left + w / 2, r.top + w / 2, r.right - w / 2, r.bottom - w / 2), radius, c.accent, w);
                float in = w + (size >= 24.f ? 1.5f : 1.f);
                r = D2D1::RectF(r.left + in, r.top + in, r.right - in, r.bottom - in);
            }
            float inner = selected ? std::max(1.f, radius - 2.5f) : radius;
            D2D1_COLOR_F ink = c.text;
            if (color != none) {
                ui.FillRound(r, inner, UiRGB(color));
                ink = UiRGB(InkOn(color));
            } else {
                ui.FillRound(r, inner, selected ? UiAlpha(c.accent, high_contrast ? 0.f : 0.18f) : c.control_fill);
                ink = selected ? c.text : c.text_secondary;
            }
            ui.StrokeRound(D2D1::RectF(r.left + hair / 2, r.top + hair / 2, r.right - hair / 2, r.bottom - hair / 2), inner,
                           c.control_edge, hair);
            if (i == hover_cell && drag == Drag::None)
                ui.FillRound(r, inner, color != none ? UiAlpha(UiRGB(InkOn(color)), 0.14f) : c.hover_fill);
            if (cap && !caps[size_t(i)].empty()) {
                // One size for all keys, smaller where a name needs it; a name that still doesn't fit goes
                const auto& text = caps[size_t(i)];
                float room = r.right - r.left;
                for (IDWriteTextFormat* f : fmt_cap) {
                    if ((cap == fmt_cap[1] && f == fmt_cap[0]) || (cap == fmt_cap[2] && f != fmt_cap[2]))
                        continue;
                    if (ui.Measure(text, f) <= room) {
                        ui.Text(text, f, r, ink);
                        break;
                    }
                }
            }
            if (show_focus && focus == Part::Keys && i == cell) {
                auto f = CellRect(i);
                ui.StrokeRound(D2D1::RectF(f.left, f.top, f.right, f.bottom), radius + 1.5f, c.focus, 2.f);
            }
        }
        if (Count() == 0)
            ui.Text(T(L"This device hasn’t said yet which LEDs it has."), fmt_chip, area, c.text_secondary);
        // The box being drawn around keys
        if (drag == Drag::Keys && std::max(std::fabs(to_x - from_x), std::fabs(to_y - from_y)) * size > 4.f) {
            auto o = Origin();
            auto box = D2D1::RectF(o.x + std::min(from_x, to_x) * size, o.y + std::min(from_y, to_y) * size,
                                   o.x + std::max(from_x, to_x) * size, o.y + std::max(from_y, to_y) * size);
            if (!high_contrast)
                ui.FillRect(box, UiAlpha(c.accent, 0.16f));
            ui.StrokeRound(box, 1.f, c.accent, 1.f);
        }
        // Where one is, in a layout that is larger than its place
        auto thumb = [&](float view, float content, float scroll, float from, float to, bool down) {
            if (content <= view + 0.5f)
                return;
            float length = std::max(20.f, (to - from) * view / content);
            float at = from + (to - from - length) * scroll / (content - view);
            ui.FillRound(down ? D2D1::RectF(area.right - 6.f, at, area.right - 3.f, at + length)
                              : D2D1::RectF(at, area.bottom - 6.f, at + length, area.bottom - 3.f),
                         1.5f, c.rail);
        };
        thumb(ViewH(), ContentH(), scroll_y, area.top + 6.f, area.bottom - 6.f, true);
        thumb(ViewW(), ContentW(), scroll_x, area.left + 6.f, area.right - 6.f, false);
        ui.rt->PopAxisAlignedClip();
    }

    ID2D1LinearGradientBrush* Ramp(const UiContext& ui, const D2D1_GRADIENT_STOP* stops, UINT32 count, float x0, float x1) const
    {
        ID2D1GradientStopCollection* ramp = nullptr;
        ID2D1LinearGradientBrush* b = nullptr;
        auto props = D2D1::LinearGradientBrushProperties(D2D1::Point2F(x0, 0), D2D1::Point2F(x1, 0));
        if (SUCCEEDED(ui.rt->CreateGradientStopCollection(stops, count, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &ramp)))
            ui.rt->CreateLinearGradientBrush(&props, nullptr, ramp, &b);
        Release(ramp);
        return b;
    }

    void DrawElement(const UiContext& ui, const Element& e, bool hot, bool down) const
    {
        const auto& c = colors;
        hot = hot && e.enabled;
        float cx = (e.rect.left + e.rect.right) / 2, cy = (e.rect.top + e.rect.bottom) / 2;
        float faint = e.enabled ? 1.f : 0.35f;
        uint32_t current = none;
        bool has = editor.CommonColor(current);
        switch (e.part) {
        case Part::Keys: return; // (DrawKeys)
        case Part::Pick:
        case Part::Colored:
        case Part::SelectNone:
        case Part::Clear:
        case Part::ClearAll:
        case Part::Undo:
        case Part::Redo:
        case Part::Cancel:
            ui.Button(e.rect, hot, down, e.enabled);
            ui.Text(e.text, fmt_chip, e.rect, e.enabled ? c.text : c.text_disabled);
            break;
        case Part::Press:
            if (pressing) {
                ui.FillRound(e.rect, 6.f, c.accent);
                ui.Text(e.text, fmt_chip, e.rect, c.text_on_accent);
            } else {
                ui.Button(e.rect, hot, down);
                ui.Text(e.text, fmt_chip, e.rect, c.text);
            }
            break;
        case Part::Save:
            ui.FillRound(e.rect, 6.f, down ? UiAlpha(c.accent, 0.8f) : hot ? UiAlpha(c.accent, 0.9f) : c.accent);
            ui.Text(e.text, fmt_chip, e.rect, c.text_on_accent);
            break;
        case Part::Row:
            ui.ButtonBack(e.rect, hot, down);
            ui.Text(glyph_down, fmt_icon, e.rect, c.text_secondary);
            break;
        case Part::Swatch:
        case Part::Slot: {
            float r = swatch / 2;
            auto color = ColorAt(e);
            if (!color) {
                // An empty slot: a ring with a plus (a click saves the present color in it)
                auto ink = UiAlpha(c.text_secondary, hot ? 0.9f : 0.5f * faint);
                ui.StrokeCircle(cx, cy, r - 2.5f, ink);
                ui.Color(ink);
                ui.rt->DrawLine(D2D1::Point2F(cx - 4.f, cy), D2D1::Point2F(cx + 4.f, cy), ui.brush, 1.2f);
                ui.rt->DrawLine(D2D1::Point2F(cx, cy - 4.f), D2D1::Point2F(cx, cy + 4.f), ui.brush, 1.2f);
                break;
            }
            ui.FillCircle(cx, cy, r - (hot ? 1.f : 2.f), UiRGB(*color, faint));
            ui.StrokeCircle(cx, cy, r - 2.f, *color == 0 ? UiAlpha(c.text_secondary, faint) : c.thumb_border);
            if (has && current != none && (current == *color || TintOf(current).base == *color))
                ui.StrokeCircle(cx, cy, r + 1.f, c.text, 2.f);
            break;
        }
        case Part::Hue:
        case Part::Saturation: {
            bool hue = e.part == Part::Hue;
            auto label = D2D1::RectF(e.rect.left - thumb_r - 120.f, e.rect.top, e.rect.left - thumb_r - 10.f, e.rect.bottom);
            label.left = client_w >= wide_w ? pad + 11 * swatch + 10 * gap + 28.f : pad;
            ui.Text(e.text, fmt_text, label, e.enabled ? c.text_secondary : c.text_disabled);
            auto bar = D2D1::RectF(e.rect.left - thumb_r, cy - 4.f, e.rect.right + thumb_r, cy + 4.f);
            Tint tint = has && current != none ? TintOf(current) : Tint { 0xFF0000, 1.f };
            D2D1_GRADIENT_STOP stops[7];
            UINT32 count = 0;
            if (hue)
                for (; count < 7; count++)
                    stops[count] = { float(count) / 6.f, UiRGB(HueColor(float(count % 6) / 6.f), faint) };
            else {
                stops[count++] = { 0.f, UiRGB(0xFFFFFF, faint) };
                stops[count++] = { 1.f, UiRGB(has && current != none ? tint.base : 0x808080, faint) };
            }
            if (auto* b = Ramp(ui, stops, count, e.rect.left, e.rect.right)) {
                auto rr = D2D1::RoundedRect(bar, 4.f, 4.f);
                ui.rt->FillRoundedRectangle(&rr, b);
                b->Release();
            }
            if (!hue)
                ui.StrokeRound(bar, 4.f, c.thumb_border);
            float at = hue ? ColorHue(tint.base) : tint.amount;
            if (e.enabled && has && current != none && at >= 0.f) {
                float tx = e.rect.left + (e.rect.right - e.rect.left) * at;
                ui.FillCircle(tx, cy, thumb_r, c.thumb);
                ui.StrokeCircle(tx, cy, thumb_r, UiAlpha(c.text_secondary, 0.6f));
                ui.FillCircle(tx, cy, 5.f, UiRGB(current));
            }
            break;
        }
        }
        if (show_focus && focus == e.part && focus_index == e.index) {
            if (e.part == Part::Swatch || e.part == Part::Slot)
                ui.StrokeCircle(cx, cy, swatch / 2 + 3.f, c.focus, 2.f);
            else if (e.part == Part::Hue || e.part == Part::Saturation)
                ui.StrokeRound(D2D1::RectF(e.rect.left - thumb_r - 3.f, cy - 11.f, e.rect.right + thumb_r + 3.f, cy + 11.f), 5.f,
                               c.focus, 2.f);
            else
                ui.FocusRect(D2D1::RectF(e.rect.left + 1.f, e.rect.top + 1.f, e.rect.right - 1.f, e.rect.bottom - 1.f), 5.f);
        }
    }

    //-----------------------------------------------------------------------
    // Colors

    /// What a swatch or slot stands for; nothing: an empty slot
    std::optional<uint32_t> ColorAt(const Element& e) const
    {
        if (e.part == Part::Swatch)
            return e.index < num_swatches ? swatches[e.index] : 0x000000;
        return palette ? std::optional(palettes[palette - 1].colors[e.index]) : custom_colors[size_t(e.index)];
    }

    Tint TintOf(uint32_t color) const { return memo.color == color ? memo.tint : FindTint(color, custom_colors); }

    /// The present color, or full red as what the bars start from
    Tint Present() const
    {
        uint32_t c = none;
        return editor.CommonColor(c) && c != none ? TintOf(c) : Tint { 0xFF0000, 1.f };
    }

    void Color(uint32_t color, bool dragging)
    {
        if (editor.SelectedCount() == 0)
            return;
        if (editor.Paint(color, dragging))
            Edited();
    }

    /// The colors are others now: shown on the device while the window is open
    void Edited()
    {
        if (owner)
            owner->Show(Changed() ? std::optional(editor.Colors()) : std::nullopt);
        Relayout();
    }

    void SetBar(Part part, float t)
    {
        t = std::clamp(t, 0.f, 1.f);
        Tint tint = Present();
        if (part == Part::Hue) {
            // White, or a base with no color to it, has no saturation worth keeping: the full color then
            if (tint.amount < 0.05f || ColorHue(tint.base) < 0.f)
                tint.amount = 1.f;
            tint.base = HueColor(std::min(t, 0.999f));
        } else {
            tint.amount = t;
        }
        uint32_t color = MixWithWhite(tint.base, tint.amount);
        memo.color = color;
        memo.tint = tint;
        Color(color, true);
    }

    float BarValue(Part part) const
    {
        Tint t = Present();
        return part == Part::Hue ? std::max(0.f, ColorHue(t.base)) : t.amount;
    }

    //-----------------------------------------------------------------------
    // Doing

    void RowMenu(const D2D1_RECT_F& at)
    {
        int chosen = owner ? owner->RowMenu(at, palette) : 0;
        if (chosen <= 0 || chosen > num_palettes + 1)
            return;
        palette = chosen - 1;
        owner->SetPalette(palette);
        Relayout();
    }

    void Capture(bool on) const
    {
        if (owner)
            owner->Capture(on);
    }

    void SaveInSlot(int slot, std::optional<uint32_t> color)
    {
        custom_colors[size_t(slot)] = color;
        if (owner)
            owner->SetCustomColor(slot, color);
        Relayout();
    }

    void SlotMenu(const Element& at)
    {
        if (palette != 0 || at.part != Part::Slot || !owner)
            return;
        Element e = at; // (the elements are made anew while the menu is open)
        uint32_t current = none;
        bool has = editor.CommonColor(current) && current != none;
        bool filled = custom_colors[size_t(e.index)].has_value();
        switch (owner->SlotMenu(e.rect, has, filled)) {
        case 1: SaveInSlot(e.index, current); break;
        case 2: SaveInSlot(e.index, std::nullopt); break;
        default: break;
        }
    }

    void Timer(UINT_PTR id, UINT ms) const
    {
        if (owner)
            owner->SetTimer(id, ms);
    }

public:
    /// The keys pressed from now on are selected instead of doing what they do
    void SetPressing(bool on)
    {
        if (pressing == on)
            return;
        pressing = on;
        pressed_any = false;
        Timer(timer_pressing, on ? pressing_ms : 0);
        Relayout();
    }

private:
    /// Carries out what an element is for. It may close the window: nothing may follow it.
    void Press(int index, bool add = false)
    {
        if (index < 0 || index >= int(elements.size()) || !elements[size_t(index)].enabled)
            return;
        const Element e = elements[size_t(index)];
        if (e.part != Part::Press)
            SetPressing(false);
        switch (e.part) {
        case Part::Pick: {
            int count = 0;
            const PickText* picks = Picks(count);
            if (e.index < count)
                editor.SelectPick(picks[e.index].pick, add);
            Relayout();
            break;
        }
        case Part::Colored:
            editor.SelectColored(add);
            Relayout();
            break;
        case Part::SelectNone:
            editor.SelectNone();
            Relayout();
            break;
        case Part::Press: SetPressing(!pressing); break;
        case Part::Swatch:
        case Part::Slot:
            if (auto color = ColorAt(e)) {
                memo.color = *color;
                memo.tint = { *color, 1.f };
                Color(*color, false);
            } else {
                uint32_t current = none;
                if (editor.CommonColor(current) && current != none)
                    SaveInSlot(e.index, current);
            }
            break;
        case Part::Row: RowMenu(e.rect); break;
        case Part::Clear: Color(none, false); break;
        case Part::ClearAll:
            if (editor.ClearAll())
                Edited();
            break;
        case Part::Undo:
            if (editor.Undo())
                Edited();
            break;
        case Part::Redo:
            if (editor.Redo())
                Edited();
            break;
        case Part::Save:
            Store();
            if (owner)
                owner->Close(false);
            break;
        case Part::Cancel:
            if (owner)
                owner->Close(false);
            break;
        case Part::Keys:
        case Part::Hue:
        case Part::Saturation: break;
        }
    }

public:
    void Store()
    {
        if (owner && Changed())
            owner->Store(editor.Colors());
        zone.colors = editor.Colors();
    }

    //-----------------------------------------------------------------------
    // Mouse

    int ElementAt(float x, float y) const
    {
        for (size_t i = 0; i < elements.size(); i++) {
            auto r = elements[i].rect;
            if (elements[i].part == Part::Hue || elements[i].part == Part::Saturation)
                r.left -= thumb_r, r.right += thumb_r;
            if (UiContains(r, x, y))
                return int(i);
        }
        return -1;
    }

    void MouseDown(float x, float y, bool ctrl = false, bool shift = false)
    {
        show_focus = false;
        int at = ElementAt(x, y);
        if (at < 0 && y > area.top - 8.f && y < area.bottom + 4.f) // (a box may begin beside the keys' card)
            at = IndexOf(Part::Keys, 0);
        if (at < 0 || elements[size_t(at)].part != Part::Press) { // (its own click ends it)
            note_held = pressing;
            SetPressing(false);
        }
        if (at < 0) {
            FreeNote();
            Invalidate();
            return;
        }
        const Element& e = elements[size_t(at)];
        if (e.part == Part::Keys) {
            focus = Part::Keys, focus_index = 0;
            int hit = CellAt(x, y);
            if (shift && hit >= 0) {
                SelectBetween(anchor, hit);
                cell = hit;
                note_held = false;
                Relayout();
                return;
            }
            base = ctrl ? editor.Selection() : std::vector<bool>(size_t(Count()), false);
            if (hit >= 0) {
                cell = anchor = hit;
                if (ctrl && editor.Selected(size_t(hit))) { // (Ctrl on a selected key takes it out)
                    editor.Select(size_t(hit), false);
                    note_held = false;
                    Relayout();
                    return;
                }
            }
            auto o = Origin();
            from_x = (x - o.x) / size, from_y = (y - o.y) / size;
            drag = Drag::Keys;
            Capture(true);
            DragTo(x, y);
            return;
        }
        if (!e.enabled) {
            FreeNote();
            Invalidate();
            return;
        }
        focus = e.part, focus_index = e.index;
        if (e.part == Part::Hue || e.part == Part::Saturation) {
            pressed = at;
            drag = Drag::Bar;
            editor.Settle();
            Capture(true);
            DragTo(x, y);
            return;
        }
        pressed = at;
        Capture(true);
        Invalidate();
    }

    void DragTo(float x, float y)
    {
        if (drag == Drag::Bar) {
            if (pressed < 0 || pressed >= int(elements.size()))
                return;
            const Element e = elements[size_t(pressed)];
            SetBar(e.part, (x - e.rect.left) / std::max(1.f, e.rect.right - e.rect.left));
        } else if (drag == Drag::Keys) {
            // Held outside the keys: they scroll there
            bool outside = (y < area.top && scroll_y > 0) || (y > area.bottom && scroll_y < ContentH() - ViewH())
                || (x < area.left && scroll_x > 0) || (x > area.right && scroll_x < ContentW() - ViewW());
            if (outside)
                Timer(timer_drag, 40);
            else
                Timer(timer_drag, 0);
            auto o = Origin();
            to_x = (x - o.x) / size, to_y = (y - o.y) / size;
            editor.SelectBox(base, from_x, from_y, to_x, to_y);
            Relayout();
        }
    }

    void MouseMove(float x, float y)
    {
        if (drag != Drag::None) {
            DragTo(x, y);
            return;
        }
        int at = ElementAt(x, y), on = CellAt(x, y);
        if (at != hover || on != hover_cell) {
            hover = at, hover_cell = on;
            if (owner)
                owner->HideTip();
            Invalidate();
        }
    }

    void MouseLeave()
    {
        if (hover == -1 && hover_cell == -1)
            return;
        hover = hover_cell = -1;
        Invalidate();
    }

    void MouseUp(float x, float y, bool add = false)
    {
        int was = pressed;
        bool click = drag == Drag::None && was >= 0 && ElementAt(x, y) == was;
        LetGo();
        Capture(false);
        if (click)
            Press(was, add); // (last: it may close the window)
    }

    /// A drag or a press ends without doing anything more
    void LetGo()
    {
        if (drag == Drag::Bar)
            editor.Settle();
        if (drag == Drag::Keys)
            Timer(timer_drag, 0);
        drag = Drag::None;
        pressed = -1;
        FreeNote();
        Invalidate();
    }
    void FreeNote()
    {
        if (note_held) {
            note_held = false;
            Relayout();
        }
    }

    void RightClick(float x, float y)
    {
        int at = ElementAt(x, y);
        if (at >= 0)
            SlotMenu(elements[size_t(at)]);
    }

    void Wheel(int delta, bool sideways)
    {
        wheel += delta;
        int notches = wheel / WHEEL_DELTA;
        wheel %= WHEEL_DELTA;
        if (!notches)
            return;
        (sideways ? scroll_x : scroll_y) -= float(notches) * size;
        ClampScroll();
        hover_cell = -1;
        Invalidate();
    }

    /// A timer it asked for; the mouse is at x, y
    void Tick(UINT_PTR id, float x, float y)
    {
        if (id == timer_pressing) {
            SetPressing(false);
        } else if (id == timer_drag && drag == Drag::Keys) {
            scroll_y += y < area.top ? -size / 2 : y > area.bottom ? size / 2 : 0.f;
            scroll_x += x < area.left ? -size / 2 : x > area.right ? size / 2 : 0.f;
            ClampScroll();
            DragTo(x, y);
        }
    }

    void Deactivated()
    {
        SetPressing(false);
        MouseLeave();
    }

    const wchar_t* TipText()
    {
        tip_text.clear();
        if (drag != Drag::None)
            return tip_text.c_str();
        if (hover_cell >= 0 && hover_cell < Count()) {
            tip_text = names[size_t(hover_cell)] + L": " + CellColor(hover_cell);
        } else if (hover >= 0 && hover < int(elements.size())) {
            const Element& e = elements[size_t(hover)];
            switch (e.part) {
            case Part::Pick:
            case Part::SelectNone: break;
            case Part::Colored:
                tip_text = zone.keyboard ? T(L"Selects the keys that have a color of their own") : T(L"Selects the LEDs that have a color of their own");
                break;
            case Part::ClearAll:
                tip_text = zone.keyboard ? T(L"All keys show the look again. Undo brings the colors back.")
                                         : T(L"All LEDs show the look again. Undo brings the colors back.");
                break;
            case Part::Press: tip_text = T(L"Select keys by pressing them on the keyboard"); break;
            case Part::Swatch:
                tip_text = e.index < num_swatches ? std::wstring() : std::wstring(zone.keyboard ? T(L"Black: these keys stay dark") : T(L"Black: these LEDs stay dark"));
                break;
            case Part::Slot:
                if (palette == 0)
                    tip_text = ColorAt(e) ? T(L"Right-click to replace or remove this color")
                        : zone.keyboard    ? T(L"Saves the color of the selected keys here")
                                           : T(L"Saves the color of the selected LEDs here");
                break;
            case Part::Row: tip_text = lang::Fill(T(L"Colors in this row: %1"), { RowName() }); break;
            case Part::Clear:
                tip_text = zone.keyboard ? T(L"The selected keys show the look again") : T(L"The selected LEDs show the look again");
                break;
            default: break;
            }
        }
        return tip_text.c_str();
    }

    //-----------------------------------------------------------------------
    // Keyboard

private:
    /// The keys in the rectangle that two of them span
    void SelectBetween(int a, int b)
    {
        if (a < 0 || b < 0 || a >= Count() || b >= Count())
            return;
        const auto &p = Cells()[size_t(a)], &q = Cells()[size_t(b)];
        constexpr float in = 0.1f; // (only the keys themselves, not those that touch their edge)
        editor.SelectBox({}, std::min(p.x, q.x) + in, std::min(p.y, q.y) + in, std::max(p.x + p.w, q.x + q.w) - in,
                         std::max(p.y + p.h, q.y + q.h) - in);
    }

    int Focused() const { return IndexOf(focus, focus_index); }

    void FocusOn(int index)
    {
        if (index < 0 || index >= int(elements.size()))
            return;
        editor.Settle();
        focus = elements[size_t(index)].part;
        focus_index = elements[size_t(index)].index;
        if (focus == Part::Keys)
            Reveal(cell);
        Invalidate();
    }

    void NextStop(bool back)
    {
        int stops = elements.back().stop + 1; // (Cancel, the last one)
        int stop = elements[size_t(std::max(Focused(), 0))].stop;
        for (int n = 0; n < stops; n++) {
            stop = (stop + (back ? stops - 1 : 1)) % stops;
            for (size_t i = 0; i < elements.size(); i++)
                if (elements[i].stop == stop && elements[i].enabled) {
                    FocusOn(int(i));
                    return;
                }
        }
    }

    /// To the neighbor among the elements of the same stop
    void Neighbor(int dx, int dy)
    {
        int at = Focused();
        if (at < 0)
            return;
        const Element& e = elements[size_t(at)];
        auto middle = [](const D2D1_RECT_F& r) { return D2D1::Point2F((r.left + r.right) / 2, (r.top + r.bottom) / 2); };
        auto from = middle(e.rect);
        int best = -1;
        float least = 0;
        for (size_t i = 0; i < elements.size(); i++) {
            if (int(i) == at || elements[i].stop != e.stop || !elements[i].enabled)
                continue;
            auto to = middle(elements[i].rect);
            float x = to.x - from.x, y = to.y - from.y;
            bool same_row = std::fabs(y) < 4.f;
            if (dx ? !same_row || x * float(dx) <= 0 : same_row || y * float(dy) <= 0)
                continue;
            float far_off = dx ? std::fabs(x) : std::fabs(y) * 1000.f + std::fabs(x);
            if (best < 0 || far_off < least)
                best = int(i), least = far_off;
        }
        FocusOn(best);
    }

public:
    /// A key while "Press a key" is on; false: it isn't, and the key does what it always does
    bool PressedForSelection(WPARAM key, LPARAM info)
    {
        if (!pressing)
            return false;
        // (one held down repeats: it is selected already, or is the Enter that turned this on)
        if ((info & 1 << 30) && !(info & LPARAM(1) << 31))
            return true;
        if (unsigned scan = key_names::ScanOfMessage(key, info))
            for (int i = 0; i < Count(); i++) {
                if (Cells()[size_t(i)].scan != scan)
                    continue;
                // The first key starts a new selection, the next ones add to it
                if (!pressed_any)
                    editor.SelectNone();
                pressed_any = true;
                editor.Select(size_t(i));
                cell = anchor = i;
                focus = Part::Keys, focus_index = 0;
                Reveal(i);
                Timer(timer_pressing, pressing_ms);
                Relayout();
                break;
            }
        return true;
    }

    /// True: the key was for the window
    bool KeyDown(WPARAM key, bool ctrl = false, bool shift = false)
    {
        auto shown = [this] {
            show_focus = true;
            Invalidate();
        };
        if (ctrl && !shift) {
            switch (key) {
            case 'A':
                editor.SelectPick(Pick::All, false);
                Relayout();
                return true;
            case 'Z': Press(IndexOf(Part::Undo, 0)); return true;
            case 'Y': Press(IndexOf(Part::Redo, 0)); return true;
            default: break;
            }
        }
        if (ctrl && shift && key == 'Z') {
            Press(IndexOf(Part::Redo, 0));
            return true;
        }
        int at = Focused();
        const Part part = at >= 0 ? elements[size_t(at)].part : Part::Keys;
        if (flyout_keys::IsMenuKey(key, shift)) {
            if (at >= 0 && part == Part::Slot)
                SlotMenu(elements[size_t(at)]);
            return true;
        }
        switch (key) {
        case VK_ESCAPE:
            if (owner)
                owner->Close(true);
            return true;
        case VK_TAB:
            NextStop(shift);
            shown();
            return true;
        case VK_DELETE:
        case VK_BACK: Press(IndexOf(Part::Clear, 0)); return true;
        case VK_SPACE:
        case VK_RETURN:
            shown();
            if (part == Part::Keys) {
                if (cell < Count()) {
                    editor.Select(size_t(cell), !editor.Selected(size_t(cell)));
                    anchor = cell;
                }
                Relayout();
            } else {
                Press(at, ctrl || shift);
            }
            return true;
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN: {
            int dx = key == VK_LEFT ? -1 : key == VK_RIGHT ? 1 : 0, dy = key == VK_UP ? -1 : key == VK_DOWN ? 1 : 0;
            shown();
            if (part == Part::Keys) {
                if (Count() == 0)
                    return true;
                cell = lighting::keylayout::Next(editor.GetLayout(), cell, dx, dy);
                Reveal(cell);
                if (shift)
                    SelectBetween(anchor, cell);
                else
                    anchor = cell;
                Relayout();
            } else if (part == Part::Hue || part == Part::Saturation) {
                SetBar(part, BarValue(part) + float(dx ? dx : -dy) * 0.01f);
            } else {
                Neighbor(dx, dy);
            }
            return true;
        }
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
            shown();
            if (part == Part::Keys && (key == VK_HOME || key == VK_END)) {
                cell = key == VK_HOME ? 0 : std::max(Count() - 1, 0);
                Reveal(cell);
                if (shift)
                    SelectBetween(anchor, cell);
                else
                    anchor = cell;
                Relayout();
            } else if (part == Part::Hue || part == Part::Saturation) {
                SetBar(part, key == VK_HOME ? 0.f : key == VK_END ? 1.f : BarValue(part) + (key == VK_PRIOR ? 0.1f : -0.1f));
            }
            return true;
        default: return false;
        }
    }

    //-----------------------------------------------------------------------
    // Screen readers

private:
    std::wstring IdOf(const Element& e) const
    {
        auto numbered = [&](const wchar_t* s) { return s + std::to_wstring(e.index); };
        switch (e.part) {
        case Part::Pick: {
            int count = 0;
            return std::wstring(L"select-") + Picks(count)[e.index].id;
        }
        case Part::Colored: return L"select-colored";
        case Part::SelectNone: return L"select-none";
        case Part::Press: return L"press-a-key";
        case Part::Keys: return L"keys";
        case Part::Swatch: return numbered(L"color-");
        case Part::Slot: return numbered(L"slot-");
        case Part::Row: return L"color-set";
        case Part::Hue: return L"hue";
        case Part::Saturation: return L"saturation";
        case Part::Clear: return L"clear";
        case Part::ClearAll: return L"clear-all";
        case Part::Undo: return L"undo";
        case Part::Redo: return L"redo";
        case Part::Save: return L"save";
        case Part::Cancel: return L"cancel";
        }
        return {};
    }
    static std::wstring CellId(int i) { return L"key-" + std::to_wstring(i); }
    /// The cell an id is of, -1: none
    int CellOf(const std::wstring& id) const
    {
        if (id.compare(0, 4, L"key-") != 0)
            return -1;
        int i = int(std::wcstol(id.c_str() + 4, nullptr, 10));
        return i >= 0 && i < Count() ? i : -1;
    }
    int ElementOf(const std::wstring& id) const
    {
        for (size_t i = 0; i < elements.size(); i++)
            if (IdOf(elements[i]) == id)
                return int(i);
        return -1;
    }

public:
    std::vector<reader::Item> AccessItems() const override
    {
        using reader::Role;
        std::vector<reader::Item> items;
        auto line = [&](const wchar_t* id, std::wstring text, const D2D1_RECT_F& rect) {
            if (text.empty())
                return;
            reader::Item i;
            i.id = id, i.name = std::move(text), i.rect = rect;
            items.push_back(std::move(i));
        };
        line(L"heading", Heading(), heading_rect);
        line(L"note", note, note_rect);
        uint32_t current = none;
        bool has = editor.CommonColor(current) && current != none;
        for (const Element& e : elements) {
            if (e.part == Part::Keys) {
                // (a screen reader asks for one item at a time, and each time they are all made: of
                // thousands of LEDs, only those in view, which the arrow keys bring there)
                const bool all = Count() <= max_told;
                for (int i = 0; i < Count(); i++) {
                    auto rect = CellRect(i);
                    bool in_view = rect.bottom > area.top && rect.top < area.bottom && rect.right > area.left && rect.left < area.right;
                    if (!all && !in_view && i != cell && i != 0)
                        continue;
                    reader::Item k;
                    k.role = Role::Switch;
                    k.id = CellId(i);
                    k.name = names[size_t(i)];
                    k.value = CellColor(i);
                    k.on = editor.Selected(size_t(i));
                    k.rect = rect;
                    k.in_view = in_view;
                    k.stop = e.stop;
                    items.push_back(std::move(k));
                }
                line(L"summary", Summary(), summary_rect);
                continue;
            }
            reader::Item i;
            i.role = Role::Button;
            i.id = IdOf(e);
            i.name = e.text;
            i.enabled = e.enabled;
            i.rect = e.rect;
            i.stop = e.stop;
            switch (e.part) {
            case Part::Pick: i.name = lang::Fill(T(L"Select %1"), { e.text }); break;
            case Part::Colored: i.name = zone.keyboard ? T(L"Select the keys with a color of their own") : T(L"Select the LEDs with a color of their own"); break;
            case Part::SelectNone: i.name = T(L"Select none"); break;
            case Part::Press:
                i.role = Role::Switch;
                i.name = T(L"Select keys by pressing them on the keyboard");
                i.on = pressing;
                break;
            case Part::Swatch:
            case Part::Slot: {
                auto color = ColorAt(e);
                std::wstring place = std::to_wstring(e.index + 1);
                if (!color) {
                    i.name = lang::Fill(zone.keyboard ? T(L"Save the color of the selected keys in slot %1")
                                                      : T(L"Save the color of the selected LEDs in slot %1"),
                                        { place });
                    break;
                }
                i.role = Role::Choice;
                i.on = has && current == *color;
                i.name = lang::Fill(e.part == Part::Swatch ? T(L"Color %2")
                                        : palette == 0     ? T(L"Saved color %1, %2")
                                                           : T(L"%3 color %1, %2"),
                                    { place, reader::ColorName(*color), RowName() });
                break;
            }
            case Part::Row:
                i.name = T(L"Colors in the second row");
                i.value = RowName();
                break;
            case Part::Hue:
            case Part::Saturation:
                i.role = Role::Slider;
                i.number = int(std::lround(BarValue(e.part) * 100.f));
                if (e.part == Part::Hue && has)
                    i.value = reader::ColorName(current);
                break;
            default: break;
            }
            items.push_back(std::move(i));
        }
        return items;
    }
    std::wstring AccessFocus() const override
    {
        if (focus == Part::Keys)
            return Count() ? CellId(cell) : std::wstring();
        int at = Focused();
        return at >= 0 ? IdOf(elements[size_t(at)]) : std::wstring();
    }
    void AccessPress(const std::wstring& id) override
    {
        AccessSetFocus(id);
        if (int i = CellOf(id); i >= 0) {
            editor.Select(size_t(i), !editor.Selected(size_t(i)));
            Relayout();
        } else {
            Press(ElementOf(id));
        }
    }
    void AccessSet(const std::wstring& id, int number) override
    {
        int at = ElementOf(id);
        if (at < 0 || !elements[size_t(at)].enabled)
            return;
        if (Part part = elements[size_t(at)].part; part == Part::Hue || part == Part::Saturation) {
            editor.Settle();
            SetBar(part, float(std::clamp(number, 0, 100)) / 100.f);
            editor.Settle();
        }
    }
    void AccessSetFocus(const std::wstring& id) override
    {
        if (int i = CellOf(id); i >= 0) {
            cell = anchor = i;
            FocusOn(IndexOf(Part::Keys, 0));
        } else {
            FocusOn(ElementOf(id));
        }
    }
    float AccessScale() const override { return Scale(); }
};

} // namespace key_colors_window

#endif // KEYCOLORSVIEW_HPP_
