// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Windows has no documented dark theme for the standard controls. What is used here: the title bar
// attribute (documented since Windows 11), the WM_CTLCOLOR messages, SetWindowTheme with the dark
// classes that Explorer and the file dialogs use for the same controls ("DarkMode_Explorer" and so
// on: names in Windows' own theme file, not functions by number), and drawing of our own where a
// control asks for it (custom draw) or where those classes leave something black, faint or in
// another accent color. The time field has no dark class: it draws as always, into memory, and the
// lightness of what it drew is turned round. Where a class is missing, Windows falls back to the
// light one for that control: readable, only not dark.

#include "DarkWindow.hpp"

#include "Theme.hpp"

#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <iterator>
#include <string>

namespace dark_window {

namespace {

constexpr UINT_PTR kSubclass = 0xDA;

/// What a window's subclass remembers of it
enum : DWORD_PTR
{
    kNever,   ///< not dark so far: nothing has been touched
    kDark,
    kNoLonger, ///< was dark: its lists hold a color of their own since
};

enum class Kind : DWORD_PTR
{
    Other,
    Edit,
    List,
    Time,
    Key,
};

/// What a hotkey box says (see SetKeyText)
std::wstring (*key_text)(WORD key) = nullptr;

HBRUSH Solid(COLORREF color)
{
    static const HBRUSH face = CreateSolidBrush(kFace), field = CreateSolidBrush(kField);
    return color == kField ? field : face;
}

/// A step from one color to another
COLORREF Mix(COLORREF from, COLORREF to, int percent)
{
    auto one = [&](int a, int b) { return BYTE(a + (b - a) * percent / 100); };
    return RGB(one(GetRValue(from), GetRValue(to)), one(GetGValue(from), GetGValue(to)), one(GetBValue(from), GetBValue(to)));
}

void Fill(HDC dc, const RECT& rc, COLORREF color)
{
    // (what ExtTextOut paints under no text at all: a rectangle without a brush of its own)
    SetBkColor(dc, color);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &rc, nullptr, 0, nullptr);
}

COLORREF Accent()
{
    uint32_t c = theme::GetAccentColors().light2; // (the flyout's)
    return RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF);
}

bool Is(HWND window, const wchar_t* cls)
{
    wchar_t name[32] = {};
    GetClassNameW(window, name, int(std::size(name)));
    return _wcsicmp(name, cls) == 0;
}

/// The edge of a field: one line, thicker and in the accent color where the keyboard is
void DrawEdge(HWND field, HDC dc)
{
    if (!(GetWindowLongPtrW(field, GWL_EXSTYLE) & WS_EX_CLIENTEDGE))
        return;
    RECT rc;
    GetWindowRect(field, &rc);
    OffsetRect(&rc, -rc.left, -rc.top);
    const bool focus = GetFocus() == field;
    HBRUSH line = CreateSolidBrush(focus ? Accent() : kBorder);
    FrameRect(dc, &rc, line);
    InflateRect(&rc, -1, -1);
    FrameRect(dc, &rc, focus ? line : Solid(IsWindowEnabled(field) ? kField : kFace));
    DeleteObject(line);
}

void DrawEdge(HWND field)
{
    HDC dc = GetWindowDC(field);
    DrawEdge(field, dc);
    ReleaseDC(field, dc);
}

