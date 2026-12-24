// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
// The "Key colors" window's decisions: where the keys are, what is stored, what the editor does,
// and the layout as OpenRGB sends it (from a pretend server on this PC, on a free port).

#include <winsock2.h>
#include <ws2tcpip.h>

#include "lighting/KeyColors.hpp"
#include "lighting/KeyEditor.hpp"
#include "lighting/KeyLayout.hpp"
#include "lighting/OpenRGBClient.hpp"

#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace lighting;
using keycolors::Colors;
using keycolors::none;
using keylayout::Layout;
using keylayout::Pick;

static int failures = 0;

static void Check(bool ok, const char* what)
{
    if (!ok) {
        failures++;
        std::printf("FAIL: key colors: %s\n", what);
    }
}

static int CellOf(const Layout& l, unsigned scan)
{
    for (size_t i = 0; i < l.cells.size(); i++)
        if (l.cells[i].scan == scan)
            return int(i);
    return -1;
}

static int CellNamed(const Layout& l, const std::wstring& name)
{
    for (size_t i = 0; i < l.cells.size(); i++)
        if (l.cells[i].name == name)
            return int(i);
    return -1;
}

static void StorageTests()
{
    const uint32_t red = 0xFF0000, green = 0x00FF00;
    Colors c { red, red, red, none, green, none, red };
    Check(keycolors::Encode(c) == L"00FF00:4;FF0000:0-2,6", "stored text");
    Check(keycolors::Decode(keycolors::Encode(c)) == c, "round trip");
    Check(keycolors::Encode({}).empty() && keycolors::Decode(L"").empty(), "no colors: no text");
    Check(keycolors::Encode({ none, none }).empty(), "only empty places: no text");
    Check(keycolors::Decode(keycolors::Encode({ none, red, none })) == Colors({ none, red }), "empty places at the end go");
    Check(keycolors::At(c, 4) == green && keycolors::At(c, 3) == none && keycolors::At(c, 99) == none,
          "an LED past the stored ones shows the look (the zone grew)");

    Colors all(keycolors::max_leds);
    for (size_t i = 0; i < all.size(); i++)
        all[i] = uint32_t(i * 977 & 0xFFFFFF);
    std::wstring text = keycolors::Encode(all);
    Check(text.size() < keycolors::max_text && keycolors::Decode(text) == all, "the largest zone, every LED another color");
    Check(keycolors::Encode(Colors(keycolors::max_leds + 50, red)) == L"FF0000:0-4095", "LEDs past the limit are left out");

    // Whatever an edited registry or file holds
    Check(keycolors::Decode(L"garbage").empty(), "garbage");
    Check(keycolors::Decode(L"FF0000").empty() && keycolors::Decode(L"FF0000:").empty() && keycolors::Decode(L":1").empty(), "cut off");
    Check(keycolors::Decode(L"FF00:1;1FF0000:2;GG0000:3").empty(), "bad colors");
    Check(keycolors::Decode(L"FF0000:x;00FF00:1") == Colors({ none, green }), "a bad part doesn't take the good one with it");
    Check(keycolors::Decode(L"FF0000:3-1;00ff00:0") == Colors({ green }), "a backward range is no range");
    Check(keycolors::Decode(L"FF0000:99999999999999999999").empty(), "an LED number out of this world");
    Check(keycolors::Decode(L"FF0000:4000-4000000000").size() == keycolors::max_leds, "a range past the limit is cut");
    Check(keycolors::Decode(std::wstring(keycolors::max_text + 1, L'0')).empty(), "too long");
    std::wstring again = L"FF0000:";
    for (int i = 0; i < 5000; i++)
        again += L"0-4095,";
    Check(keycolors::Decode(again).size() <= keycolors::max_leds, "the same LEDs over and over");
    Check(keycolors::Decode(L"FF0000:-5,7").empty(), "a minus sign");
}

static void PaintTests()
{
    const Colors c { none, 0x80FF00, 0x000000 };
    Check(keycolors::Over(&c, 1.f, 1, 0x123456) == 0x80FF00, "a key's color lies over the look");
    Check(keycolors::Over(&c, 1.f, 0, 0x123456) == 0x123456 && keycolors::Over(&c, 1.f, 7, 0x123456) == 0x123456,
          "a key without one shows the look");
    Check(keycolors::Over(&c, 0.25f, 1, 0x123456) == 0x204000, "at the look's level");
    Check(keycolors::Over(&c, 1.f, 2, 0x123456) == 0, "black is a color: that key is dark");
    Check(keycolors::Over(&c, 0.f, 1, 0) == 0, "brightness 0 is dark");
    Check(keycolors::Over(nullptr, 1.f, 1, 0x123456) == 0x123456, "a zone without key colors");
}

