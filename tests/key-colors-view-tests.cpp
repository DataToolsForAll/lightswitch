// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
// The "Key colors" window as it is used: clicks, drags, keys and screen readers on the view itself,
// with a pretend owner in place of the window and the lighting. No window is opened.

#include "KeyColorsView.hpp"

#include <cstdio>
#include <set>
#include <string>

using namespace key_colors_window;
using lighting::keycolors::Colors;

namespace {

int failures = 0;

void Check(bool ok, const char* what)
{
    if (!ok) {
        failures++;
        std::printf("FAIL: key colors window: %s\n", what);
    }
}

constexpr uint32_t red = 0xFF0000, black = 0x000000;

struct Pretend final : public Owner
{
    std::optional<KeyZone> zone;
    lighting::CustomColors custom;
    int palette = 0, row_choice = 0, slot_choice = 0;
    int closed = 0, asked = 0, stored = 0;
    std::optional<Colors> shown;
    Colors store;
    UINT pressing = 0, dragging = 0;
    bool captured = false;

    std::optional<KeyZone> Zone() override { return zone; }
    lighting::CustomColors CustomColors() override { return custom; }
    void SetCustomColor(int slot, std::optional<uint32_t> c) override { custom[size_t(slot)] = c; }
    int Palette() override { return palette; }
    void SetPalette(int p) override { palette = p; }
    void Show(std::optional<Colors> c) override { shown = std::move(c); }
    void Store(const Colors& c) override
    {
        store = c;
        stored++;
        zone->colors = c;
    }
    void Redraw() override { }
    void Capture(bool on) override { captured = on; }
    void SetTimer(UINT_PTR id, UINT ms) override { (id == timer_pressing ? pressing : dragging) = ms; }
    void HideTip() override { }
    int RowMenu(const D2D1_RECT_F&, int) override { return row_choice; }
    int SlotMenu(const D2D1_RECT_F&, bool, bool) override { return slot_choice; }
    void Close(bool ask) override { (ask ? asked : closed)++; }
};

KeyZone Keyboard()
{
    KeyZone z;
    z.key = "keyboard";
    z.device = L"Keyboard";
    z.name = L"Keys";
    z.keyboard = z.shown = true;
    z.layout = lighting::keylayout::FromRazer(true, 0, 6, 22);
    return z;
}

/// A view with its pretend owner, and what the tests ask of it
struct Used
{
    Pretend owner;
    View view;

