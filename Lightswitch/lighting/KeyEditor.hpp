// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_KEYEDITOR_HPP_
#define LIGHTING_KEYEDITOR_HPP_

#include "KeyColors.hpp"
#include "KeyLayout.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace lighting {

/**
 * What the "Key colors" window works on: which keys are selected, their colors, and the steps back
 * and forward. The window draws it and passes on clicks and keys; nothing in here knows a window.
 */
class KeyEditor
{
public:
    static constexpr size_t max_steps = 100;

    KeyEditor() = default;
    KeyEditor(keylayout::Layout l, keycolors::Colors c) : layout(std::move(l)), selected(layout.cells.size())
    {
        keycolors::Trim(c);
        steps[0] = std::move(c);
    }

    const keylayout::Layout& GetLayout() const { return layout; }
    /// Another layout for the same LEDs: a device that has only now told where they are. The steps
    /// and what is selected stay.
    void SetLayout(keylayout::Layout l)
    {
        std::vector<bool> leds;
        for (size_t i = 0; i < selected.size(); i++) {
            size_t led = size_t(layout.cells[i].led);
            if (led >= leds.size())
                leds.resize(led + 1);
            leds[led] = selected[i];
        }
        layout = std::move(l);
        selected.assign(layout.cells.size(), false);
        for (size_t i = 0; i < selected.size(); i++)
            selected[i] = size_t(layout.cells[i].led) < leds.size() && leds[size_t(layout.cells[i].led)];
        Settle();
    }
    /// Other stored colors (a scene was applied): the steps start again from them
    void Restart(keycolors::Colors c)
    {
        keycolors::Trim(c);
        steps.assign(1, std::move(c));
        at = 0;
        Settle();
    }
    const keycolors::Colors& Colors() const { return steps[at]; }
    size_t Count() const { return layout.cells.size(); }
    uint32_t ColorOf(size_t cell) const { return keycolors::At(Colors(), size_t(layout.cells[cell].led)); }

    // Selecting
    bool Selected(size_t cell) const { return cell < selected.size() && selected[cell]; }
    /// What a selected key's light is under is selected with it
    void Share()
    {
        for (size_t i = 0; layout.shared && i < selected.size(); i++)
            for (size_t j = 0; selected[i] && j < selected.size(); j++)
                if (layout.cells[j].led == layout.cells[i].led)
                    selected[j] = true;
    }
    size_t SelectedCount() const { return size_t(std::count(selected.begin(), selected.end(), true)); }
    void Select(size_t cell, bool on = true)
    {
        if (cell < selected.size()) {
            selected[cell] = on;
            // (keys over one light go together)
            for (size_t i = 0; layout.shared && i < selected.size(); i++)
                if (layout.cells[i].led == layout.cells[cell].led)
                    selected[i] = on;
        }
        Settle();
    }
    void SelectNone()
    {
        selected.assign(selected.size(), false);
        Settle();
    }
    void SelectPick(keylayout::Pick pick, bool add)
    {
        for (size_t i = 0; i < selected.size(); i++)
            selected[i] = (add && selected[i]) || keylayout::Picked(pick, layout, i);
        Share();
        Settle();
    }
    /// What has a color of its own
    void SelectColored(bool add)
    {
        for (size_t i = 0; i < selected.size(); i++)
            selected[i] = (add && selected[i]) || ColorOf(i) != keycolors::none;
        Settle();
    }
    bool AnyColored() const
    {
        for (size_t i = 0; i < selected.size(); i++)
            if (ColorOf(i) != keycolors::none)
                return true;
        return false;
    }
    const std::vector<bool>& Selection() const { return selected; }
    void SetSelection(std::vector<bool> s)
    {
        if (s.size() == selected.size())
            selected = std::move(s);
        Share();
        Settle();
    }
    /// Every cell that touches the rectangle between two points (in keys), on top of `base`
    void SelectBox(const std::vector<bool>& base, float x0, float y0, float x1, float y1)
    {
        if (x0 > x1)
            std::swap(x0, x1);
        if (y0 > y1)
            std::swap(y0, y1);
        for (size_t i = 0; i < selected.size(); i++) {
            const auto& c = layout.cells[i];
            selected[i] = (i < base.size() && base[i]) || (x1 > c.x && x0 < c.x + c.w && y1 > c.y && y0 < c.y + c.h);
        }
        Share();
        Settle();
    }

    /// The color all selected cells have (`none`: the look), false when they differ or none is
    bool CommonColor(uint32_t& color) const
    {
        bool any = false;
        for (size_t i = 0; i < selected.size(); i++) {
            if (!selected[i])
                continue;
            uint32_t c = ColorOf(i);
            if (any && c != color)
                return false;
            color = c;
            any = true;
        }
        return any;
    }

    // Coloring
    /**
     * Gives the selected cells a color, or `keycolors::none` for the look underneath. `dragging`:
     * one of many on the way along a slider; until Settle they are one step back together.
     */
    bool Paint(uint32_t color, bool dragging = false)
    {
        keycolors::Colors c = Colors();
        bool changed = false;
        for (size_t i = 0; i < selected.size(); i++) {
            if (!selected[i])
                continue;
            size_t led = size_t(layout.cells[i].led);
            if (led >= keycolors::max_leds || keycolors::At(c, led) == color)
                continue;
            if (led >= c.size())
                c.resize(led + 1, keycolors::none);
            c[led] = color;
            changed = true;
        }
        if (changed) {
            keycolors::Trim(c);
            if (dragging && in_drag) {
                steps[at] = std::move(c);
            } else {
                steps.resize(at + 1);
                steps.push_back(std::move(c));
                if (steps.size() > max_steps)
                    steps.erase(steps.begin());
                at = steps.size() - 1;
            }
        }
        if (dragging)
            in_drag = in_drag || changed;
        else
            in_drag = false;
        return changed;
    }
    /// Every cell gives its color up, in one step; what is selected stays so
    bool ClearAll()
    {
        auto were = selected;
        selected.assign(selected.size(), true);
        bool changed = Paint(keycolors::none);
        selected = std::move(were);
        return changed;
    }
    /// The slider was let go: the next color is a step of its own
    void Settle() { in_drag = false; }

    bool CanUndo() const { return at > 0; }
    bool CanRedo() const { return at + 1 < steps.size(); }
    bool Undo()
    {
        Settle();
        return CanUndo() && (at--, true);
    }
    bool Redo()
    {
        Settle();
        return CanRedo() && (at++, true);
    }

private:
    keylayout::Layout layout;
    std::vector<bool> selected;
    std::vector<keycolors::Colors> steps { keycolors::Colors() };
    size_t at = 0;
    bool in_drag = false;
};

} // namespace lighting

#endif // LIGHTING_KEYEDITOR_HPP_
