// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef ACCESS_HPP_
#define ACCESS_HPP_

#include "Lang.hpp"
#include "WinSdk.h"

#include <d2d1.h>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

struct IRawElementProviderSimple;

/**
 * What the flyout tells screen readers (Narrator, NVDA, JAWS) and other assistive programs through
 * Windows' UI Automation. The flyout draws its controls itself, so Windows knows nothing of them:
 * each is described here by an Item, and a Window hands them out.
 *
 * Nothing of it runs until such a program asks: uiautomationcore.dll is loaded only then.
 */
namespace reader {

enum class Role
{
    Button,
    Switch, ///< on or off
    Choice, ///< one of several, `on` the chosen one
    Tab,
    Slider, ///< `number` between `low` and `high`
    Fold,   ///< shows or hides what belongs to it, `on`: shown
    Text,   ///< a line of text: nothing to press
};

struct Item
{
    Role role = Role::Text;
    std::wstring id;    ///< stays the same while the control is there, and no other has it
    std::wstring name;  ///< read out: it has to make sense without the controls around it
    std::wstring value; ///< a slider's value in words ("40 °C"), a button's present choice
    bool on = false;
    bool enabled = true;
    bool in_view = true; ///< not scrolled away
    int number = 0, low = 0, high = 100;
    D2D1_RECT_F rect {}; ///< in the window, in DIPs
    int stop = -1;       ///< its place among the keyboard's stops; -1: none (text)
};

/// The item with this id, or null
inline const Item* Find(const std::vector<Item>& items, const std::wstring& id)
{
    for (const auto& i : items)
        if (i.id == id)
            return &i;
    return nullptr;
}

/// Ids that came twice get a number, so that each is one control's
inline void MakeUnique(std::vector<Item>& items)
{
    for (size_t i = 0; i < items.size(); i++) {
        int n = 1;
        for (size_t j = i + 1; j < items.size(); j++)
            if (items[j].id == items[i].id)
                items[j].id += L"#" + std::to_wstring(++n);
    }
}

/// An item in a line, as a screen reader says it (for the design previews and the tests)
inline std::wstring ReadOut(const Item& i)
{
    std::wstring s = i.name;
    if (!i.value.empty())
        s += L", " + i.value;
    else if (i.role == Role::Slider)
        s += L", " + std::to_wstring(i.number);
    switch (i.role) {
    case Role::Button: s += L", button"; break;
    case Role::Switch: s += i.on ? L", switch, on" : L", switch, off"; break;
    case Role::Choice: s += i.on ? L", choice, selected" : L", choice"; break;
    case Role::Tab: s += i.on ? L", tab, selected" : L", tab"; break;
    case Role::Slider: s += L", slider"; break;
    case Role::Fold: s += i.on ? L", expanded" : L", collapsed"; break;
    case Role::Text: break;
    }
    return i.enabled ? s : s + L", unavailable";
}

/// A color in words, as a screen reader's user hears it: "red", "light blue", "dark green"
inline std::wstring ColorName(uint32_t rgb)
{
    int r = int(rgb >> 16 & 255), g = int(rgb >> 8 & 255), b = int(rgb & 255);
    int high = std::max({ r, g, b }), low = std::min({ r, g, b }), span = high - low;
    if (high < 24)
        return T(L"black"); // lang: a color, as a screen reader says it: "Color black"
    if (span * 100 < high * 12)
        return high > 200 ? T(L"white") : high > 90 ? T(L"grey") : T(L"dark grey"); // lang: a color, as a screen reader says it: "Color white"
    float hue = high == r ? 60.f * float(g - b) / float(span)
        : high == g       ? 120.f + 60.f * float(b - r) / float(span)
                          : 240.f + 60.f * float(r - g) / float(span);
    if (hue < 0.f)
        hue += 360.f;
    // (whole texts: "light" in front of a color isn't a word of its own in every language)
    struct Hue
    {
        float below;
        const wchar_t *plain, *light, *dark;
    };
    static constexpr Hue hues[] = {
        // lang: a color, as a screen reader says it: "Color light red"
        { 15.f, TLater(L"red"), TLater(L"light red"), TLater(L"dark red") },
        // lang: a color, as a screen reader says it
        { 42.f, TLater(L"orange"), TLater(L"light orange"), TLater(L"dark orange") },
        // lang: a color, as a screen reader says it
        { 68.f, TLater(L"yellow"), TLater(L"light yellow"), TLater(L"dark yellow") },
        // lang: a color, as a screen reader says it
        { 160.f, TLater(L"green"), TLater(L"light green"), TLater(L"dark green") },
        // lang: a color, as a screen reader says it: between green and blue
        { 200.f, TLater(L"cyan"), TLater(L"light cyan"), TLater(L"dark cyan") },
        // lang: a color, as a screen reader says it
        { 250.f, TLater(L"blue"), TLater(L"light blue"), TLater(L"dark blue") },
        // lang: a color, as a screen reader says it
        { 290.f, TLater(L"purple"), TLater(L"light purple"), TLater(L"dark purple") },
        // lang: a color, as a screen reader says it
        { 345.f, TLater(L"pink"), TLater(L"light pink"), TLater(L"dark pink") },
    };
    const Hue* name = std::find_if(std::begin(hues), std::end(hues), [hue](const Hue& h) { return hue < h.below; });
    if (name == std::end(hues))
        name = hues; // (red again, at the end of the circle)
    return T(high < 140 ? name->dark : span * 100 < high * 62 ? name->light : name->plain);
}

/// The window's side: all called on its thread
class Host
{
public:
    virtual ~Host() = default;
    /// What is in the window now, in reading order
    virtual std::vector<Item> AccessItems() const = 0;
    /// The id of what the keyboard is on; empty for nothing
    virtual std::wstring AccessFocus() const = 0;
    virtual void AccessPress(const std::wstring& id) = 0;
    virtual void AccessSet(const std::wstring& id, int number) = 0;
    virtual void AccessSetFocus(const std::wstring& id) = 0;
    /// Pixels to a DIP
    virtual float AccessScale() const = 0;
};

struct Shared;

class Window
{
public:
    /// `message`: posted to the window when Do has something to do
    Window(HWND hwnd, Host& host, std::wstring name, UINT message);
    ~Window(); ///< before the window is destroyed: whoever still holds an item is told it is gone
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    /// WM_GETOBJECT; false: not for UI Automation (DefWindowProc's)
    bool GetObject(WPARAM wParam, LPARAM lParam, LRESULT& result);
    /// What a client asked for, carried out once its call has returned
    void Do();
    /// The window has another title (another language)
    void Rename(std::wstring name);
    /// After each repaint: tells the clients what changed. Free while there are none.
    void Changed();
    /// The window's provider, with a reference for the caller (GetObject hands it to Windows; the
    /// unit tests ask it directly)
    IRawElementProviderSimple* Root() const;

private:
    std::shared_ptr<Shared> shared;
    std::vector<std::wstring> last_ids;
    Item last;
};

} // namespace reader

#endif // ACCESS_HPP_