/// A control without a dark class: what it draws for a white window, turned round
void DrawTurned(HWND control, HDC to)
{
    RECT rc;
    GetClientRect(control, &rc);
    if (IsRectEmpty(&rc))
        return;
    BITMAPINFO info {};
    info.bmiHeader = { sizeof(info.bmiHeader), rc.right, -rc.bottom, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(to, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap)
        return;
    HDC dc = CreateCompatibleDC(to);
    HGDIOBJ old = SelectObject(dc, bitmap);
    FillRect(dc, &rc, GetSysColorBrush(COLOR_WINDOW));
    DefSubclassProc(control, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_ERASEBKGND);
    GdiFlush();
    auto* pixel = static_cast<DWORD*>(bits);
    for (LONG i = 0, n = rc.right * rc.bottom; i < n; i++) {
        COLORREF c = Turned(RGB((pixel[i] >> 16) & 0xFF, (pixel[i] >> 8) & 0xFF, pixel[i] & 0xFF), kField, kText);
        pixel[i] = DWORD(GetRValue(c)) << 16 | DWORD(GetGValue(c)) << 8 | GetBValue(c);
    }
    BitBlt(to, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteDC(dc);
    DeleteObject(bitmap);
}

/// The box of a check box, in the flyout's accent color (the one in Windows' dark class is always
/// blue): drawn four times as large and made smaller, for smooth corners
void DrawBox(HDC to, int x, int y, int size, COLORREF back, bool checked, bool enabled, bool hot)
{
    constexpr int k = 4;
    const int large = size * k, line = std::max(1, size / 13) * k;
    HDC dc = CreateCompatibleDC(to);
    HBITMAP bitmap = CreateCompatibleBitmap(to, large, large);
    HGDIOBJ old = SelectObject(dc, bitmap);
    Fill(dc, { 0, 0, large, large }, back);
    const COLORREF fill = !checked ? Mix(back, kText, hot ? 15 : 5) : enabled ? Mix(Accent(), back, hot ? 15 : 0) : kGray;
    HGDIOBJ pen = CreatePen(PS_INSIDEFRAME, line, checked ? fill : enabled ? kBorder : Mix(back, kBorder, 50));
    HGDIOBJ brush = CreateSolidBrush(fill), old_pen = SelectObject(dc, pen), old_brush = SelectObject(dc, brush);
    RoundRect(dc, 0, 0, large, large, large / 3, large / 3);
    if (checked) {
        const POINT tick[] = { { large * 26 / 100, large * 52 / 100 }, { large * 43 / 100, large * 69 / 100 }, { large * 75 / 100, large * 34 / 100 } };
        HGDIOBJ thick = CreatePen(PS_SOLID, line * 3 / 2, RGB(0, 0, 0));
        SelectObject(dc, thick);
        Polyline(dc, tick, int(std::size(tick)));
        SelectObject(dc, old_pen);
        DeleteObject(thick);
    }
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(pen);
    DeleteObject(brush);
    SetStretchBltMode(to, HALFTONE);
    SetBrushOrgEx(to, 0, 0, nullptr);
    StretchBlt(to, x, y, size, size, dc, 0, 0, large, large, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

int BoxSize(HWND window) { return MulDiv(13, int(GetDpiForWindow(window)), 96); }

/// A check box, where it would draw itself: its dark class has black words
LRESULT DrawCheckBox(const NMCUSTOMDRAW& draw)
{
    HWND box = draw.hdr.hwndFrom;
    const LONG_PTR style = GetWindowLongPtrW(box, GWL_STYLE);
    if ((style & BS_TYPEMASK) != BS_AUTOCHECKBOX || draw.dwDrawStage != CDDS_PREPAINT)
        return CDRF_DODEFAULT;
    HDC dc = draw.hdc;
    RECT rc;
    GetClientRect(box, &rc);
    // (the parent says which color it stands on)
    FillRect(dc, &rc,
             reinterpret_cast<HBRUSH>(SendMessageW(GetParent(box), WM_CTLCOLORSTATIC, reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(box))));
    const COLORREF back = GetBkColor(dc);
    const bool enabled = IsWindowEnabled(box) != 0;
    std::wstring words(size_t(GetWindowTextLengthW(box)) + 1, L'\0');
    GetWindowTextW(box, words.data(), int(words.size()));
    HGDIOBJ old = SelectObject(dc, reinterpret_cast<HGDIOBJ>(SendMessageW(box, WM_GETFONT, 0, 0)));
    SetTextColor(dc, enabled ? kText : kGray);
    SetBkMode(dc, TRANSPARENT);
    const LRESULT cues = SendMessageW(box, WM_QUERYUISTATE, 0, 0);
    const UINT how = (style & BS_MULTILINE ? DT_WORDBREAK : DT_SINGLELINE) | (cues & UISF_HIDEACCEL ? DT_HIDEPREFIX : 0u);
    const int size = BoxSize(box);
    TEXTMETRICW tm {};
    GetTextMetricsW(dc, &tm);
    SIZE zero {};
    GetTextExtentPoint32W(dc, L"0", 1, &zero);
    RECT text = { size + zero.cx / 2, 0, rc.right, 0 };
    DrawTextW(dc, words.c_str(), -1, &text, how | DT_CALCRECT);
    OffsetRect(&text, 0, (style & BS_VCENTER) == BS_TOP ? 1 : (rc.bottom - text.bottom) / 2);
    DrawTextW(dc, words.c_str(), -1, &text, how);
    // The box beside the first line
    DrawBox(dc, 0, text.top + (tm.tmHeight - size + 1) / 2, size, back, SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED, enabled,
            (draw.uItemState & (CDIS_HOT | CDIS_SELECTED)) != 0);
    if ((draw.uItemState & CDIS_FOCUS) && !(cues & UISF_HIDEFOCUS)) {
        InflateRect(&text, 1, 1);
        SetTextColor(dc, kText);
        SetBkColor(dc, back);
        DrawFocusRect(dc, &text);
    }
    SelectObject(dc, old);
    return CDRF_SKIPDEFAULT;
}

/// The column heads (their dark class exists, but a list gives them its own class again)
LRESULT DrawHeader(HWND header, NMCUSTOMDRAW& draw)
{
    const int dpi = int(GetDpiForWindow(header));
    if (draw.dwDrawStage == CDDS_PREPAINT)
        return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
    if (draw.dwDrawStage == CDDS_POSTPAINT) {
        // What is right of the last column
        RECT rc, last {};
        GetClientRect(header, &rc);
        if (int n = Header_GetItemCount(header); n > 0)
            Header_GetItemRect(header, n - 1, &last);
        rc.left = last.right;
        Fill(draw.hdc, rc, kField);
        return CDRF_DODEFAULT;
    }
    if (draw.dwDrawStage != CDDS_ITEMPREPAINT)
        return CDRF_DODEFAULT;
    wchar_t text[128] = {};
    HDITEMW item {};
    item.mask = HDI_TEXT;
    item.pszText = text;
    item.cchTextMax = int(std::size(text));
    Header_GetItem(header, int(draw.dwItemSpec), &item);
    Fill(draw.hdc, draw.rc, Mix(kField, kText, draw.uItemState & CDIS_SELECTED ? 5 : draw.uItemState & CDIS_HOT ? 10 : 0));
    RECT rc = { draw.rc.right - 1, draw.rc.top, draw.rc.right, draw.rc.bottom };
    Fill(draw.hdc, rc, Mix(kField, kText, 20));
    rc = draw.rc;
    InflateRect(&rc, -MulDiv(4, dpi, 96), 0);
    SetTextColor(draw.hdc, kText);
    SetBkMode(draw.hdc, TRANSPARENT);
    DrawTextW(draw.hdc, text, -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    return CDRF_SKIPDEFAULT;
}

/// A list's row, all of it: the dark class lays the accent color of Windows' light parts over a
/// selected one, whatever this program says
void DrawRow(HWND list, HDC dc, int row)
{
    const UINT state = ListView_GetItemState(list, row, LVIS_SELECTED | LVIS_FOCUSED);
    const bool selected = state & LVIS_SELECTED, keyboard = GetFocus() == list;
    // (30 percent: white is read on it with any accent color)
    const COLORREF back = selected ? (keyboard ? Mix(kField, Accent(), 30) : Mix(kField, kText, 20))
                          : ListView_GetHotItem(list) == row ? Mix(kField, kText, 8)
                                                             : kField;
    RECT rc;
    if (!ListView_GetItemRect(list, row, &rc, LVIR_BOUNDS))
        return;
    Fill(dc, rc, back);
    HGDIOBJ old = SelectObject(dc, reinterpret_cast<HGDIOBJ>(SendMessageW(list, WM_GETFONT, 0, 0)));
    HWND header = ListView_GetHeader(list);
    const int columns = header ? std::max(1, Header_GetItemCount(header)) : 1;
    for (int i = 0; i < columns; i++) {
        RECT cell;
        if (i ? !ListView_GetSubItemRect(list, row, i, LVIR_BOUNDS, &cell) : !ListView_GetItemRect(list, row, &cell, LVIR_LABEL))
            continue;
        if (i == 0 && (ListView_GetExtendedListViewStyle(list) & LVS_EX_CHECKBOXES)) {
            // (the list made room for it at the scale it was made at: on another monitor it may be less)
            const int size = std::max(1, std::min(BoxSize(list), int(cell.left - rc.left) * 7 / 8));
            DrawBox(dc, (rc.left + cell.left - size) / 2, (rc.top + rc.bottom - size) / 2, size, back, ListView_GetCheckState(list, row) != 0, true, false);
        }
        wchar_t text[512] = {};
        ListView_GetItemText(list, row, i, text, int(std::size(text)));
        InflateRect(&cell, -(i ? 6 : 2), 0);
        SetTextColor(dc, kText);
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, text, -1, &cell, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    SelectObject(dc, old);
    if (selected) {
        HBRUSH line = CreateSolidBrush(keyboard ? Accent() : kBorder);
        FrameRect(dc, &rc, line);
        DeleteObject(line);
    } else if ((state & LVIS_FOCUSED) && keyboard && !(SendMessageW(list, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
        SetTextColor(dc, kText);
        SetBkColor(dc, back);
        DrawFocusRect(dc, &rc);
    }
}

/// A list's rows, its groups' names, and what it says when it is empty: the dark class shows a
/// selection only where the keyboard is, and the names in dark blue
LRESULT DrawList(NMLVCUSTOMDRAW& draw)
{
    HWND list = draw.nmcd.hdr.hwndFrom;
    HDC dc = draw.nmcd.hdc;
    const int dpi = int(GetDpiForWindow(list)), row = int(draw.nmcd.dwItemSpec);
    if (draw.dwItemType == LVCDI_GROUP) {
        if (draw.nmcd.dwDrawStage != CDDS_PREPAINT && draw.nmcd.dwDrawStage != CDDS_ITEMPREPAINT)
            return CDRF_DODEFAULT;
        wchar_t name[128] = {};
        LVGROUP group {};
        group.cbSize = sizeof(group);
        group.mask = LVGF_HEADER;
        group.pszHeader = name;
        group.cchHeader = int(std::size(name));
        ListView_GetGroupInfo(list, row, &group);
        RECT rc = draw.nmcd.rc;
        ListView_GetGroupRect(list, row, LVGGR_HEADER, &rc); // (that of the message is not only the name's)
        Fill(dc, rc, kField);
        HGDIOBJ old = SelectObject(dc, reinterpret_cast<HGDIOBJ>(SendMessageW(list, WM_GETFONT, 0, 0)));
        SetTextColor(dc, kText);
        SetBkMode(dc, TRANSPARENT);
        rc.left += MulDiv(8, dpi, 96);
        RECT words = rc;
        DrawTextW(dc, name, -1, &words, DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
        DrawTextW(dc, name, -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        SelectObject(dc, old);
        const LONG middle = (rc.top + rc.bottom) / 2 + 1;
        Fill(dc, { words.right + MulDiv(6, dpi, 96), middle, rc.right - MulDiv(12, dpi, 96), middle + 1 }, Mix(kField, kText, 30));
        return CDRF_SKIPDEFAULT;
    }
    switch (draw.nmcd.dwDrawStage) {
    case CDDS_PREPAINT:
        // (over the lines between the columns, which would show in the gaps between the rows)
        Fill(dc, draw.nmcd.rc, kField);
        return CDRF_NOTIFYITEMDRAW | (ListView_GetItemCount(list) ? 0 : CDRF_NOTIFYPOSTPAINT);
    case CDDS_ITEMPREPAINT:
        DrawRow(list, dc, row);
        return CDRF_SKIPDEFAULT;
    case CDDS_POSTPAINT: {
        NMLVEMPTYMARKUP empty {};
        empty.hdr = { list, UINT_PTR(GetDlgCtrlID(list)), LVN_GETEMPTYMARKUP };
        if (!SendMessageW(GetParent(list), WM_NOTIFY, empty.hdr.idFrom, reinterpret_cast<LPARAM>(&empty)))
            return CDRF_DODEFAULT;
        RECT rc, head;
        GetClientRect(list, &rc);
        if (HWND header = ListView_GetHeader(list); header && IsWindowVisible(header) && GetClientRect(header, &head))
            rc.top = head.bottom;
        Fill(dc, rc, kField);
        HGDIOBJ old = SelectObject(dc, reinterpret_cast<HGDIOBJ>(SendMessageW(list, WM_GETFONT, 0, 0)));
        SetTextColor(dc, kGray);
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, empty.szMarkup, -1, &rc, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
        SelectObject(dc, old);
        return CDRF_DODEFAULT;
    }
    }
    return CDRF_DODEFAULT;
}

/// The hint in an empty field, and what is in a disabled one, which Windows writes in a gray that is
/// too dark here
void DrawHint(HWND edit)
{
    wchar_t hint[128] = {};
    if (!IsWindowEnabled(edit) && !(GetWindowLongPtrW(edit, GWL_STYLE) & ES_MULTILINE))
        GetWindowTextW(edit, hint, int(std::size(hint)));
    if (!hint[0] && (GetWindowTextLengthW(edit) || !SendMessageW(edit, EM_GETCUEBANNER, WPARAM(hint), LPARAM(std::size(hint)))))
        return;
    if (!hint[0])
        return;
    HideCaret(edit);
    RECT rc;
    SendMessageW(edit, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&rc));
    HDC dc = GetDC(edit);
    HGDIOBJ old = SelectObject(dc, reinterpret_cast<HGDIOBJ>(SendMessageW(edit, WM_GETFONT, 0, 0)));
    Fill(dc, rc, IsWindowEnabled(edit) ? kField : kFace);
    SetTextColor(dc, kGray);
    DrawTextW(dc, hint, -1, &rc, DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(edit, dc);
    ShowCaret(edit);
}

/// A hotkey box: it draws itself in Windows' light colors, and only on the screen
void DrawKey(HWND box, HDC dc)
{
    RECT rc;
    GetClientRect(box, &rc);
    const bool enabled = IsWindowEnabled(box) != 0;
    Fill(dc, rc, enabled ? kField : kFace);
    HGDIOBJ old = SelectObject(dc, reinterpret_cast<HGDIOBJ>(SendMessageW(box, WM_GETFONT, 0, 0)));
    SetTextColor(dc, enabled ? kText : kGray);
    rc.left += 1;
    const std::wstring words = key_text(WORD(SendMessageW(box, HKM_GETHOTKEY, 0, 0)));
    DrawTextW(dc, words.c_str(), -1, &rc, DT_SINGLELINE | DT_NOPREFIX);
    if (GetFocus() == box) {
        SIZE size {};
        GetTextExtentPoint32W(dc, words.c_str(), int(words.size()), &size);
        SetCaretPos(rc.left + size.cx, 0);
    }
    SelectObject(dc, old);
}

LRESULT CALLBACK ControlProc(HWND control, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR kind_)
{
    const Kind kind = Kind(kind_);
    const bool drawn = kind == Kind::Time || kind == Kind::Key;
    auto draw = [&](HDC dc) { kind == Kind::Key ? DrawKey(control, dc) : DrawTurned(control, dc); };
    switch (message) {
    case WM_NCDESTROY:
        RemoveWindowSubclass(control, ControlProc, id);
        break;
    case WM_NCPAINT:
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE: {
        LRESULT result = DefSubclassProc(control, message, wparam, lparam);
        DrawEdge(control);
        if (message != WM_NCPAINT && (drawn || kind == Kind::List))
            InvalidateRect(control, nullptr, FALSE);
        return result;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP:
    case HKM_SETHOTKEY: {
        // (in case the box draws its new keys at once, in its own colors; HKM_SETHOTKEY is WM_USER + 1,
        // something else for other controls)
        LRESULT result = DefSubclassProc(control, message, wparam, lparam);
        if (kind == Kind::Key)
            InvalidateRect(control, nullptr, FALSE);
        return result;
    }
    case WM_PRINT: {
        LRESULT result = DefSubclassProc(control, message, wparam, lparam);
        if (lparam & PRF_NONCLIENT)
            DrawEdge(control, reinterpret_cast<HDC>(wparam));
        return result;
    }
    case WM_ERASEBKGND:
        if (drawn)
            return 1;
        break;
    case WM_PRINTCLIENT:
        if (drawn) {
            draw(reinterpret_cast<HDC>(wparam));
            return 0;
        }
        break;
    case WM_PAINT:
        if (drawn) {
            PAINTSTRUCT ps;
            draw(BeginPaint(control, &ps));
            EndPaint(control, &ps);
            return 0;
        }
        if (kind == Kind::Edit) {
            LRESULT result = DefSubclassProc(control, message, wparam, lparam);
            DrawHint(control);
            return result;
        }
        break;
    case WM_NOTIFY:
        if (auto* note = reinterpret_cast<NMHDR*>(lparam); kind == Kind::List && note->code == NM_CUSTOMDRAW && Is(note->hwndFrom, WC_HEADERW))
            return DrawHeader(note->hwndFrom, *reinterpret_cast<NMCUSTOMDRAW*>(lparam));
        break;
    }
    return DefSubclassProc(control, message, wparam, lparam);
}

/// Dark, or back to how Windows has it
void Dress(HWND control, bool dark)
{
    auto subclass = [&](Kind kind) {
        if (dark)
            SetWindowSubclass(control, ControlProc, kSubclass, DWORD_PTR(kind));
        else
            RemoveWindowSubclass(control, ControlProc, kSubclass);
    };
    auto theme = [&](const wchar_t* name) { SetWindowTheme(control, dark ? name : nullptr, nullptr); };
    if (Is(control, WC_LISTVIEWW)) {
        subclass(Kind::List);
        ListView_SetBkColor(control, Color(COLOR_WINDOW));
        ListView_SetTextBkColor(control, Color(COLOR_WINDOW));
        ListView_SetTextColor(control, Color(COLOR_WINDOWTEXT));
        theme(L"DarkMode_Explorer");
        SetWindowTheme(ListView_GetToolTips(control), dark ? L"DarkMode_Explorer" : nullptr, nullptr);
    } else if (Is(control, WC_COMBOBOXW)) {
        theme(L"DarkMode_CFD");
        // (the list it drops: for its scroll bar)
        COMBOBOXINFO parts {};
        parts.cbSize = sizeof(parts);
        if (GetComboBoxInfo(control, &parts))
            SetWindowTheme(parts.hwndList, dark ? L"DarkMode_Explorer" : nullptr, nullptr);
    } else if (Is(control, WC_EDITW)) {
        subclass(Kind::Edit);
        theme(L"DarkMode_Explorer");
    } else if (Is(control, HOTKEY_CLASSW)) {
        if (key_text)
            subclass(Kind::Key);
    } else if (Is(control, DATETIMEPICK_CLASSW)) {
        subclass(Kind::Time);
        // (its two arrows don't tell the window that they are there)
        if (HWND arrows = FindWindowExW(control, nullptr, UPDOWN_CLASSW, nullptr))
            Dress(arrows, dark);
    } else if (Is(control, PROGRESS_CLASSW)) {
        // (without a theme it takes colors)
        SetWindowTheme(control, dark ? L"" : nullptr, dark ? L"" : nullptr);
        SendMessageW(control, PBM_SETBARCOLOR, 0, LPARAM(dark ? Accent() : CLR_DEFAULT));
        SendMessageW(control, PBM_SETBKCOLOR, 0, LPARAM(dark ? kFace : CLR_DEFAULT));
    } else if (Is(control, WC_BUTTONW) || Is(control, UPDOWN_CLASSW)) {
        theme(L"DarkMode_Explorer");
    } else if (Is(control, WC_STATICW)) {
        subclass(Kind::Other);
    }
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR state);

/// The window as the theme is now
void Update(HWND window, DWORD_PTR state)
{
    const bool dark = Now();
    if (dark ? state == kDark : state == kNever)
        return;
    SetWindowSubclass(window, WindowProc, kSubclass, dark ? kDark : kNoLonger);
    TitleBar(window, dark);
    EnumChildWindows(
        window,
        [](HWND child, LPARAM dark_now) -> BOOL {
            Dress(child, dark_now != 0);
            return TRUE;
        },
        dark);
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

bool IsSystemBrush(LRESULT brush)
{
    for (int i = 0; i <= COLOR_MENUBAR; i++)
        if (reinterpret_cast<LRESULT>(GetSysColorBrush(i)) == brush)
            return true;
    return brush == 0;
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR state)
{
    HDC dc = reinterpret_cast<HDC>(wparam);
    switch (message) {
    case WM_NCDESTROY:
        RemoveWindowSubclass(window, WindowProc, id);
        break;
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
    case WM_THEMECHANGED: {
        LRESULT result = DefSubclassProc(window, message, wparam, lparam);
        Update(window, state);
        return result;
    }
    }
    if (state != kDark)
        return DefSubclassProc(window, message, wparam, lparam);
    switch (message) {
    case WM_PARENTNOTIFY:
        // A control made since (those of a combo box or a list come here too)
        if (LOWORD(wparam) == WM_CREATE)
            Dress(reinterpret_cast<HWND>(lparam), true);
        break;
    case WM_ERASEBKGND:
        // (a window without a color of its own paints itself, a dialog with WM_CTLCOLORDLG)
        if (!GetClassLongPtrW(window, GCLP_HBRBACKGROUND))
            break;
        RECT rc;
        GetClientRect(window, &rc);
        FillRect(dc, &rc, Solid(kFace));
        return 1;
    case WM_CTLCOLORDLG:
        return reinterpret_cast<LRESULT>(Solid(kFace));
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        // (a color of the window's own, as of the swatch in Stats page options, stays)
        LRESULT brush = DefSubclassProc(window, message, wparam, lparam);
        if (!IsSystemBrush(brush))
            return brush;
        SetTextColor(dc, IsWindowEnabled(reinterpret_cast<HWND>(lparam)) ? kText : kGray);
        SetBkColor(dc, kFace);
        return reinterpret_cast<LRESULT>(Solid(kFace));
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        SetTextColor(dc, kText);
        SetBkColor(dc, kField);
        return reinterpret_cast<LRESULT>(Solid(kField));
    case WM_NOTIFY:
        if (reinterpret_cast<NMHDR*>(lparam)->code == NM_CUSTOMDRAW) {
            HWND from = reinterpret_cast<NMHDR*>(lparam)->hwndFrom;
            if (Is(from, WC_BUTTONW))
                return DrawCheckBox(*reinterpret_cast<NMCUSTOMDRAW*>(lparam));
            if (Is(from, WC_LISTVIEWW))
                return DrawList(*reinterpret_cast<NMLVCUSTOMDRAW*>(lparam));
        }
        break;
    }
    return DefSubclassProc(window, message, wparam, lparam);
}

} // namespace

bool Now()
{
    return Applies(!theme::AreAppsDark(), theme::IsHighContrast(), winbuild::Current());
}

void Follow(HWND window)
{
    if (SetWindowSubclass(window, WindowProc, kSubclass, kNever))
        Update(window, kNever);
}

void SetKeyText(std::wstring (*text)(WORD key))
{
    key_text = text;
}

void TitleBar(HWND window, bool dark)
{
    // 20 is DWMWA_USE_IMMERSIVE_DARK_MODE; Windows 10 before 2004 knew the same as 19
    const BOOL on = dark;
    if (FAILED(DwmSetWindowAttribute(window, 20, &on, sizeof(on))) && winbuild::AtLeast(winbuild::Win10_1809))
        DwmSetWindowAttribute(window, 19, &on, sizeof(on));
}

COLORREF Color(int system_color)
{
    if (!Now())
        return GetSysColor(system_color);
    return system_color == COLOR_WINDOW ? kField : system_color == COLOR_BTNFACE ? kFace : system_color == COLOR_GRAYTEXT ? kGray : kText;
}

HBRUSH Brush(int system_color)
{
    return Now() ? Solid(Color(system_color)) : GetSysColorBrush(system_color);
}

} // namespace dark_window
