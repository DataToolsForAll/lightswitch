// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// What the settings windows share so they look like one program's: the program's icon in the
// title bar, and one height for a row of fields, so its text sits on one line.

#ifndef WINDOWPARTS_HPP_
#define WINDOWPARTS_HPP_

#include "WinSdk.h"

#include "LangUse.hpp"
#include "ResourceIds.h"

#include <commctrl.h>

#include <algorithm>
#include <string>

namespace window_parts {

/// The room on the monitor that a window is on (or nearest to), without the taskbar
inline RECT WorkArea(HWND hwnd)
{
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcWork;
}

/// A window's place, moved and made smaller where it has to be to lie within `work`
inline RECT FitInto(const RECT& work, int x, int y, int width, int height)
{
    width = std::min(width, int(work.right - work.left));
    height = std::min(height, int(work.bottom - work.top));
    x = std::clamp(x, int(work.left), int(work.right) - width);
    y = std::clamp(y, int(work.top), int(work.bottom) - height);
    return { x, y, x + width, y + height };
}

/// Where a window goes that gets `wider`: as far left as it takes to stay in `work`, and no wider than that
inline RECT Widened(const RECT& work, const RECT& frame, int wider)
{
    RECT at = frame;
    if (wider <= 0)
        return at;
    LONG now = frame.right - frame.left, width = std::max(now, std::min(now + LONG(wider), work.right - work.left));
    if (frame.left + width > work.right)
        at.left = std::min(frame.left, std::max(work.left, work.right - width));
    at.right = at.left + width;
    return at;
}

/// Makes a window larger, for texts that need the room (see Widened)
inline void Grow(HWND hwnd, int wider, int taller)
{
    RECT frame;
    GetWindowRect(hwnd, &frame);
    RECT at = Widened(WorkArea(hwnd), frame, wider);
    SetWindowPos(hwnd, nullptr, at.left, at.top, at.right - at.left, at.bottom - at.top + taller, SWP_NOZORDER | SWP_NOACTIVATE);
}

/// The smallest size a window may be dragged to: `least`, but never more than its monitor has room for
inline POINT LeastSize(HWND hwnd, POINT least)
{
    RECT work = WorkArea(hwnd);
    if (work.right <= work.left || work.bottom <= work.top)
        return least;
    return { std::min(least.x, work.right - work.left), std::min(least.y, work.bottom - work.top) };
}

/// A row with a field in it (see Measure)
struct Row
{
    int height = 0; ///< of everything in the row
    int drop = 0;   ///< how much lower an edit or a hotkey box starts (and so is shorter)
};

/**
 * The row for a one-line field in `font`. Its height is the one Windows gives a drop-down list,
 * which can't be changed; a label (SS_CENTERIMAGE) and a button of that height centre their text
 * on the drop-down list's line. An edit and a hotkey box draw their text a fixed distance under
 * their top edge instead, a pixel or so above that line: they start `drop` lower, so their text
 * is on it too, and end where the row ends (their top border is the faint one).
 */
inline Row Measure(HWND parent, HFONT font)
{
    Row row;
    HWND combo = CreateWindowExW(WS_EX_NOPARENTNOTIFY, WC_COMBOBOXW, L"", WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 100, 200, parent,
                                 nullptr, g_module, nullptr);
    if (!combo)
        return row;
    SendMessageW(combo, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    RECT rc {};
    GetWindowRect(combo, &rc);
    DestroyWindow(combo);
    row.height = rc.bottom - rc.top;
    HWND edit = CreateWindowExW(WS_EX_NOPARENTNOTIFY | WS_EX_CLIENTEDGE, WC_EDITW, L"", WS_CHILD, 0, 0, 100, row.height, parent,
                                nullptr, g_module, nullptr);
    if (!edit)
        return row;
    SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    HDC dc = GetDC(edit);
    HGDIOBJ old = SelectObject(dc, font);
    TEXTMETRICW tm {};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(edit, dc);
    RECT window {}, client {}, text {};
    GetWindowRect(edit, &window);
    GetClientRect(edit, &client);
    SendMessageW(edit, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&text));
    DestroyWindow(edit);
    int edit_top = ((window.bottom - window.top) - client.bottom) / 2 + text.top; // where its text starts
    int centred_top = (row.height - int(tm.tmHeight)) / 2;                       // where a label's does
    row.drop = std::clamp(centred_top - edit_top, 0, row.height / 4);
    return row;
}

/// The width of `text` in one line, "&" for an access key left out (as labels and buttons show it)
inline int TextWidth(HWND hwnd, HFONT font, const wchar_t* text)
{
    HDC dc = GetDC(hwnd);
    HGDIOBJ old = SelectObject(dc, font);
    RECT rc {};
    DrawTextW(dc, text, -1, &rc, DT_CALCRECT | DT_SINGLELINE);
    SelectObject(dc, old);
    ReleaseDC(hwnd, dc);
    return int(rc.right);
}

/// A push button's width: `least`, or what its text needs in the language in use
inline int ButtonWidth(HWND hwnd, HFONT font, const wchar_t* text, int least, UINT dpi)
{
    return std::max(least, TextWidth(hwnd, font, text) + MulDiv(20, int(dpi), 96));
}

/// The width of a child of `parent` for its text in one line: `least`, or more where the language in
/// use needs it. A label's is its text's; a button's has air beside it.
inline int WidthFor(HWND parent, int id, int least)
{
    HWND child = GetDlgItem(parent, id);
    wchar_t cls[16] = {}, text[256] = {};
    GetClassNameW(child, cls, int(std::size(cls)));
    GetWindowTextW(child, text, int(std::size(text)));
    auto font = reinterpret_cast<HFONT>(SendMessageW(child, WM_GETFONT, 0, 0));
    int dpi = int(GetDpiForWindow(parent)), air = _wcsicmp(cls, WC_BUTTONW) == 0 ? 20 : 2;
    return std::max(least, TextWidth(parent, font, text) + MulDiv(air, dpi, 96));
}

/// The width of a drop-down list for its longest entry: `least`, or more where the language in use needs it
inline int ListWidthFor(HWND parent, int id, int least)
{
    HWND child = GetDlgItem(parent, id);
    auto font = reinterpret_cast<HFONT>(SendMessageW(child, WM_GETFONT, 0, 0));
    int dpi = int(GetDpiForWindow(parent)), width = least;
    for (LRESULT i = 0, n = SendMessageW(child, CB_GETCOUNT, 0, 0); i < n; i++) {
        LRESULT length = SendMessageW(child, CB_GETLBTEXTLEN, WPARAM(i), 0);
        if (length <= 0)
            continue;
        std::wstring text(size_t(length) + 1, L'\0');
        SendMessageW(child, CB_GETLBTEXT, WPARAM(i), reinterpret_cast<LPARAM>(text.data()));
        // (its arrow, and air)
        width = std::max(width, TextWidth(parent, font, text.c_str()) + GetSystemMetricsForDpi(SM_CXVSCROLL, UINT(dpi)) + MulDiv(12, dpi, 96));
    }
    return width;
}

/// The height of a child of `parent` for its text wrapped to `width`: `least`, or more
inline int HeightFor(HWND parent, int id, int width, int least)
{
    HWND child = GetDlgItem(parent, id);
    std::wstring text(size_t(GetWindowTextLengthW(child)) + 1, L'\0');
    GetWindowTextW(child, text.data(), int(text.size()));
    HDC dc = GetDC(parent);
    HGDIOBJ old = SelectObject(dc, reinterpret_cast<HGDIOBJ>(SendMessageW(child, WM_GETFONT, 0, 0)));
    RECT rc = { 0, 0, width, 0 };
    DrawTextW(dc, text.c_str(), -1, &rc, DT_CALCRECT | DT_WORDBREAK | DT_EXPANDTABS);
    SelectObject(dc, old);
    ReleaseDC(parent, dc);
    return std::max(least, int(rc.bottom));
}

/**
 * For a window moved to a monitor with another scale (WM_DPICHANGED): Windows' message font,
 * which the settings windows use, made again at `dpi` and given to every child of `parent`.
 * Returns the new font and frees `old`; if it can't be made, `old` stays and is returned.
 */
inline HFONT Refont(HWND parent, HFONT old, UINT dpi)
{
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi))
        return old;
    HFONT font = lang::UiFont(ncm.lfMessageFont);
    if (!font)
        return old;
    for (HWND child = GetWindow(parent, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    if (old)
        DeleteObject(old);
    return font;
}

/// What a list with nothing in it says in its middle: the answer to LVN_GETEMPTYMARKUP (the message then returns TRUE)
inline void EmptyListText(LPARAM notification, const wchar_t* text)
{
    auto* empty = reinterpret_cast<NMLVEMPTYMARKUP*>(notification);
    empty->dwFlags = EMF_CENTERED;
    lstrcpynW(empty->szMarkup, text, int(std::size(empty->szMarkup)));
}

/**
 * The program's icon in the title bar and on the taskbar, as the windows with a class of their own
 * have it. A dialog with a modal frame (a task dialog has one) is drawn without an icon: that
 * frame goes, for the thin one the other settings windows have.
 */
inline void ShowProgramIcon(HWND hwnd)
{
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (ex & WS_EX_DLGMODALFRAME) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~LONG_PTR(WS_EX_DLGMODALFRAME));
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    HICON icon = LoadIconW(g_module, MAKEINTRESOURCEW(ICO_PROGRAM)); // (shared: not destroyed)
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
}

} // namespace window_parts

#endif // WINDOWPARTS_HPP_