static void MoveTests()
{
    const uint32_t red = 0xFF0000, blue = 0x0000FF;
    keycolors::ByZone z { { "razer|old|led", { red } }, { "razer|older|led", { red } }, { "orgb|x|z", { red } } };
    auto changed = keycolors::MoveKey(z, "razer|old", "razer|new");
    Check(z.count("razer|new|led") && !z.count("razer|old|led") && z.count("razer|older|led") && z.count("orgb|x|z"),
          "a device under a new key keeps its key colors, others theirs");
    Check(changed.size() == 2, "both keys are to be written");
    z = { { "a|z", { red } }, { "b|z", { blue } } };
    keycolors::MoveKey(z, "a", "b");
    Check(z.size() == 1 && z["b|z"] == Colors({ blue }), "what the new key has stays");
    keycolors::MoveKey(z, "b", "");
    Check(z.empty(), "forgotten");
    z = { { "a|b", { red } }, { "a|c", { blue } } };
    keycolors::MoveKey(z, "a", "a|x");
    Check(z == keycolors::ByZone({ { "a|x|b", { red } }, { "a|x|c", { blue } } }), "moved once, also to a name that begins with the old one");
    z = { { "a|z", { red } } };
    Check(keycolors::MoveKey(z, "a", "a").empty() && z.size() == 1, "moved to itself");
}

static void SceneTests()
{
    auto wide = [](const std::string& s) { return std::wstring(s.begin(), s.end()); };
    auto narrow = [](const std::wstring& s) { return std::string(s.begin(), s.end()); };
    auto read = [&](const std::vector<std::vector<std::wstring>>& lines) {
        keycolors::InScene s;
        for (const auto& l : lines)
            s.Read(l, narrow);
        return s;
    };
    const keycolors::ByZone now { { "razer|a|led", { 0xFF0000 } } };
    keycolors::InScene saved { true, { { "razer|a|led", { none, 0x00FF00 } }, { "orgb|b|z", { 0x0000FF } } } };
    Check(saved.Lines(wide) == L"keycolors\nkeycolor\torgb|b|z\t0000FF:0\nkeycolor\trazer|a|led\t00FF00:1\n", "scene: the lines");
    auto back = read({ { L"keycolors" }, { L"keycolor", L"orgb|b|z", L"0000FF:0" }, { L"keycolor", L"razer|a|led", L"00FF00:1" } });
    Check(back.named && back.zones == saved.zones && back.Applied(now) == saved.zones, "scene: read back, it replaces the colors set now");
    Check(keycolors::InScene().Lines(wide).empty() && read({ { L"zone", L"x", L"1" } }).Applied(now) == now,
          "scene: one that doesn't know of them leaves them alone");
    Check(read({ { L"keycolors" } }).Applied(now).empty(), "scene: one saved without any takes them away");
    keycolors::InScene bad = read({ { L"keycolor" }, { L"keycolor", L"x" }, { L"keycolor", L"x", L"nonsense" }, { L"" } });
    Check(!bad.named && bad.zones.empty(), "scene: broken lines");
    Check(!keycolors::InScene().Read({ L"mode", L"a", L"b" }, narrow), "scene: another line isn't one of these");
}

