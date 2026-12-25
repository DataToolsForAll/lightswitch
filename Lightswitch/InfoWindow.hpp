// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// A window that says one thing and asks for an answer: a heading, text, and at most a line to
// copy, a longer text to scroll, a progress bar, check boxes and buttons. Like Windows' own task
// dialog, which has room for one check box only and none for a long text. Its controls are
// Windows' standard ones, so the keyboard and screen readers work as in any dialog.

#ifndef INFOWINDOW_HPP_
#define INFOWINDOW_HPP_

#include "WinSdk.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace info_window {

/// What the window shows. Whatever is empty takes no room.
struct Page
{
    struct Choice
    {
        int id = 0;
        std::wstring text;
        bool on = false;
    };
    struct Button
    {
        int id = 0;
        std::wstring text;
    };

    std::wstring heading, text;
    std::wstring command;                ///< a line to select and copy
    std::wstring long_label, long_text;  ///< scrolled; gives way first where the screen is small
    std::optional<int> percent;          ///< a progress bar; -1: busy, for how long is not known
    std::wstring small_print;            ///< (on a screen too small for the page, all its texts go into one that scrolls)
    Button link;                         ///< a line of text to click, under the texts; pressed like a button
    std::vector<Choice> choices;
    std::vector<Button> buttons;
    int enter = 0;                       ///< the button that Enter presses and that has the focus at first; 0: the first one
    int closes = 0;                      ///< the button Escape and the window's X stand for; 0: they do nothing
    bool icon = false;                   ///< the program's icon beside the heading
    bool shield = false;                 ///< ... or, with `icon`, the shield of what asks for administrator rights
};

class Window
{
public:
    Window() = default;
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    /// Makes the window, hidden, for the monitor the pointer is on. `width`: of its contents, at 96 dpi.
    /// With an `owner` it stands over that window, which takes no input until it is closed
    bool Create(const std::wstring& caption, int width, HWND owner = nullptr);
    /// Shows this page: other contents, the window as high as they need, its middle kept
    void Set(const Page& page);
    /// Only the progress and the text under the heading (no control is made anew)
    void SetProgress(int percent, const std::wstring& text);
    /// Whether a check box of the page is ticked now
    bool Ticked(int id) const;
    /// Another text on a button, until the next page ("Copied"); a screen reader says it
    void SetButtonText(int id, const std::wstring& text);

    /// A button was pressed or a check box changed; true closes the window
    std::function<bool(int id)> on_press;
    /// A message of the owner's (WM_APP and up, or WM_TIMER), sent to Handle(); true closes the window
    std::function<bool(UINT message, WPARAM wparam, LPARAM lparam)> on_message;

    /// Shows the window and runs until it is closed, or the program quits
    void Run();
    HWND Handle() const { return hwnd; }

private:
    HWND hwnd = nullptr, owner = nullptr;
    UINT dpi = 96;
    int width = 0;
    HFONT font = nullptr, heading_font = nullptr;
    Page page;
    int strip = 0;        ///< where the buttons' grey strip begins
    int wide = 0;         ///< of the contents, in pixels: `width`, or what the screen asks for
    bool compact = false; ///< the screen is too small for the page: its texts scroll
    bool closing = false;
    HWND focus = nullptr;

    int Scale(int v) const { return MulDiv(v, int(dpi), 96); }
    void MakeFonts();
    HWND Child(const wchar_t* cls, const std::wstring& text, DWORD style, int id, DWORD ex_style = 0);
    int TextHeight(const std::wstring& text, HFONT with, int wide) const;
    int TextWidth(const std::wstring& text) const;
    void Build(int had_focus);
    /// Puts everything in its place; returns the height of the contents, with `long_height` for the long text
    int Layout(int long_height);
    /// False when the page is higher than the screen
    bool Fit();
    void Announce();
    int EnterButton() const;
    void Press(int id);
    /// The owner takes input again: before this window goes, or Windows would bring up another program's
    void FreeOwner();
    void Paint(HDC dc);
    LRESULT Handle(UINT message, WPARAM wparam, LPARAM lparam);
    static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
};

/// Asks one question and returns the button's id. `question`: its first paragraph is the heading, what
/// follows it is said below. `closes`: what Escape and the window's X answer; `enter`: the button with the
/// focus. Over `owner`, or in the middle of the screen where there is none to be seen.
int Ask(HWND owner, const std::wstring& caption, const std::wstring& question, std::vector<Page::Button> buttons, int enter, int closes);

} // namespace info_window

#endif // INFOWINDOW_HPP_
