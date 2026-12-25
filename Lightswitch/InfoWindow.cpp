// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "InfoWindow.hpp"

#include "DarkWindow.hpp"
#include "Modal.hpp"
#include "WindowParts.hpp"

#include <commctrl.h>
#include <oleacc.h>
#include <shellscalingapi.h>
#include <uxtheme.h>
#include <vsstyle.h>
#include <vssym32.h>

#include <algorithm>
#include <utility>

namespace info_window {

namespace {

const wchar_t class_name[] = L"LightswitchInfo";

enum
{
    ID_HEADING = 900,
    ID_TEXT,
    ID_COMMAND,
    ID_LONG_LABEL,
    ID_LONG,
    ID_PROGRESS,
    ID_SMALL,
    ID_ICON,
    ID_LINK,
};

constexpr int kMargin = 16, kGap = 12, kLongHeight = 190, kLongLeast = 60, kCompactLeast = 36;

/// Tells screen readers to read a control's text by themselves ("live region"): what the window
/// says changes while the focus is on a button
void MakeLive(HWND control)
{
    static constexpr GUID services = { 0xb5f8350b, 0x0548, 0x48b1, { 0xa6, 0xee, 0x88, 0xbd, 0x00, 0xb4, 0xa5, 0xe7 } }; // CLSID_AccPropServices
    static constexpr GUID iid = { 0x6e26e776, 0x04f0, 0x495d, { 0x80, 0xe4, 0x33, 0x30, 0x35, 0x2e, 0x31, 0x69 } }; // IAccPropServices
    static constexpr GUID live_setting = { 0xc12bcd8e, 0x2a8e, 0x4950, { 0x8a, 0xe7, 0x36, 0x25, 0x11, 0x1d, 0x58, 0xeb } }; // LiveSetting_Property_GUID
    IAccPropServices* properties = nullptr;
    if (FAILED(CoCreateInstance(services, nullptr, CLSCTX_INPROC_SERVER, iid, reinterpret_cast<void**>(&properties))))
        return;
    VARIANT assertive;
    VariantInit(&assertive);
    assertive.vt = VT_I4;
    assertive.lVal = 2;
    properties->SetHwndProp(control, DWORD(OBJID_CLIENT), CHILDID_SELF, live_setting, assertive);
    properties->Release();
}

/// The page's texts as one, for the field that scrolls on a small screen
std::wstring AllTexts(const Page& page)
{
    std::wstring all, out;
    for (const std::wstring* part : { &page.text, &page.long_label, &page.long_text, &page.small_print })
        if (!part->empty())
            all += (all.empty() ? L"" : part == &page.long_text ? L"\n" : L"\n\n") + *part;
    for (wchar_t c : all) // (an edit field's lines end with both)
        if (c != L'\r')
            out += c == L'\n' ? std::wstring(L"\r\n") : std::wstring(1, c);
    return out;
}

} // namespace

Window::~Window()
{
    FreeOwner();
    if (hwnd)
        DestroyWindow(hwnd);
    if (font)
        DeleteObject(font);
    if (heading_font)
        DeleteObject(heading_font);
}

bool Window::Create(const std::wstring& caption, int width_, HWND owner_)
{
    static bool registered = false;
    if (!registered) {
        INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS | ICC_LINK_CLASS };
        InitCommonControlsEx(&controls);
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = Proc;
        wc.hInstance = g_module;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(g_module, MAKEINTRESOURCEW(ICO_PROGRAM));
        wc.lpszClassName = class_name;
        registered = RegisterClassExW(&wc) != 0;
    }
    owner = owner_;
    RECT over {};
    POINT pointer {};
    GetCursorPos(&pointer);
    HMONITOR monitor = owner && GetWindowRect(owner, &over) ? MonitorFromWindow(owner, MONITOR_DEFAULTTOPRIMARY)
                                                            : MonitorFromPoint(pointer, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info = { sizeof(info) };
    GetMonitorInfoW(monitor, &info);
    if (IsRectEmpty(&over))
        over = info.rcWork;
    UINT other = 0;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &other)))
        dpi = 96;
    width = width_;
    MakeFonts();
    CreateWindowExW(0, class_name, caption.c_str(), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
                    (over.left + over.right) / 2, (over.top + over.bottom) / 2, 0, 0, owner, nullptr, g_module, this);
    if (hwnd)
        dark_window::Follow(hwnd);
    return hwnd != nullptr;
}

void Window::MakeFonts()
{
    if (font)
        DeleteObject(font);
    if (heading_font)
        DeleteObject(heading_font);
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
    font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW large = ncm.lfMessageFont;
    large.lfHeight = MulDiv(large.lfHeight, 4, 3); // (the size of a task dialog's heading)
    heading_font = CreateFontIndirectW(&large);
}