static void LayoutTests()
{
    // Razer: the SDK's six rows of 22
    Layout l = keylayout::FromRazer(true, 0x0241, 6, 22);
    Check(l.keys, "a Razer keyboard shows keys");
    int esc = CellOf(l, 0x01), a = CellOf(l, 0x1E), space = CellOf(l, 0x39), num0 = CellOf(l, 0x52);
    Check(esc >= 0 && l.cells[size_t(esc)].led == 1, "Esc is LED 1 of the matrix");
    Check(a >= 0 && l.cells[size_t(a)].led == 3 * 22 + 2, "A is in row 3, column 2");
    Check(space >= 0 && l.cells[size_t(space)].led == 5 * 22 + 7 && l.cells[size_t(space)].w >= 6, "Space, as wide as it is");
    Check(num0 >= 0 && l.cells[size_t(num0)].w == 2, "number pad 0 is two wide");
    std::set<int> leds;
    for (const auto& c : l.cells) {
        Check(c.led >= 0 && c.led < 6 * 22, "an LED of the matrix");
        Check(leds.insert(c.led).second, "each LED once");
        Check(c.x >= 0 && c.y >= 0 && c.x + c.w <= l.width && c.y + c.h <= l.height, "inside the picture");
        for (const auto& o : l.cells)
            Check(&o == &c || o.x + o.w <= c.x || c.x + c.w <= o.x || o.y + o.h <= c.y || c.y + c.h <= o.y, "no key lies on another");
    }
    int macro = CellNamed(l, L"M1"), macro5 = CellNamed(l, L"M5");
    Check(macro >= 0 && l.cells[size_t(macro)].led == 1 * 22 && macro5 >= 0 && l.cells[size_t(macro5)].led == 5 * 22, "the macro keys at the left");
    Check(l.cells.size() > 100 && l.cells.size() < 6 * 22, "places without a key are left blank");

    // The BlackWidow V4 Pro: a column of macro keys before them, light bars below
    l = keylayout::FromRazer(true, 0x028D, 8, 23);
    esc = CellOf(l, 0x01);
    Check(esc >= 0 && l.cells[size_t(esc)].led == 2, "V4 Pro: Esc after the dial");
    int m1 = CellNamed(l, L"M1");
    Check(m1 >= 0 && l.cells[size_t(m1)].led == 5 * 23 + 1, "V4 Pro: M1 at the bottom left");
    leds.clear();
    for (const auto& c : l.cells)
        leds.insert(c.led);
    Check(leds.count(6 * 23) && leds.count(8 * 23 - 1), "V4 Pro: the light bars are there too");

    l = keylayout::FromRazer(true, 0x1234, 6, 16);
    Check(!l.keys && l.cells.size() == 96, "an unknown matrix is a grid, every place of it");
    l = keylayout::FromRazer(false, 0x1234, 1, 19);
    Check(l.cells.size() == 19 && l.height == 1 && l.cells[18].led == 18, "LEDs in a row");
    // Lights that go around the device
    for (auto [pid, columns, lights] : { std::tuple { 0x0C05, 19u, 19u }, { 0x00AA, 13u, 13u }, { 0x00AB, 13u, 13u }, { 0x00A4, 9u, 8u } }) {
        l = keylayout::FromRazer(false, uint16_t(pid), 1, columns);
        std::set<int> each;
        for (const auto& c : l.cells)
            each.insert(c.led);
        Check(l.cells.size() == lights && each.size() == lights && *each.begin() == 0 && *each.rbegin() == int(lights) - 1 && l.height > 1,
              "each light once, where it is");
    }
    Check(keylayout::FromRazer(false, 0x00AA, 1, 11).height == 1, "a Basilisk with other lights than expected: a row");
    // The Pro Type Ergo: 19 lights under all its keys
    l = keylayout::FromRazer(true, 0x02C4, 1, 19);
    std::set<int> under;
    for (const auto& c : l.cells) {
        under.insert(c.led);
        for (const auto& o : l.cells)
            Check(&o == &c || o.x + o.w <= c.x || c.x + c.w <= o.x || o.y + o.h <= c.y || c.y + c.h <= o.y, "Ergo: no key lies on another");
    }
    Check(l.keys && l.shared && under.size() == 19 && *under.rbegin() == 18, "Ergo: a keyboard, and every light can be reached");
    auto light = [&](unsigned scan) { int c = CellOf(l, uint16_t(scan)); return c < 0 ? -1 : l.cells[size_t(c)].led; };
    Check(light(0x01) == 1 && light(0x1E) == 2 && light(0x10) == 2 && light(0x11) == 3 && light(0x1C) == 12 && light(0x4E) == 18, "Ergo: keys over their lights");
    for (unsigned scan : { 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x145, 0x148, 0x150, 0x14B, 0x14D, 0x137, 0x52, 0x53 })
        Check(light(scan) > 0, "Ergo: no key left out");
    {
        KeyEditor e(l, {});
        const uint32_t red = 0xFF0000;
        e.Select(size_t(CellOf(l, 0x1E))); // A
        Check(e.Selected(size_t(CellOf(l, 0x10))) && !e.Selected(size_t(CellOf(l, 0x11))), "Ergo: Q goes with A, W does not");
        e.Paint(red);
        Check(e.ColorOf(size_t(CellOf(l, 0x02))) == red && e.Colors().size() == 3 && e.Colors()[2] == red, "and has its color: one light is stored");
        e.Select(size_t(CellOf(l, 0x10)), false);
        Check(e.SelectedCount() == 0, "taken out together too");
    }
    Check(keylayout::FromRazer(true, 0, 0, 0).cells.empty(), "no layout known");

    // Chains
    l = keylayout::FromChain(100);
    Check(l.cells.size() == 100 && l.height > 1 && l.width >= 16, "a long strip goes over several rows");
    for (size_t i = 0; i < l.cells.size(); i++)
        Check(l.cells[i].led == int(i), "in chain order");
    Check(keylayout::FromChain(0).cells.empty() && keylayout::FromChain(100000).cells.size() == keycolors::max_leds, "none, and too many");

    // OpenRGB: a small matrix with a hole, a wide key and an LED the matrix leaves out
    const uint32_t x = 0xFFFFFFFF;
    std::vector<uint32_t> map { 0, 1, 2, x, //
                                3, 3, 4, 5 };
    std::vector<std::wstring> names { L"Key: Q", L"Key: W", L"Key: E", L"Key: Left Shift", L"Key: Z", L"Key: X", L"Logo" };
    l = keylayout::FromMatrix(4, 2, map, 7, names);
    int q = CellOf(l, 0x10), shift = CellOf(l, 0x2A), logo = CellNamed(l, L"Logo");
    Check(l.keys && l.cells.size() == 7, "matrix: every LED once");
    Check(q >= 0 && l.cells[size_t(q)].x == 0 && l.cells[size_t(q)].y == 0, "matrix: Q top left");
    Check(shift >= 0 && l.cells[size_t(shift)].w == 2, "matrix: an LED at two places is a wide key");
    Check(logo >= 0 && l.cells[size_t(logo)].y > 2 && l.cells[size_t(logo)].kind == keylayout::Kind::None, "matrix: the logo below the keys");
    // Nonsense from the server
    l = keylayout::FromMatrix(1000, 1000, map, 7, names);
    Check(l.cells.size() == 7, "a matrix that doesn't add up: chain order");
    l = keylayout::FromMatrix(2, 2, { 9, 9, x, 77 }, 3, {});
    Check(l.cells.size() == 3 && !l.keys, "a matrix of LEDs the zone hasn't");
    l = keylayout::FromMatrix(0, 0, {}, 4, { L"Key: A" });
    Check(l.cells.size() == 4 && l.cells[0].scan == 0x1E, "no matrix: names still count");

    // A German keyboard as OpenRGB names it: the names say where the letters are there
    auto german = [](wchar_t c) -> unsigned { return c == L'Z' ? 0x15 : c == L'Y' ? 0x2C : c == L'Ö' ? 0x27 : c == L'Q' ? 0x10 : 0; };
    l = keylayout::FromMatrix(4, 1, { 0, 1, 2, 3 }, 4, { L"Key: Q", L"Key: Z", L"Key: Y", L"Key: Ö" }, german);
    Check(l.cells[1].scan == 0x15 && l.cells[2].scan == 0x2C && l.cells[3].scan == 0x27, "German names give German places");
    l = keylayout::FromMatrix(4, 1, { 0, 1, 2, 3 }, 4, { L"Key: Q", L"Key: Z", L"Key: Y", L"Key: ;" }, german);
    Check(l.cells[1].scan == 0x2C && l.cells[2].scan == 0x15, "US names give US places");

    // LampArray: positions in micrometers, keys by their usage
    std::vector<keylayout::Lamp> lamps { { 1000, 1000, 0x04 }, { 20000, 1000, 0x16 }, { 39000, 1000, 0x07 }, { 58000, 1000, 0x09 },
                                         { 10000, 20000, 0x1D }, { 200, 60000, 0 } };
    l = keylayout::FromLamps(true, lamps);
    a = CellOf(l, 0x1E);
    Check(l.keys && a >= 0 && l.cells[size_t(a)].led == 0, "lamps: A is lamp 0");
    Check(l.cells.back().led == 5 && l.cells.back().kind == keylayout::Kind::None, "lamps: the light below the keys comes last");
    l = keylayout::FromLamps(false, std::vector<keylayout::Lamp>(12));
    Check(l.cells.size() == 12 && l.height == 1, "lamps without positions: chain order");
    std::vector<keylayout::Lamp> bar(60);
    for (unsigned i = 0; i < 60; i++)
        bar[i].x = 1000 * (60 - i); // (lamp 59 is the leftmost)
    l = keylayout::FromLamps(false, bar);
    Check(l.cells.size() == 60 && l.width <= 30 && l.cells[0].led == 59, "a long bar of lamps goes over several rows, left to right");
    l = keylayout::FromLamps(false, { { 0, 0, 0 }, { 1, 0, 0 }, { 2, 0, 0 }, { 4000000000u, 4000000000u, 0 } });
    Check(l.cells.size() == 4 && l.width < 300, "lamps kilometers apart: chain order");
    Check(keylayout::FromLamps(true, {}).cells.empty(), "no lamps");

    // One part of a split strip
    Layout strip = keylayout::FromChain(60);
    l = keylayout::Part(strip, 20, 20);
    Check(l.cells.size() == 20 && l.cells[0].led == 20 && l.cells[0].x == 0 && l.height == 1, "a part keeps its LED numbers and starts a row");
    Check(keylayout::Part(strip, 0, 60).cells.size() == 60 && keylayout::Part(strip, 90, 5).cells.empty(), "all of it, and none");
}

