// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef FLYOUTPAGE_HPP_
#define FLYOUTPAGE_HPP_

#include "Access.hpp"
#include "FlyoutUI.hpp"

#include <string>

/**
 * A page of the flyout that lays itself out and draws itself in a scrolling viewport: the
 * Lighting page and the Audio page. The flyout owns the window, the tabs, the scrolling and the
 * keyboard focus order; the page works in its own coordinates, starting at y = 0, the flyout's
 * width wide.
 *
 * Keyboard: the flyout walks the page's controls with Tab / the arrow keys (FocusCount,
 * SetFocus); Space or Enter presses the focused control (KeyActivate), Left / Right move a
 * slider or step through choices (KeyStep).
 */
class FlyoutPage
{
public:
    virtual ~FlyoutPage() = default;

    /// Lay out for the given width; returns the content height. Coordinates start at y = 0.
    virtual float Layout(float width) = 0;
    virtual void Draw(const UiContext& ui) = 0;

    virtual void MouseMove(float x, float y) = 0;
    virtual void MouseLeave() = 0;
    /// Returns true if the press started an interaction (the flyout captures the mouse)
    virtual bool LButtonDown(float x, float y) = 0;
    virtual void LButtonUp(float x, float y) = 0;
    /// Returns true if there was something to open a menu for
    virtual bool RButtonUp(float x, float y) = 0;
    /// Returns true if the middle click did something
    virtual bool MButtonUp(float x, float y) = 0;
    /// Returns true if the wheel was used (over a slider); otherwise the flyout scrolls the page
    virtual bool Wheel(float x, float y, int delta) = 0;
    /// A line of help for what is at this point (a tooltip); empty where none is needed
    virtual std::wstring TipAt(float x, float y) const = 0;

    // Keyboard
    virtual int FocusCount() const = 0;
    /// -1: none
    virtual void SetFocus(int index, bool show) = 0;
    /// After Layout: the new index of the control last given focus with SetFocus, found again by
    /// what it is (a re-sorted or re-built page moves it), or -1 when it is gone. kFocusUntracked
    /// (the default): the page doesn't follow its controls, and the flyout keeps the index.
    static constexpr int kFocusUntracked = -2;
    virtual int FocusAfterLayout() const { return kFocusUntracked; }
    /// Where the focused control is (to scroll it into view)
    virtual D2D1_RECT_F FocusRect(int index) const = 0;
    /// Space / Enter on the focused control
    virtual void KeyActivate(int index) = 0;
    /// The menu key and Delete on the focused control; false when it has no use for them
    virtual bool KeyMenu(int index) = 0;
    virtual bool KeyDelete(int index) = 0;
    /// Left / Right (+-1), Page Up / Down (+-10), Home / End (-1000 / +1000) on the focused
    /// control; false when it isn't something that steps
    virtual bool KeyStep(int index, int delta) = 0;

    /// The page's controls and lines of text for screen readers, in reading order: `stop` is the
    /// index the functions above take, `rect` in the page's coordinates
    virtual std::vector<reader::Item> Describe() const = 0;

    /// Whether the page wants Tick about 30 times a second while it is on screen (level meters)
    virtual bool WantsTicks() const { return false; }
    /// Called about every 33 ms while the page is on screen and WantsTicks; true: repaint
    virtual bool Tick() { return false; }
    /// The page came on screen (the flyout opened on it, or its tab was chosen) or went
    virtual void Shown(bool /*visible*/) {}
    /// Release resources tied to the host's render target (device lost, teardown, preview bitmap)
    virtual void DiscardResources() {}
};

#endif // FLYOUTPAGE_HPP_