    explicit Used(KeyZone z, float w = 904, float h = 541) : view(z, &owner)
    {
        owner.zone = z;
        view.SetSize(w, h, 96);
        view.Update();
    }
    const Element* Find(Part part, int index = 0) const
    {
        for (const auto& e : view.Elements())
            if (e.part == part && e.index == index)
                return &e;
        return nullptr;
    }
    std::optional<reader::Item> Item(const std::wstring& id) const
    {
        for (auto& i : view.AccessItems())
            if (i.id == id)
                return i;
        return std::nullopt;
    }
    int Cell(unsigned scan) const
    {
        const auto& cells = view.Editor().GetLayout().cells;
        for (size_t i = 0; i < cells.size(); i++)
            if (cells[i].scan == scan)
                return int(i);
        return -1;
    }
    static D2D1_POINT_2F Middle(const D2D1_RECT_F& r) { return { (r.left + r.right) / 2, (r.top + r.bottom) / 2 }; }
    D2D1_POINT_2F KeyAt(unsigned scan) const { return Middle(Item(L"key-" + std::to_wstring(Cell(scan)))->rect); }
    void Click(D2D1_POINT_2F p, bool ctrl = false, bool shift = false)
    {
        view.MouseMove(p.x, p.y);
        view.MouseDown(p.x, p.y, ctrl, shift);
        view.MouseUp(p.x, p.y, ctrl || shift);
    }
    void Click(Part part, int index = 0, bool add = false)
    {
        if (const Element* e = Find(part, index))
            Click(Middle(e->rect), add);
        else
            Check(false, "an element that should be there");
    }
    size_t Selected() const { return view.Editor().SelectedCount(); }
    uint32_t ColorOf(unsigned scan) const { return view.Editor().ColorOf(size_t(Cell(scan))); }
    LPARAM Message(unsigned scan) const { return LPARAM((scan & 0xFF) << 16 | (scan & 0x100 ? 1 << 24 : 0)); }
};

void MouseTests()
{
    Used u(Keyboard());
    const unsigned a = 0x1E, s = 0x1F, d = 0x20, q = 0x10, esc = 0x01;
    Check(!u.Find(Part::Swatch, 2)->enabled && !u.Find(Part::Clear)->enabled, "no color to choose while nothing is selected");
    u.Click(Part::Swatch, 2);
    Check(!u.owner.shown && !u.view.Changed(), "a color without keys does nothing");

    u.Click(u.KeyAt(a));
    Check(u.Selected() == 1 && u.view.Editor().Selected(size_t(u.Cell(a))), "a click selects one key");
    u.Click(u.KeyAt(s), true);
    Check(u.Selected() == 2, "Ctrl adds one");
    u.Click(u.KeyAt(s), true);
    Check(u.Selected() == 1, "Ctrl takes it out again");
    u.Click(u.KeyAt(d), false, true);
    Check(u.Selected() == 2, "Shift selects from the last one clicked up to there");
    u.Click(u.KeyAt(q));
    Check(u.Selected() == 1, "a plain click starts anew");

    // A drag over three keys, and the button let go outside the window
    auto from = u.KeyAt(a), to = u.KeyAt(d);
    u.view.MouseDown(from.x, from.y);
    Check(u.owner.captured, "a drag holds the mouse");
    u.view.MouseMove(to.x, to.y);
    u.view.MouseUp(-50, -50);
    Check(u.Selected() == 3 && !u.owner.captured && u.owner.dragging == 0, "a drag selects the keys it passes");

    u.Click(Part::Swatch, 2);
    Check(u.ColorOf(a) == red && u.ColorOf(d) == red && u.ColorOf(q) == none, "a color goes to the selected keys only");
    Check(u.owner.shown && *u.owner.shown == u.view.Editor().Colors() && u.owner.stored == 0, "it shows on the device, and isn't stored");
    u.Click(Part::Swatch, num_swatches);
    Check(u.ColorOf(a) == black, "black is a color too");
    u.Click(Part::Undo);
    Check(u.ColorOf(a) == red && u.Find(Part::Redo)->enabled, "Undo");
    u.Click(Part::Clear);
    Check(u.ColorOf(a) == none && !u.owner.shown, "Clear gives the look back; the device shows what is stored");
    u.Click(Part::Undo);
    u.Click(Part::Undo);
    Check(!u.view.Changed() && !u.owner.shown && !u.Find(Part::Undo)->enabled, "undone to the start");
    u.Click(Part::Redo);
    Check(u.ColorOf(a) == red, "Redo");

    // The ready-made selections
    u.Click(Part::Pick, 0);
    Check(u.Selected() == u.view.Editor().Count(), "All");
    u.Click(Part::SelectNone);
    Check(u.Selected() == 0, "None");
    u.Click(Part::Pick, 3);
    Check(u.Selected() == 4 && u.view.Editor().Selected(size_t(u.Cell(a))), "WASD");
    u.Click(Part::Pick, 4, true);
    Check(u.Selected() == 8, "Ctrl adds the arrows");

    // A press that is let go elsewhere does nothing
    auto save = Used::Middle(u.Find(Part::Save)->rect);
    u.view.MouseDown(save.x, save.y);
    u.view.MouseUp(save.x - 300, save.y);
    Check(u.owner.closed == 0 && u.owner.stored == 0, "a press let go elsewhere");
    u.Click(Part::Save);
    Check(u.owner.stored == 1 && u.owner.closed == 1 && u.owner.store == u.view.Editor().Colors(), "Save stores and closes");
    Used c(Keyboard());
    c.Click(c.KeyAt(esc));
    c.Click(Part::Swatch, 2);
    c.Click(Part::Cancel);
    Check(c.owner.stored == 0 && c.owner.closed == 1 && c.owner.asked == 0, "Cancel stores nothing and closes");
}

void BarTests()
{
    Used u(Keyboard());
    u.Click(u.KeyAt(0x1E));
    auto hue = u.Find(Part::Hue)->rect, sat = u.Find(Part::Saturation)->rect;
    float y = (hue.top + hue.bottom) / 2;
    u.view.MouseDown(hue.left + 1, y);
    for (int i = 0; i < 20; i++)
        u.view.MouseMove(hue.left + (hue.right - hue.left) * float(i) / 30.f, y);
    u.view.MouseMove(hue.left + (hue.right - hue.left) / 3.f, y);
    u.view.MouseUp(hue.left, y);
    uint32_t green = u.ColorOf(0x1E);
    Check((green >> 8 & 255) > 250 && (green >> 16) < 12 && (green & 255) < 12, "a third along the hues is green");
    // To white and back: the color it was made from is remembered
    y = (sat.top + sat.bottom) / 2;
    u.view.MouseDown(sat.left, y);
    Check(u.ColorOf(0x1E) == 0xFFFFFF, "no saturation is white");
    u.view.MouseMove(sat.right, y);
    u.view.MouseUp(sat.right, y);
    Check(u.ColorOf(0x1E) == green, "back from white to the same color");
    u.Click(Part::Undo);
    Check(u.ColorOf(0x1E) == green, "a drag is one step");
    u.Click(Part::Undo);
    Check(u.ColorOf(0x1E) == none && !u.view.Changed(), "and so was the one before");
}

void SlotTests()
{
    Used u(Keyboard());
    u.owner.custom[2] = 0x123456;
    u.view.Update();
    u.Click(u.KeyAt(0x1E));
    Check(!u.Find(Part::Slot, 0)->enabled && u.Find(Part::Slot, 2)->enabled, "an empty slot needs a color to save");
    u.Click(Part::Slot, 2);
    Check(u.ColorOf(0x1E) == 0x123456, "a saved color");
    u.Click(Part::Slot, 0);
    Check(u.owner.custom[0] == 0x123456u, "a click on an empty slot saves the color");
    u.owner.slot_choice = 2;
    auto at = Used::Middle(u.Find(Part::Slot, 0)->rect);
    u.view.RightClick(at.x, at.y);
    Check(!u.owner.custom[0], "removed from the slot's menu");
    u.owner.row_choice = 3; // (the second palette)
    u.Click(Part::Row);
    Check(u.owner.palette == 2, "another row of colors");
    u.Click(Part::Slot, 5);
    Check(u.ColorOf(0x1E) == palettes[1].colors[5], "a color from it");
}

void KeyboardTests()
{
    Used u(Keyboard());
    const unsigned a = 0x1E;
    Check(u.view.KeyDown(VK_HOME) && u.view.AccessFocus() == L"key-0", "Home");
    u.view.KeyDown(VK_SPACE);
    Check(u.Selected() == 1, "Space selects the key");
    u.view.KeyDown(VK_DOWN);
    u.view.KeyDown(VK_RIGHT);
    Check(u.Selected() == 1 && u.view.AccessFocus() != L"key-0", "the arrow keys move without selecting");
    u.view.KeyDown(VK_RIGHT, false, true);
    u.view.KeyDown(VK_DOWN, false, true);
    Check(u.Selected() >= 4, "with Shift they select");
    u.view.KeyDown('A', true);
    Check(u.Selected() == u.view.Editor().Count(), "Ctrl+A");

    // Tab goes around, one stop at a time, and never to what can't be used
    std::vector<std::wstring> stops;
    for (int i = 0; i < 12; i++) {
        u.view.KeyDown(VK_TAB);
        stops.push_back(u.view.AccessFocus());
    }
    Check(stops[0] == L"color-0" && stops[1] == L"hue" && stops[2] == L"saturation" && stops[3] == L"save" && stops[4] == L"cancel"
              && stops[5] == L"select-all" && stops[6].compare(0, 4, L"key-") == 0 && stops[7] == L"color-0",
          "Tab goes from stop to stop");
    for (int i = 0; i < 12; i++)
        u.view.KeyDown(VK_TAB, false, true);
    Check(u.view.AccessFocus().compare(0, 4, L"key-") == 0 || u.view.AccessFocus() == L"color-0", "and back with Shift");

    // To the colors: the arrows go along the row and to the one below
    while (u.view.AccessFocus() != L"color-0")
        u.view.KeyDown(VK_TAB);
    u.view.KeyDown(VK_RIGHT);
    u.view.KeyDown(VK_RIGHT);
    Check(u.view.AccessFocus() == L"color-2", "along the colors");
    u.view.KeyDown(VK_RETURN);
    Check(u.ColorOf(a) == red, "Enter chooses the color");
    u.view.KeyDown(VK_DOWN);
    Check(u.view.AccessFocus() == L"slot-2", "down to the second row");
    u.view.KeyDown('Z', true);
    Check(u.ColorOf(a) == none, "Ctrl+Z");
    u.view.KeyDown('Y', true);
    Check(u.ColorOf(a) == red, "Ctrl+Y");
    u.view.KeyDown(VK_DELETE);
    Check(u.ColorOf(a) == none, "Delete gives the look back");
    while (u.view.AccessFocus() != L"hue")
        u.view.KeyDown(VK_TAB);
    u.view.KeyDown(VK_RIGHT);
    Check(u.ColorOf(a) != none, "an arrow moves the hue");
    u.view.KeyDown(VK_ESCAPE);
    Check(u.owner.asked == 1 && u.owner.closed == 0, "Esc asks before it closes");
}

void PressTests()
{
    Used u(Keyboard());
    u.Click(u.KeyAt(0x10));
    u.Click(Part::Press);
    Check(u.view.Pressing() && u.owner.pressing == pressing_ms, "\"Press a key\" is on");
    Check(u.view.PressedForSelection(VK_ESCAPE, u.Message(0x01)) && u.Selected() == 1 && u.owner.asked == 0,
          "Esc is selected, and closes nothing");
    u.view.PressedForSelection(VK_UP, u.Message(0x148));
    u.view.PressedForSelection(VK_NUMPAD8, u.Message(0x48));
    Check(u.Selected() == 3 && u.view.Editor().Selected(size_t(u.Cell(0x148))) && u.view.Editor().Selected(size_t(u.Cell(0x48))),
          "an arrow and the number pad's key are two");
    Check(u.view.PressedForSelection(VK_F24, u.Message(0x76)) && u.Selected() == 3, "a key it hasn't");
    u.view.Tick(timer_pressing, 0, 0);
    Check(!u.view.Pressing() && u.owner.pressing == 0 && !u.view.PressedForSelection(VK_ESCAPE, u.Message(0x01)), "it ends by itself");
    u.Click(Part::Press);
    u.Click(Part::Press);
    Check(!u.view.Pressing(), "or by a second click");
    u.Click(Part::Press);
    u.view.Deactivated();
    Check(!u.view.Pressing(), "or with another window");

    // The Enter that turned it on by keyboard, still held down, isn't one of the keys
    Used h(Keyboard());
    while (h.view.AccessFocus() != L"press-a-key")
        h.view.AccessSetFocus(L"press-a-key");
    h.view.KeyDown(VK_RETURN);
    Check(h.view.Pressing() && h.view.PressedForSelection(VK_RETURN, h.Message(0x1C) | 1 << 30) && h.Selected() == 0,
          "a key held down since before");
    h.view.PressedForSelection(VK_SNAPSHOT, h.Message(0x137) | LPARAM(3) << 30);
    Check(h.Selected() == 1, "Print Screen, of which only the letting go is told");

    // A click ends it, and does what it was made on: the line that goes must not move the keys away under it
    for (auto [w, height] : { std::pair(533.f, 330.f), std::pair(667.f, 352.f), std::pair(904.f, 541.f) }) {
        Used c(Keyboard(), w, height);
        c.Click(Part::Press);
        auto at = c.KeyAt(0x3B);
        c.view.MouseDown(at.x, at.y);
        c.view.MouseMove(at.x + 1, at.y);
        c.view.MouseUp(at.x + 1, at.y);
        Check(!c.view.Pressing() && c.Selected() == 1 && c.view.Editor().Selected(size_t(c.Cell(0x3B))), "a click on a key while keys are pressed");
        c.Click(Part::Press);
        c.Click(Part::Pick, 3);
        Check(!c.view.Pressing() && c.Selected() == 4, "a click on a button while keys are pressed");
        c.Click(Part::Press);
        c.Click(c.KeyAt(0x3B), true);
        Used plain(Keyboard(), w, height);
        plain.Click(Part::Pick, 3);
        plain.Click(plain.KeyAt(0x3B), true);
        Check(c.Selected() == 5 && c.Find(Part::Keys)->rect.top == plain.Find(Part::Keys)->rect.top, "and its line is gone after it");
    }

    using key_names::ScanOfMessage;
    Check(ScanOfMessage(VK_PAUSE, 0x45 << 16) == 0x45 && ScanOfMessage(VK_NUMLOCK, LPARAM(0x145) << 16) == 0x145
              && ScanOfMessage(VK_NUMLOCK, 0x45 << 16) == 0x145,
          "Pause and Num Lock share a code");
    Check(ScanOfMessage(VK_SHIFT, LPARAM(0x136) << 16) == 0x36 && ScanOfMessage(VK_SHIFT, 0x2A << 16) == 0x2A, "both Shifts");
    Check(ScanOfMessage(VK_SNAPSHOT, 0x54 << 16) == 0x137 && ScanOfMessage(VK_RETURN, LPARAM(0x11C) << 16) == 0x11C
              && ScanOfMessage(VK_RETURN, 0x1C << 16) == 0x1C && ScanOfMessage(0, 0) == 0,
          "Print Screen, both Enters, nothing");
}

void ReaderTests()
{
    KeyZone z = Keyboard();
    Used u(z);
    auto items = u.view.AccessItems();
    std::set<std::wstring> ids;
    bool named = true, in_window = true;
    for (const auto& i : items) {
        ids.insert(i.id);
        named &= !i.name.empty();
        in_window &= i.rect.left >= 0 && i.rect.right <= 904.5f && i.rect.top >= 0 && i.rect.bottom <= 541.5f && i.rect.left < i.rect.right;
    }
    Check(ids.size() == items.size() && named, "every control has a name and an id of its own");
    Check(in_window, "every control lies in the window");
    std::wstring key = L"key-" + std::to_wstring(u.Cell(0x149));
    auto page_up = u.Item(key);
    Check(page_up && page_up->name == L"Page Up" && page_up->value == L"shows the look" && !page_up->on
              && page_up->role == reader::Role::Switch,
          "a key in words");
    u.view.AccessPress(key);
    Check(u.Item(key)->on && u.view.AccessFocus() == key, "a screen reader selects it");
    u.view.AccessPress(L"color-2");
    Check(u.Item(key)->value == L"red" && u.Item(L"color-2")->on, "and gives it a color");
    u.view.AccessSet(L"hue", 67);
    Check(u.Item(key)->value == L"blue" && u.Item(L"hue")->number == 67, "or moves a slider");
    u.view.AccessPress(L"key-99999");
    u.view.AccessPress(L"no such thing");
    u.view.AccessSet(L"save", 3);
    u.view.AccessSetFocus(L"key--1");
    Check(u.owner.closed == 0, "an id that isn't there does nothing");
    u.view.AccessPress(L"cancel");
    Check(u.owner.closed == 1, "a button");
}

/// Many keys at once: a box from beside the keys, a second one added, what is colored, and all cleared
void BoxTests()
{
    Used u(Keyboard());
    const unsigned a = 0x1E, d = 0x20, j = 0x24, l = 0x26;
    auto box = [&](D2D1_POINT_2F from, D2D1_POINT_2F to, bool ctrl) {
        u.view.MouseDown(from.x, from.y, ctrl);
        u.view.MouseMove(to.x, to.y);
        u.view.MouseUp(to.x, to.y, ctrl);
    };
    Check(!u.Find(Part::ClearAll)->enabled && !u.Find(Part::Colored)->enabled, "nothing colored: nothing to clear");
    box(u.KeyAt(a), u.KeyAt(d), false);
    box(u.KeyAt(j), u.KeyAt(l), true);
    Check(u.Selected() == 6, "Ctrl adds a second box to the first");
    u.Click(Part::Swatch, 2);
    u.Click(Part::SelectNone);
    Check(u.Find(Part::ClearAll)->enabled && !u.Find(Part::Clear)->enabled, "Clear all needs no selection");
    u.Click(Part::Colored);
    Check(u.Selected() == 6 && u.Find(Part::Clear)->enabled, "Colored selects them again");
    u.Click(Part::SelectNone);
    u.Click(Part::ClearAll);
    Check(!u.view.Editor().AnyColored() && u.ColorOf(a) == none && u.ColorOf(l) == none && u.owner.stored == 0, "Clear all: every key gives its color up, stored only with Save");
    u.Click(Part::Undo);
    Check(u.ColorOf(a) == red && u.ColorOf(l) == red, "Undo brings them back");
    // From the margin left of the keys' card to its other corner: everything
    const auto keys = u.Find(Part::Keys)->rect;
    box({ keys.left - 6.f, keys.top + 1.f }, { keys.right - 1.f, keys.bottom - 1.f }, false);
    Check(u.Selected() == u.view.Editor().Count(), "a box may begin beside the keys");
}

/// Another language while the window is open: the keys' names follow, and what was painted stays
void LanguageTests()
{
    Used u(Keyboard());
    const std::wstring key = L"key-" + std::to_wstring(u.Cell(0x01));
    u.view.AccessPress(key);
    u.view.AccessPress(L"color-2");
    static lang::Table table;
    table.code = "xx";
    table.entries.push_back({ lang::Hash(L"Escape"), L"Fluchttaste" });
    table.entries.push_back({ lang::Hash(L"Save"), L"Sichern" });
    table.Sort();
    lang::current.store(&table);
    u.view.LanguageChanged();
    auto item = u.Item(key);
    Check(item && item->name == L"Fluchttaste", "a key's name in the new language");
    Check(u.Find(Part::Save) && u.Find(Part::Save)->text == L"Sichern", "a button's text in the new language");
    Check(item && item->on && u.view.Changed() && u.ColorOf(0x01) == u.owner.shown->at(size_t(u.view.Editor().GetLayout().cells[size_t(u.Cell(0x01))].led)),
          "what is selected and painted stays");
    lang::current.store(nullptr);
    u.view.LanguageChanged();
    Check(u.Item(key)->name == L"Escape", "and back");
}

/// What is said of LEDs doesn't call them keys, and the other way round
void WordTests()
{
    for (bool keyboard : { false, true }) {
        KeyZone z = Keyboard();
        if (!keyboard) {
            z.keyboard = false;
            z.layout = lighting::keylayout::FromChain(20);
        }
        Used u(z);
        u.view.AccessPress(L"key-3");
        std::wstring said;
        for (auto [part, index] : { std::pair(Part::Swatch, num_swatches), std::pair(Part::Slot, 0), std::pair(Part::Clear, 0) }) {
            auto at = Used::Middle(u.Find(part, index)->rect);
            u.view.MouseMove(at.x, at.y);
            Check(*u.view.TipText() != 0, "a tooltip");
            said += u.view.TipText() + std::wstring(L"\n");
        }
        for (const auto& i : u.view.AccessItems())
            said += i.name + L"\n";
        Check((said.find(L"LEDs") != std::wstring::npos) != keyboard && (said.find(L"keys") != std::wstring::npos) == keyboard,
              "keys are called keys, LEDs LEDs");
    }
}

/// A screen reader asks for one item at a time, and each time all of them are gone through
void ManyTests()
{
    KeyZone z;
    z.key = "panel";
    z.device = L"Panel";
    z.shown = true;
    z.layout = lighting::keylayout::FromChain(4096);
    Used u(z);
    Check(u.view.AccessItems().size() < 700, "only the LEDs that can be seen are told of when there are thousands");
    u.view.KeyDown(VK_END);
    auto last = u.Item(L"key-4095");
    Check(last && last->in_view && u.view.AccessFocus() == L"key-4095", "the one the keyboard is on always is");
    u.view.Wheel(120 * 200, false);
    Check(u.Item(L"key-4095") && u.Item(L"key-0"), "also when it is scrolled away");
}

void ChangeTests()
{
    // The device goes and comes back
    KeyZone z = Keyboard();
    Used u(z);
    u.Click(u.KeyAt(0x1E));
    u.Click(Part::Swatch, 2);
    auto kept = u.owner.zone;
    u.owner.zone = std::nullopt;
    u.view.Update();
    Check(u.Item(L"note")->name.find(L"isn’t connected") != std::wstring::npos && u.ColorOf(0x1E) == red, "gone: said, and nothing lost");
    // A scene brought other colors while the user has changes: the user's stay
    u.owner.zone = kept;
    u.owner.zone->colors = Colors(5, 0x00FF00);
    u.view.Update();
    Check(u.ColorOf(0x1E) == red && u.view.Changed(), "a scene doesn't take the user's changes");
    // Without changes the window shows what is stored now
    Used v(z);
    v.owner.zone->colors = Colors(5, 0x00FF00);
    v.view.Update();
    Check(!v.view.Changed() && v.view.Editor().Colors() == Colors(5, 0x00FF00), "a scene's colors show");

    // Lamps whose places are read only later: what was done stays with the LEDs
    KeyZone chain;
    chain.key = "chain";
    chain.device = L"Lamps";
    chain.shown = true;
    chain.layout = lighting::keylayout::FromChain(20);
    Used w(chain);
    w.view.AccessPress(L"key-7");
    w.view.AccessPress(L"color-2");
    for (auto& c : w.owner.zone->layout.cells)
        c.x = float(19 - c.led);
    std::reverse(w.owner.zone->layout.cells.begin(), w.owner.zone->layout.cells.end());
    w.view.Update();
    Check(w.view.Editor().GetLayout().cells[12].led == 7 && w.view.Editor().Selected(12) && w.Selected() == 1
              && w.view.Editor().ColorOf(12) == red,
          "another layout, the same LEDs");
    w.view.KeyDown('Z', true);
    Check(!w.view.Changed(), "and its steps back");
}

void SizeTests()
{
    // A keyboard that isn't lit has a line more to say, and the most ready-made selections: on the smallest
    // window the colors still lie under the keys, not over them
    for (auto [w, h] : { std::pair(533.f, 330.f), std::pair(600.f, 313.f), std::pair(667.f, 352.f), std::pair(600.f, 400.f) }) {
        KeyZone z = Keyboard();
        z.shown = false;
        Used u(z, w, h);
        Check(u.Find(Part::Swatch)->rect.top >= u.Find(Part::Keys)->rect.bottom, "the colors under the keys on a small window");
        Check(u.Item(L"note") && u.Item(L"note")->name.find(L"isn’t lit") != std::wstring::npos, "and a screen reader still says that it isn't lit");
    }
    // Any size, any number of LEDs: nothing overlaps the keys' place, and the last LED can be reached
    for (auto [w, h] : { std::pair(533.f, 330.f), std::pair(640.f, 280.f), std::pair(667.f, 352.f), std::pair(600.f, 400.f), std::pair(659.f, 500.f), std::pair(904.f, 541.f), std::pair(2500.f, 1300.f) })
        for (unsigned leds : { 0u, 2u, 61u, 129u, 4096u }) {
            KeyZone z;
            z.key = "strip";
            z.device = L"A light with a name that is much longer than anyone would think of giving to a light";
            z.shown = leds != 61;
            z.layout = lighting::keylayout::FromChain(leds);
            if (leds == 129) { // (a keyboard has the most ready-made selections)
                z.layout = Keyboard().layout;
                leds = unsigned(z.layout.cells.size());
            }
            Used u(z, w, h);
            const Element* keys = u.Find(Part::Keys);
            bool apart = true, inside = true;
            for (const auto& e : u.view.Elements()) {
                if (&e != keys)
                    apart &= e.rect.top >= keys->rect.bottom || e.rect.bottom <= keys->rect.top;
                inside &= e.rect.left >= 0 && e.rect.right <= w && e.rect.bottom <= h;
            }
            Check(apart && inside && keys->rect.bottom - keys->rect.top >= 39.9f, "the parts lie apart, inside the window");
            u.view.KeyDown(VK_END);
            if (leds) {
                auto last = u.Item(L"key-" + std::to_wstring(leds - 1));
                Check(last && last->in_view && last->rect.bottom <= keys->rect.bottom + 0.1f && last->rect.top >= keys->rect.top - 0.1f,
                      "the last LED scrolls into view");
            }
            u.view.KeyDown(VK_SPACE);
            Check(u.Selected() == (leds ? 1u : 0u), "and can be selected");
        }
    using lighting::keylayout::CellSize;
    auto keyboard = Keyboard().layout;
    Check(CellSize(keyboard, 870, 400) > 34.f && CellSize(keyboard, 870, 400) * keyboard.width <= 870.5f, "a keyboard fills the width");
    Check(CellSize(keyboard, 100, 100) == 14.f && CellSize({}, 100, 100) > 0, "never too small to click");
}

} // namespace

int KeyColorViewTests()
{
    failures = 0;
    MouseTests();
    BarTests();
    SlotTests();
    KeyboardTests();
    PressTests();
    ReaderTests();
    BoxTests();
    LanguageTests();
    WordTests();
    ManyTests();
    ChangeTests();
    SizeTests();
    return failures;
}