static void MoveInLayoutTests()
{
    Layout l = keylayout::FromRazer(true, 0x0241, 6, 22);
    int s = CellOf(l, 0x1F), a = CellOf(l, 0x1E), space = CellOf(l, 0x39), esc = CellOf(l, 0x01);
    Check(keylayout::Next(l, s, -1, 0) == a && keylayout::Next(l, a, 1, 0) == s, "left and right along a row");
    int down = CellOf(l, 0x2E);
    Check(keylayout::Next(l, down, 0, 1) == space, "down from C is Space");
    Check(keylayout::Next(l, esc, -1, 0) == esc && keylayout::Next(l, esc, 0, -1) == esc, "the edge holds");
    // From any key every other can be reached
    std::set<int> seen { 0 };
    std::vector<int> open { 0 };
    while (!open.empty()) {
        int at = open.back();
        open.pop_back();
        for (auto [dx, dy] : { std::pair { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } })
            if (int n = keylayout::Next(l, at, dx, dy); seen.insert(n).second)
                open.push_back(n);
    }
    Check(seen.size() == l.cells.size(), "arrow keys reach every key");
    Check(keylayout::Next({}, 0, 1, 0) == -1, "no cells");

    auto count = [&](Pick p) {
        size_t n = 0;
        for (size_t i = 0; i < l.cells.size(); i++)
            n += keylayout::Picked(p, l, i);
        return n;
    };
    Check(count(Pick::Letters) == 26 && count(Pick::Numbers) == 10 && count(Pick::Wasd) == 4 && count(Pick::Arrows) == 4
              && count(Pick::FunctionKeys) == 12 && count(Pick::Numpad) == 17 && count(Pick::All) == l.cells.size(),
          "ready-made selections");
    Layout strip = keylayout::FromChain(9);
    size_t other = 0, first = 0, second = 0;
    for (size_t i = 0; i < 9; i++) {
        other += keylayout::Picked(Pick::EveryOther, strip, i);
        first += keylayout::Picked(Pick::FirstHalf, strip, i);
        second += keylayout::Picked(Pick::SecondHalf, strip, i);
    }
    Check(other == 5 && first == 5 && second == 4, "selections of a strip");
}