HWND Window::Child(const wchar_t* cls, const std::wstring& text, DWORD style, int id, DWORD ex_style)
{
    HWND child = CreateWindowExW(ex_style, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_module, nullptr);
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(id == ID_HEADING ? heading_font : font), FALSE);
    return child;
}

int Window::TextHeight(const std::wstring& text, HFONT with, int wide) const
{
    if (text.empty())
        return 0;
    HDC dc = GetDC(hwnd);
    HGDIOBJ old = SelectObject(dc, with);
    RECT rc = { 0, 0, wide, 0 };
    DrawTextW(dc, text.c_str(), -1, &rc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS);
    SelectObject(dc, old);
    ReleaseDC(hwnd, dc);
    return int(rc.bottom);
}

int Window::TextWidth(const std::wstring& text) const
{
    HDC dc = GetDC(hwnd);
    HGDIOBJ old = SelectObject(dc, font);
    RECT rc {};
    DrawTextW(dc, text.c_str(), -1, &rc, DT_CALCRECT | DT_SINGLELINE); // (an "&" marks the key, and takes no room)
    SelectObject(dc, old);
    ReleaseDC(hwnd, dc);
    return int(rc.right);
}

void Window::Build(int had_focus)
{
    focus = nullptr;
    while (HWND child = GetWindow(hwnd, GW_CHILD))
        DestroyWindow(child);
    // In the order the Tab key goes, each field right after the words that name it
    if (page.icon) {
        HWND icon = Child(L"STATIC", L"", SS_ICON | SS_REALSIZECONTROL, ID_ICON);
        HICON image = static_cast<HICON>(LoadImageW(page.shield ? nullptr : g_module, page.shield ? IDI_SHIELD : MAKEINTRESOURCEW(ICO_PROGRAM), IMAGE_ICON,
                                                      Scale(32), Scale(32), LR_SHARED));
        SendMessageW(icon, STM_SETICON, reinterpret_cast<WPARAM>(image), 0);
    }
    MakeLive(Child(L"STATIC", page.heading, SS_NOPREFIX, ID_HEADING));
    if (!compact && (!page.text.empty() || page.percent))
        MakeLive(Child(L"STATIC", page.text, SS_NOPREFIX, ID_TEXT));
    if (!page.command.empty())
        Child(L"EDIT", page.command, ES_READONLY | ES_AUTOHSCROLL | WS_TABSTOP, ID_COMMAND, WS_EX_CLIENTEDGE);
    if (page.percent)
        Child(PROGRESS_CLASSW, L"", *page.percent < 0 ? PBS_MARQUEE : 0u, ID_PROGRESS);
    if (compact || !page.long_text.empty()) {
        if (!compact) // (else the heading names it)
            Child(L"STATIC", page.long_label, 0, ID_LONG_LABEL);
        HWND notes = Child(L"EDIT", L"", ES_READONLY | ES_MULTILINE | WS_VSCROLL | WS_TABSTOP, ID_LONG, WS_EX_CLIENTEDGE);
        SendMessageW(notes, EM_SETLIMITTEXT, 0, 0);
        SendMessageW(notes, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(Scale(6), Scale(6)));
        SetWindowTextW(notes, compact ? AllTexts(page).c_str() : page.long_text.c_str());
    }
    if (!compact && !page.small_print.empty())
        Child(L"STATIC", page.small_print, SS_NOPREFIX, ID_SMALL);
    if (!page.link.text.empty()) {
        HWND link = Child(WC_LINK, L"<a>" + page.link.text + L"</a>", WS_TABSTOP, ID_LINK);
        // (Windows' blue for links can't be read on a dark window: there it is only underlined)
        LITEM item {};
        item.mask = LIF_ITEMINDEX | LIF_STATE;
        item.state = item.stateMask = LIS_DEFAULTCOLORS;
        if (dark_window::Now())
            SendMessageW(link, LM_SETITEM, 0, reinterpret_cast<LPARAM>(&item));
    }
    for (const Page::Choice& c : page.choices) {
        HWND box = Child(L"BUTTON", c.text, BS_AUTOCHECKBOX | BS_MULTILINE | BS_TOP | WS_TABSTOP, c.id);
        SendMessageW(box, BM_SETCHECK, c.on ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    for (const Page::Button& b : page.buttons)
        Child(L"BUTTON", b.text, (b.id == EnterButton() ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON) | WS_TABSTOP, b.id);
    HWND first = page.buttons.empty() ? nullptr : GetDlgItem(hwnd, EnterButton());
    HWND same = had_focus ? GetDlgItem(hwnd, had_focus) : nullptr;
    bool was_choice = std::any_of(page.choices.begin(), page.choices.end(), [&](const auto& c) { return c.id == had_focus; });
    focus = same && was_choice ? same : first;
    if (page.percent && *page.percent < 0)
        SendDlgItemMessageW(hwnd, ID_PROGRESS, PBM_SETMARQUEE, TRUE, 0);
}

int Window::Layout(int long_height)
{
    int m = Scale(kMargin), gap = Scale(kGap), w = wide, x = m, y = m;
    int line = TextHeight(L"X", font, w), row = line + Scale(11);
    auto place = [&](int id, int left, int top, int wide, int high) {
        SetWindowPos(GetDlgItem(hwnd, id), nullptr, left, top, wide, high, SWP_NOZORDER | SWP_NOACTIVATE);
    };
    if (page.icon) {
        place(ID_ICON, m, m, Scale(32), Scale(32));
        x += Scale(32) + gap;
    }
    int inner = w - (x - m); // the texts stay clear of the icon
    int heading = TextHeight(page.heading, heading_font, inner);
    place(ID_HEADING, x, y, inner, heading);
    y += heading + gap;
    if (HWND text = GetDlgItem(hwnd, ID_TEXT)) {
        wchar_t now[2048] = {};
        GetWindowTextW(text, now, 2048);
        int high = std::max(TextHeight(now, font, inner), line);
        place(ID_TEXT, x, y, inner, high);
        y += high + gap;
    }
    if (!page.command.empty()) {
        place(ID_COMMAND, x, y, inner, row);
        y += row + gap;
    }
    if (page.percent) {
        place(ID_PROGRESS, x, y, inner, Scale(15));
        y += Scale(15) + gap;
    }
    if (GetDlgItem(hwnd, ID_LONG)) {
        if (GetDlgItem(hwnd, ID_LONG_LABEL)) {
            place(ID_LONG_LABEL, x, y, inner, line);
            y += line + Scale(4);
        }
        place(ID_LONG, x, y, inner, long_height);
        y += long_height + gap;
    }
    if (GetDlgItem(hwnd, ID_SMALL)) {
        int high = TextHeight(page.small_print, font, inner);
        place(ID_SMALL, x, y, inner, high);
        y += high + gap;
    }
    if (GetDlgItem(hwnd, ID_LINK)) {
        place(ID_LINK, x, y, std::min(inner, TextWidth(page.link.text) + Scale(4)), line + Scale(2));
        y += line + Scale(2) + gap;
    }
    int box = GetSystemMetricsForDpi(SM_CXMENUCHECK, dpi) + Scale(6);
    for (const Page::Choice& c : page.choices) {
        int high = std::max(TextHeight(c.text, font, inner - box), line) + Scale(4);
        place(c.id, x, y, inner, high);
        y += high + Scale(4);
    }
    y += Scale(page.choices.empty() ? 4 : 8);
    strip = y;
    if (page.buttons.empty())
        return y;
    // The buttons at the right, in as many rows as they need
    y += gap;
    int button_gap = Scale(8);
    for (size_t first = 0; first < page.buttons.size();) {
        std::vector<int> widths;
        int sum = 0;
        size_t next = first;
        for (; next < page.buttons.size(); next++) {
            int one = std::min(std::max(TextWidth(page.buttons[next].text) + Scale(26), Scale(80)), w);
            if (next > first && sum + button_gap + one > w)
                break;
            sum += one + (next > first ? button_gap : 0);
            widths.push_back(one);
        }
        int left = m + w - sum;
        for (size_t i = first; i < next; i++) {
            place(page.buttons[i].id, left, y, widths[i - first], row);
            left += widths[i - first] + button_gap;
        }
        y += row + (next < page.buttons.size() ? button_gap : gap);
        first = next;
    }
    return y;
}

bool Window::Fit()
{
    RECT work = window_parts::WorkArea(hwnd), frame {};
    AdjustWindowRectExForDpi(&frame, DWORD(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE, 0, dpi);
    int around = int(frame.bottom - frame.top), room = int(work.bottom - work.top) - around;
    // Wider where the page would be too high: its texts then need fewer lines
    int across = int(work.right - work.left) - int(frame.right - frame.left) - 2 * Scale(kMargin);
    int widest = std::min(across, Scale(width) * 3 / 2), height = 0;
    for (wide = std::min(across, Scale(width));; wide = std::min(wide + Scale(40), widest)) {
        int long_height = GetDlgItem(hwnd, ID_LONG) ? Scale(kLongHeight) : 0;
        height = Layout(long_height);
        if (height > room && long_height) {
            long_height = std::max(long_height - (height - room), Scale(compact ? kCompactLeast : kLongLeast));
            height = Layout(long_height);
        }
        if (height <= room || wide >= widest)
            break;
    }
    frame.right += wide + 2 * Scale(kMargin);
    RECT now;
    GetWindowRect(hwnd, &now);
    int w = int(frame.right - frame.left), h = height + around;
    RECT to = window_parts::FitInto(work, int(now.left + now.right - w) / 2, int(now.top + now.bottom - h) / 2, w, h);
    SetWindowPos(hwnd, nullptr, to.left, to.top, to.right - to.left, to.bottom - to.top, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(hwnd, nullptr, TRUE);
    return height <= room;
}

void Window::Set(const Page& next)
{
    page = next;
    // (not for a hidden window: WM_SETREDRAW would show it)
    bool shown = IsWindowVisible(hwnd) != 0, active = GetActiveWindow() == hwnd;
    if (shown)
        SendMessageW(hwnd, WM_SETREDRAW, FALSE, 0);
    int had_focus = GetFocus() && IsChild(hwnd, GetFocus()) ? GetDlgCtrlID(GetFocus()) : 0;
    compact = false;
    Build(had_focus);
    if (!Fit() && !page.percent) {
        compact = true;
        Build(had_focus);
        Fit();
    }
    if (shown) {
        SendMessageW(hwnd, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_FRAME | RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
    if (active)
        SetFocus(focus ? focus : hwnd);
    if (shown)
        Announce();
}

/// Has a screen reader read the heading and the text (not at each step of a progress)
void Window::Announce()
{
    for (int id : { ID_HEADING, ID_TEXT })
        if (HWND label = GetDlgItem(hwnd, id))
            NotifyWinEvent(EVENT_OBJECT_LIVEREGIONCHANGED, label, OBJID_CLIENT, CHILDID_SELF);
}

void Window::SetProgress(int percent, const std::wstring& text)
{
    if (HWND label = GetDlgItem(hwnd, ID_TEXT)) {
        wchar_t now[256] = {};
        GetWindowTextW(label, now, 256);
        if (text != now)
            SetWindowTextW(label, text.c_str());
    }
    SendDlgItemMessageW(hwnd, ID_PROGRESS, PBM_SETPOS, WPARAM(std::clamp(percent, 0, 100)), 0);
}

bool Window::Ticked(int id) const { return SendDlgItemMessageW(hwnd, id, BM_GETCHECK, 0, 0) == BST_CHECKED; }

void Window::SetButtonText(int id, const std::wstring& text) { SetDlgItemTextW(hwnd, id, text.c_str()); }

int Window::EnterButton() const { return page.enter || page.buttons.empty() ? page.enter : page.buttons[0].id; }

void Window::FreeOwner()
{
    if (HWND was = std::exchange(owner, nullptr); was && IsWindow(was))
        EnableWindow(was, TRUE);
}

void Window::Press(int id)
{
    if (on_press && on_press(id)) {
        closing = true;
        FreeOwner();
        // At once, also when the loop of a window opened since has to end first
        ShowWindow(hwnd, SW_HIDE);
    }
}

void Window::Paint(HDC dc)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    RECT top = rc, bottom = rc;
    top.bottom = bottom.top = strip;
    FillRect(dc, &top, dark_window::Brush(COLOR_WINDOW));
    FillRect(dc, &bottom, dark_window::Brush(COLOR_BTNFACE));
}

LRESULT Window::Handle(UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_ERASEBKGND:
        Paint(reinterpret_cast<HDC>(wparam));
        return 1;
    case WM_CTLCOLORSTATIC: {
        // Labels, check boxes and the fields that are only read stand on the white part
        HDC dc = reinterpret_cast<HDC>(wparam);
        HWND control = reinterpret_cast<HWND>(lparam);
        SetBkColor(dc, dark_window::Color(COLOR_WINDOW));
        COLORREF color = dark_window::Color(COLOR_WINDOWTEXT);
        if (GetDlgCtrlID(control) == ID_HEADING && !dark_window::Now()) {
            // The heading's color in this look of Windows (its own in a contrast theme)
            if (HTHEME theme = OpenThemeData(hwnd, VSCLASS_TEXTSTYLE)) {
                GetThemeColor(theme, TEXT_MAININSTRUCTION, 0, TMT_TEXTCOLOR, &color);
                CloseThemeData(theme);
            }
        }
        SetTextColor(dc, color);
        return reinterpret_cast<LRESULT>(dark_window::Brush(COLOR_WINDOW));
    }
    case WM_NOTIFY: {
        const NMHDR& note = *reinterpret_cast<const NMHDR*>(lparam);
        if (note.idFrom == ID_LINK && (note.code == NM_CLICK || note.code == NM_RETURN)) {
            Press(page.link.id);
            return 0;
        }
        break;
    }
    case WM_CTLCOLORBTN:
        return reinterpret_cast<LRESULT>(dark_window::Brush(COLOR_BTNFACE));
    case WM_DPICHANGED: {
        dpi = HIWORD(wparam);
        const RECT& to = *reinterpret_cast<const RECT*>(lparam);
        SetWindowPos(hwnd, nullptr, to.left, to.top, to.right - to.left, to.bottom - to.top, SWP_NOZORDER | SWP_NOACTIVATE);
        for (Page::Choice& c : page.choices)
            c.on = Ticked(c.id);
        MakeFonts();
        Set(page);
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
    case WM_THEMECHANGED:
        InvalidateRect(hwnd, nullptr, TRUE);
        break;
    case WM_ACTIVATE:
        // A plain window doesn't keep its focus as a dialog does: it is put back by hand
        if (LOWORD(wparam) == WA_INACTIVE) {
            if (HWND now = GetFocus(); now && IsChild(hwnd, now))
                focus = now;
        } else if (focus && IsChild(hwnd, focus)) {
            SetFocus(focus);
        }
        return 0;
    case WM_NEXTDLGCTL: {
        // A field of several lines takes Tab and Enter for itself and passes them on with this, as in
        // a dialog: without an answer the keyboard would never get out of it
        HWND to = lparam ? reinterpret_cast<HWND>(wparam) : GetNextDlgTabItem(hwnd, GetFocus(), wparam != 0);
        if (to && IsChild(hwnd, to))
            SetFocus(to);
        return 0;
    }
    case DM_GETDEFID:
        // Enter: the button that has the focus (IsDialogMessage sees to that), else the page's
        return page.buttons.empty() ? 0 : MAKELRESULT(EnterButton(), DC_HASDEFID);
    case WM_COMMAND: {
        int id = LOWORD(wparam);
        if (id == IDCANCEL && !GetDlgItem(hwnd, IDCANCEL))
            id = page.closes;
        if (id && HIWORD(wparam) == BN_CLICKED && id < ID_HEADING)
            Press(id);
        return 0;
    }
    case WM_CLOSE:
        if (page.closes)
            Press(page.closes);
        return 0;
    case WM_DESTROY: {
        HWND was = std::exchange(hwnd, nullptr);
        SetWindowLongPtrW(was, GWLP_USERDATA, 0);
        return 0;
    }
    default:
        if ((message == WM_TIMER || (message >= WM_APP && message < 0xC000)) && on_message) {
            if (on_message(message, wparam, lparam))
                closing = true;
            return 0;
        }
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT CALLBACK Window::Proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        auto* self = static_cast<Window*>(reinterpret_cast<const CREATESTRUCTW*>(lparam)->lpCreateParams);
        self->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->Handle(message, wparam, lparam) : DefWindowProcW(hwnd, message, wparam, lparam);
}

void Window::Run()
{
    if (owner)
        EnableWindow(owner, FALSE);
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);
    if (focus)
        SetFocus(focus);
    Announce();
    modal::Scope scope;
    MSG msg;
    while (hwnd && !closing) {
        BOOL more = GetMessageW(&msg, nullptr, 0, 0);
        if (more <= 0) {
            // The program is quitting: hand its WM_QUIT back to the main loop
            if (more == 0)
                PostQuitMessage(int(msg.wParam));
            break;
        }
        if (!IsDialogMessageW(hwnd, &msg) && !modal::DialogKey(msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        // A quit asked for meanwhile waits for this loop: the window closes
        if (modal::QuitRequested())
            break;
    }
    FreeOwner();
    if (hwnd)
        DestroyWindow(hwnd);
}

int Ask(HWND owner, const std::wstring& caption, const std::wstring& question, std::vector<Page::Button> buttons, int enter, int closes)
{
    Page page;
    const size_t end = question.find(L"\n\n");
    page.heading = question.substr(0, end);
    if (end != std::wstring::npos)
        page.text = question.substr(end + 2);
    page.buttons = std::move(buttons);
    page.enter = enter;
    page.closes = closes;
    int answer = closes;
    Window window;
    if (!window.Create(caption, 420, owner && IsWindowVisible(owner) ? owner : nullptr))
        return closes;
    window.on_press = [&answer](int id) {
        answer = id;
        return true;
    };
    window.Set(page);
    window.Run();
    return answer;
}

} // namespace info_window