static void EditorTests()
{
    const uint32_t red = 0xFF0000, blue = 0x0000FF;
    KeyEditor e(keylayout::FromChain(5), { none, red });
    uint32_t c = 0;
    Check(!e.CommonColor(c) && !e.CanUndo() && !e.Paint(blue), "nothing selected: nothing to color");
    e.Select(1);
    Check(e.CommonColor(c) && c == red, "the selected key's color");
    e.Select(2);
    Check(!e.CommonColor(c), "different colors");
    Check(e.Paint(blue) && e.Colors() == Colors({ none, blue, blue }) && e.CommonColor(c) && c == blue, "colored");
    Check(!e.Paint(blue) && e.CanUndo(), "the same again is no step");
    Check(e.Paint(none) && e.Colors().empty(), "cleared: back to the look");
    Check(e.Undo() && e.Undo() && !e.Undo() && e.Colors() == Colors({ none, red }), "back to the start");
    Check(e.Redo() && e.Colors() == Colors({ none, blue, blue }), "forward");
    e.Paint(0x111111);
    Check(!e.CanRedo(), "a new color ends the way forward");
    // Along a slider: many colors, one step
    for (uint32_t v = 1; v < 50; v++)
        e.Paint(v, true);
    e.Settle();
    Check(e.Undo() && e.ColorOf(1) == 0x111111, "a drag is one step");
    for (uint32_t v = 1; v < 300; v++)
        e.Paint(v);
    int steps = 0;
    while (e.Undo())
        steps++;
    Check(steps == int(KeyEditor::max_steps) - 1, "the steps back are limited");

    KeyEditor box(keylayout::FromRazer(true, 0x0241, 6, 22), {});
    box.SelectBox({}, 3.9f, 4.9f, 1.1f, 2.1f); // (drawn from the bottom right)
    Check(box.SelectedCount() >= 6, "a box");
    size_t before = box.SelectedCount();
    auto base = box.Selection();
    box.SelectBox(base, 15, 0, 15.5f, 0.5f);
    Check(box.SelectedCount() == before + 1, "a box added to the selection");
    box.SelectPick(Pick::Arrows, false);
    box.SelectPick(Pick::Wasd, true);
    Check(box.SelectedCount() == 8, "a ready-made selection added");
    box.SelectNone();
    Check(box.SelectedCount() == 0, "none");
    // Everything with a color, and all of it cleared at once
    KeyEditor some(keylayout::FromChain(6), { none, red, none, blue });
    some.Select(5);
    Check(some.AnyColored(), "some have a color of their own");
    some.SelectColored(false);
    Check(some.SelectedCount() == 2 && some.Selected(1) && some.Selected(3), "those are selected");
    some.SelectNone();
    some.Select(0);
    some.SelectColored(true);
    Check(some.SelectedCount() == 3, "or added to the selection");
    some.SelectNone();
    some.Select(2);
    Check(some.ClearAll() && some.Colors().empty() && !some.AnyColored() && some.SelectedCount() == 1, "all cleared, whatever is selected");
    Check(!some.ClearAll() && some.Undo() && some.Colors() == Colors({ none, red, none, blue }) && !some.CanUndo(), "in one step, that can be taken back");
    KeyEditor empty;
    Check(empty.Count() == 0 && !empty.Paint(red) && empty.Colors().empty(), "an empty layout");
}

//---------------------------------------------------------------------------
// The layout from OpenRGB, over its protocol, from a pretend server on 127.0.0.1

struct Packet
{
    std::vector<uint8_t> b;
    template <typename V> Packet& Put(V v)
    {
        const auto* p = reinterpret_cast<const uint8_t*>(&v);
        b.insert(b.end(), p, p + sizeof(v));
        return *this;
    }
    Packet& Text(const std::string& s)
    {
        Put(uint16_t(s.size() + 1));
        b.insert(b.end(), s.begin(), s.end());
        b.push_back(0);
        return *this;
    }
};

static std::vector<uint8_t> KeyboardPacket(uint32_t protocol, const std::vector<uint32_t>& matrix, bool names)
{
    Packet p;
    p.Put(uint32_t(0)).Put(int32_t(orgb::DEVICE_TYPE_KEYBOARD)).Text("Made-up Keyboard").Text("Maker").Text("").Text("").Text("").Text("");
    p.Put(uint16_t(0)).Put(int32_t(0)); // no modes
    p.Put(uint16_t(2));
    for (int zone = 0; zone < 2; zone++) {
        const uint32_t leds = zone ? 1 : 3;
        p.Text(zone ? "Logo" : "Keyboard").Put(int32_t(zone ? 0 : 2)).Put(leds).Put(leds).Put(leds);
        if (zone) {
            p.Put(uint16_t(0));
        } else {
            p.Put(uint16_t(matrix.size() * 4));
            for (uint32_t v : matrix)
                p.Put(v);
        }
        p.Put(uint16_t(0)); // segments (from protocol 4)
        p.Put(uint32_t(0)); // flags (5)
        if (protocol >= 6)
            p.Put(int32_t(-1)).Put(uint16_t(0)).Text("");
    }
    p.Put(uint16_t(4));
    if (names)
        for (const char* n : { "Key: A", "Key: B", "Key: C", "Logo LED" }) {
            p.Text(n);
            if (protocol < 6)
                p.Put(uint32_t(7));
        }
    if (names)
        p.Put(uint16_t(0)); // colors
    uint32_t size = uint32_t(p.b.size());
    memcpy(p.b.data(), &size, 4);
    return p.b;
}

/// Answers one client: the protocol version, one controller, its data
static bool FromServer(uint32_t protocol, const std::vector<uint8_t>& controller, std::vector<orgb::Controller>& out)
{
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = sizeof(addr);
    bool ok = listener != INVALID_SOCKET && bind(listener, reinterpret_cast<sockaddr*>(&addr), size) == 0
        && listen(listener, 1) == 0 && getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &size) == 0;
    if (!ok) {
        closesocket(listener);
        return false;
    }
    std::thread server([&] {
        SOCKET s = accept(listener, nullptr, nullptr);
        auto read = [&](void* to, int n) {
            for (int got = 0; got < n;) {
                int r = recv(s, static_cast<char*>(to) + got, n - got, 0);
                if (r <= 0)
                    return false;
                got += r;
            }
            return true;
        };
        auto answer = [&](uint32_t id, const std::vector<uint8_t>& body) {
            Packet p;
            for (char c : { 'O', 'R', 'G', 'B' })
                p.b.push_back(uint8_t(c));
            p.Put(uint32_t(0)).Put(id).Put(uint32_t(body.size()));
            p.b.insert(p.b.end(), body.begin(), body.end());
            send(s, reinterpret_cast<const char*>(p.b.data()), int(p.b.size()), 0);
        };
        uint32_t header[4];
        while (read(header, 16)) {
            std::vector<char> body(header[3]);
            if (!body.empty() && !read(body.data(), int(body.size())))
                break;
            if (header[2] == 40)
                answer(40, Packet().Put(protocol).b);
            else if (header[2] == 0 && protocol >= 6)
                answer(0, Packet().Put(uint32_t(1)).Put(uint32_t(5)).b);
            else if (header[2] == 0)
                answer(0, Packet().Put(uint32_t(1)).b);
            else if (header[2] == 1)
                answer(1, controller);
        }
        closesocket(s);
    });
    {
        orgb::Client client;
        ok = client.Connect("127.0.0.1", ntohs(addr.sin_port), 2000) && client.GetControllers(out);
    }
    closesocket(listener); // (ends an accept nobody came to)
    server.join();
    return ok;
}

static void OpenRGBTests()
{
    const uint32_t x = 0xFFFFFFFF;
    for (uint32_t protocol : { 5u, 6u }) {
        std::vector<orgb::Controller> c;
        bool ok = FromServer(protocol, KeyboardPacket(protocol, { 2, 2, 0, 1, 2, x }, true), c);
        Check(ok && c.size() == 1 && c[0].zones.size() == 2, "OpenRGB: a keyboard is read");
        if (!ok || c.size() != 1 || c[0].zones.size() != 2)
            continue;
        const auto& z = c[0].zones[0];
        Check(z.matrix_width == 2 && z.matrix_height == 2 && z.matrix == std::vector<uint32_t>({ 0, 1, 2, x }), "OpenRGB: the matrix");
        Check(c[0].LedNames(0, 3) == std::vector<std::string>({ "Key: A", "Key: B", "Key: C" })
                  && c[0].LedNames(3, 1) == std::vector<std::string>({ "Logo LED" }) && c[0].LedNames(4, 9).empty(),
              "OpenRGB: the LEDs' names, by zone");
        // A matrix that doesn't add up, and a list of names that stops
        c.clear();
        ok = FromServer(protocol, KeyboardPacket(protocol, { 90000, 90000, 0, 1 }, false), c);
        Check(ok && c.size() == 1 && c[0].zones[0].matrix.empty() && c[0].zones[0].leds_count == 3 && c[0].led_names.empty(),
              "OpenRGB: without a usable layout the device still works");
    }
}

int KeyColorTests()
{
    failures = 0;
    StorageTests();
    PaintTests();
    MoveTests();
    SceneTests();
    LayoutTests();
    MoveInLayoutTests();
    EditorTests();
    OpenRGBTests();
    return failures;
}
