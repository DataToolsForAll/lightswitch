// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "KeyColorsWindow.hpp"
#include "Lang.hpp"
#include "DarkWindow.hpp"
#include "InfoWindow.hpp"
#include "Modal.hpp"
#include "LightingSetup.hpp"

#include "AppIds.h"
#include "Lang.hpp"
#include "Availability.hpp"

#include "ResourceIds.h"
#include "ScreenBackground.hpp"
#include "SmartLightsWindow.hpp"
#include "WindowParts.hpp"

#include <commctrl.h>
#include <commdlg.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <set>
#include <string>
#include <vector>

namespace lighting_setup {

static const wchar_t class_name[] = L"LightswitchLightingSetup";

/// The width a drop-down list needs for its longest item, its arrow included
static int ComboWidth(HWND combo, UINT dpi)
{
    auto font = reinterpret_cast<HFONT>(SendMessageW(combo, WM_GETFONT, 0, 0));
    int w = 0;
    for (int i = 0, n = ComboBox_GetCount(combo); i < n; i++) {
        std::wstring text(size_t(std::max(0, int(ComboBox_GetLBTextLen(combo, i)))) + 1, L'\0');
        ComboBox_GetLBText(combo, i, text.data());
        w = std::max(w, window_parts::TextWidth(combo, font, text.c_str()));
    }
    return w + GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) + MulDiv(12, int(dpi), 96);
}

enum
{
    ID_LIST = 100,
    ID_SWITCH,
    ID_LEDS,
    ID_SPIN,
    ID_APPLY_LEDS,
    ID_IDENTIFY,
    ID_OWN_COLOUR,
    ID_REFRESH,
    ID_OPEN_LOG,
    ID_SELFTEST,
    ID_RECONNECT_SCREEN,
    ID_START_OPENRGB,
    ID_CLOSE,
    ID_STATUS,
    ID_INTRO,
    ID_LABEL_LEDS,
    ID_RAZER_OPENRGB,
    ID_SPLIT,
    ID_KEY_COLORS,
    ID_CLOSE_PROGRAMS,
    ID_SMART_LIGHTS,
};

/* ---- Stats page options: a small window beside Lighting setup. Every change applies at once
 * (and is stored); "Default" puts the page back as it always was. */
namespace stats_options {

const wchar_t class_name[] = L"LightswitchStatsOptions";

enum
{
    ID_INTRO = 300,
    ID_TILES,
    ID_UP,
    ID_DOWN,
    ID_LABEL_TEMP,
    ID_TEMP,
    ID_LABEL_CLOCK,
    ID_CLOCK,
    ID_LABEL_COLOUR,
    ID_COLOUR_MODE,
    ID_COLOUR_PICK,
    ID_SWATCH,
    ID_DEFAULT,
    ID_DONE,
};

struct Window
{
    HWND hwnd = nullptr, list = nullptr;
    lighting::Engine* engine = nullptr;
    HFONT font = nullptr;
    HBRUSH swatch = nullptr;
    UINT dpi = 96;
    window_parts::Row field; ///< a row with a drop-down list
    bool filling = false;
    /// Every part in the list's order; the ticked ones are shown
    std::vector<std::pair<screen::StatsTile, bool>> parts;

    int Scale(int v) const { return MulDiv(v, dpi, 96); }

    HWND Child(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex_style = 0)
    {
        HWND h = CreateWindowExW(ex_style, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_module, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return h;
    }

    void Load()
    {
        auto opts = engine->GetScreen().stats;
        parts.clear();
        for (auto t : opts.tiles)
            parts.push_back({ t, true });
        for (int i = 0; i < int(screen::StatsTile::Count); i++)
            if (std::find(opts.tiles.begin(), opts.tiles.end(), screen::StatsTile(i)) == opts.tiles.end())
                parts.push_back({ screen::StatsTile(i), false });
        FillList(-1);
        ComboBox_SetCurSel(GetDlgItem(hwnd, ID_TEMP), opts.fahrenheit ? 1 : 0);
        ComboBox_SetCurSel(GetDlgItem(hwnd, ID_CLOCK), int(opts.clock));
        ComboBox_SetCurSel(GetDlgItem(hwnd, ID_COLOUR_MODE), opts.accent ? 1 : 0);
        UpdateColour(opts);
    }

    void FillList(int select)
    {
        filling = true;
        ListView_DeleteAllItems(list);
        for (size_t i = 0; i < parts.size(); i++) {
            LVITEMW item = {};
            item.mask = LVIF_TEXT;
            item.iItem = int(i);
            item.pszText = const_cast<wchar_t*>(screen::StatsTileName(parts[i].first));
            ListView_InsertItem(list, &item);
            ListView_SetCheckState(list, int(i), parts[i].second);
        }
        if (select >= 0)
            ListView_SetItemState(list, select, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        filling = false;
        UpdateButtons();
    }

    void UpdateButtons()
    {
        int sel = ListView_GetNextItem(list, -1, LVNI_SELECTED);
        EnableWindow(GetDlgItem(hwnd, ID_UP), sel > 0);
        EnableWindow(GetDlgItem(hwnd, ID_DOWN), sel >= 0 && sel + 1 < int(parts.size()));
    }

    void UpdateColour(const screen::StatsOptions& opts)
    {
        EnableWindow(GetDlgItem(hwnd, ID_COLOUR_PICK), opts.accent.has_value());
        if (swatch)
            DeleteObject(swatch);
        swatch = nullptr;
        if (opts.accent) {
            uint32_t c = *opts.accent;
            swatch = CreateSolidBrush(RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF));
        }
        HWND sw = GetDlgItem(hwnd, ID_SWATCH);
        ShowWindow(sw, opts.accent ? SW_SHOW : SW_HIDE);
        InvalidateRect(sw, nullptr, TRUE);
    }

    void Store(const screen::StatsOptions& opts)
    {
        auto scr = engine->GetScreen();
        scr.stats = opts;
        engine->SetScreen(scr);
    }

    screen::StatsOptions Current() const { return engine->GetScreen().stats; }

    void StoreTiles()
    {
        auto opts = Current();
        opts.tiles.clear();
        for (const auto& p : parts)
            if (p.second)
                opts.tiles.push_back(p.first);
        Store(opts);
    }

    void Create()
    {
        dpi = GetDpiForWindow(hwnd);
        NONCLIENTMETRICSW ncm = { sizeof(ncm) };
        SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
        font = lang::UiFont(ncm.lfMessageFont);
        Child(L"STATIC",
              T(L"Tick the items to show on the Universal Screen’s stats page and set their order (left to right, or "
                L"top to bottom on a vertical screen). Changes apply immediately."),
              0, ID_INTRO);
        field = window_parts::Measure(hwnd, font);
        list = Child(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOCOLUMNHEADER | WS_TABSTOP,
                     ID_TILES, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW col = {};
        col.mask = LVCF_WIDTH;
        col.cx = Scale(200);
        ListView_InsertColumn(list, 0, &col);
        Child(WC_BUTTONW, T(L"Move up"), BS_PUSHBUTTON | WS_TABSTOP, ID_UP);
        Child(WC_BUTTONW, T(L"Move down"), BS_PUSHBUTTON | WS_TABSTOP, ID_DOWN);
        Child(L"STATIC", T(L"Temperatures:"), SS_CENTERIMAGE, ID_LABEL_TEMP);
        HWND temp = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP, ID_TEMP);
        ComboBox_AddString(temp, T(L"Celsius (°C)"));
        ComboBox_AddString(temp, T(L"Fahrenheit (°F)"));
        Child(L"STATIC", T(L"Clock:"), SS_CENTERIMAGE, ID_LABEL_CLOCK);
        HWND clock = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP, ID_CLOCK);
        ComboBox_AddString(clock, T(L"Same as Windows")); // lang: the format of the clock
        ComboBox_AddString(clock, T(L"12-hour (3:45 PM)"));
        ComboBox_AddString(clock, T(L"24-hour (15:45)"));
        Child(L"STATIC", T(L"Colors:"), SS_CENTERIMAGE, ID_LABEL_COLOUR);
        HWND color = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP, ID_COLOUR_MODE);
        ComboBox_AddString(color, T(L"A different color for each")); // lang: for each item of the stats page; max 34
        ComboBox_AddString(color, T(L"One color for all")); // lang: max 34
        Child(WC_BUTTONW, T(L"Choose…"), BS_PUSHBUTTON | WS_TABSTOP, ID_COLOUR_PICK); // lang: a button: choose a color
        Child(L"STATIC", L"", 0, ID_SWATCH, WS_EX_CLIENTEDGE);
        Child(WC_BUTTONW, T(L"Default"), BS_PUSHBUTTON | WS_TABSTOP, ID_DEFAULT); // lang: a button: puts the settings back as they were at first
        Child(WC_BUTTONW, T(L"Close"), BS_DEFPUSHBUTTON | WS_TABSTOP, ID_DONE);
        Load();
    }

    /// Puts everything in its place; returns the client height the content needs (its bottom
    /// margin as wide as the side margins)
    int Layout()
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right, m = Scale(12), gap = Scale(8);
        // A label and its drop-down list, and every button, are one height: their text on one line
        int fh = field.height ? field.height : Scale(26);
        auto wide = [&](int id, int least) { return window_parts::WidthFor(hwnd, id, least); };
        int intro_h = window_parts::HeightFor(hwnd, ID_INTRO, w - 2 * m, Scale(50));
        MoveWindow(GetDlgItem(hwnd, ID_INTRO), m, m, w - 2 * m, intro_h, TRUE);
        int y = m + intro_h + Scale(6);
        int move_w = wide(ID_DOWN, wide(ID_UP, Scale(100)));
        int list_w = w - 2 * m - move_w - gap, list_h = Scale(116);
        MoveWindow(list, m, y, list_w, list_h, TRUE);
        ListView_SetColumnWidth(list, 0, list_w - Scale(8));
        MoveWindow(GetDlgItem(hwnd, ID_UP), w - m - move_w, y, move_w, fh, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_DOWN), w - m - move_w, y + fh + gap, move_w, fh, TRUE);
        y += list_h + gap * 2;
        int label_w = wide(ID_LABEL_TEMP, wide(ID_LABEL_CLOCK, wide(ID_LABEL_COLOUR, Scale(96)))), field_x = m + label_w + gap, field_w = w - field_x - m;
        MoveWindow(GetDlgItem(hwnd, ID_LABEL_TEMP), m, y, label_w, fh, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_TEMP), field_x, y, field_w, Scale(200), TRUE);
        y += fh + gap;
        MoveWindow(GetDlgItem(hwnd, ID_LABEL_CLOCK), m, y, label_w, fh, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_CLOCK), field_x, y, field_w, Scale(200), TRUE);
        y += fh + gap;
        MoveWindow(GetDlgItem(hwnd, ID_LABEL_COLOUR), m, y, label_w, fh, TRUE);
        int pick_w = wide(ID_COLOUR_PICK, Scale(80)), combo_w = field_w - pick_w - Scale(30) - 2 * gap;
        MoveWindow(GetDlgItem(hwnd, ID_COLOUR_MODE), field_x, y, combo_w, Scale(200), TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_SWATCH), field_x + combo_w + gap, y + Scale(2), Scale(30), fh - Scale(4), TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_COLOUR_PICK), w - m - pick_w, y, pick_w, fh, TRUE);
        y += fh + gap * 2;
        int done_w = wide(ID_DEFAULT, wide(ID_DONE, Scale(90)));
        MoveWindow(GetDlgItem(hwnd, ID_DONE), w - m - done_w, y, done_w, fh, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_DEFAULT), w - m - 2 * done_w - gap, y, done_w, fh, TRUE);
        return y + fh + m;
    }

    /// The client width the row of colors needs (the widest one), in the language in use
    int LeastClientWidth() const
    {
        auto wide = [&](int id, int least) { return window_parts::WidthFor(hwnd, id, least); };
        int label_w = wide(ID_LABEL_TEMP, wide(ID_LABEL_CLOCK, wide(ID_LABEL_COLOUR, Scale(96))));
        return 2 * Scale(12) + label_w + 3 * Scale(8) + ComboWidth(GetDlgItem(hwnd, ID_COLOUR_MODE), dpi) + Scale(30) + wide(ID_COLOUR_PICK, Scale(80));
    }

    /// The window as tall as its content (the height it was created with is only a first guess), and
    /// wider where another language needs it
    void FitHeight()
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        if (int narrow = LeastClientWidth() - int(rc.right); narrow > 0 && lang::current.load()) {
            window_parts::Grow(hwnd, narrow, 0);
            GetClientRect(hwnd, &rc);
        }
        RECT want = { 0, 0, rc.right, Layout() };
        AdjustWindowRectExForDpi(&want, DWORD(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE,
                                 DWORD(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)), dpi);
        SetWindowPos(hwnd, nullptr, 0, 0, want.right - want.left, want.bottom - want.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    /// Moved to a monitor with another scale: the font and the rows at that scale, the window
    /// where Windows puts it and as tall as its content there
    void Rescale(UINT new_dpi, const RECT& suggested)
    {
        dpi = new_dpi;
        font = window_parts::Refont(hwnd, font, dpi);
        field = window_parts::Measure(hwnd, font);
        SetWindowPos(hwnd, nullptr, suggested.left, suggested.top, suggested.right - suggested.left,
                     suggested.bottom - suggested.top, SWP_NOZORDER | SWP_NOACTIVATE);
        FitHeight();
    }

    void Move(int delta)
    {
        int sel = ListView_GetNextItem(list, -1, LVNI_SELECTED);
        int to = sel + delta;
        if (sel < 0 || to < 0 || to >= int(parts.size()))
            return;
        std::swap(parts[sel], parts[to]);
        FillList(to);
        SetFocus(list);
        StoreTiles();
    }

    void PickColour()
    {
        auto opts = Current();
        uint32_t c = opts.accent.value_or(0x55A3FF);
        static COLORREF custom[16] = {};
        CHOOSECOLORW cc = { sizeof(cc) };
        cc.hwndOwner = hwnd;
        cc.rgbResult = RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF);
        cc.lpCustColors = custom;
        cc.Flags = CC_RGBINIT | CC_FULLOPEN;
        BOOL chosen;
        {
            modal::Scope scope;
            chosen = ChooseColorW(&cc);
        }
        if (!chosen)
            return;
        opts.accent = (uint32_t(GetRValue(cc.rgbResult)) << 16) | (uint32_t(GetGValue(cc.rgbResult)) << 8) | GetBValue(cc.rgbResult);
        Store(opts);
        UpdateColour(opts);
    }

    void OnCommand(int id, int code)
    {
        switch (id) {
        case ID_UP:
            Move(-1);
            break;
        case ID_DOWN:
            Move(+1);
            break;
        case ID_TEMP:
            if (code == CBN_SELCHANGE) {
                auto opts = Current();
                opts.fahrenheit = ComboBox_GetCurSel(GetDlgItem(hwnd, ID_TEMP)) == 1;
                Store(opts);
            }
            break;
        case ID_CLOCK:
            if (code == CBN_SELCHANGE) {
                int c = ComboBox_GetCurSel(GetDlgItem(hwnd, ID_CLOCK));
                if (c >= 0 && c <= int(screen::ClockFormat::Hours24)) {
                    auto opts = Current();
                    opts.clock = screen::ClockFormat(c);
                    Store(opts);
                }
            }
            break;
        case ID_COLOUR_MODE:
            if (code == CBN_SELCHANGE) {
                auto opts = Current();
                bool one = ComboBox_GetCurSel(GetDlgItem(hwnd, ID_COLOUR_MODE)) == 1;
                if (one && !opts.accent) {
                    PickColour();
                    if (!Current().accent) // cancelled: stay with each part's own color
                        ComboBox_SetCurSel(GetDlgItem(hwnd, ID_COLOUR_MODE), 0);
                    break;
                }
                if (!one)
                    opts.accent.reset();
                Store(opts);
                UpdateColour(opts);
            }
            break;
        case ID_COLOUR_PICK:
            PickColour();
            break;
        case ID_DEFAULT:
            Store(screen::StatsOptions());
            Load();
            break;
        case ID_DONE:
        case IDCANCEL:
            DestroyWindow(hwnd);
            break;
        }
    }

    /// A tick changed: at least one part stays shown
    void OnItemChanged(const NMLISTVIEW* nm)
    {
        if (filling)
            return;
        if ((nm->uChanged & LVIF_STATE) && ((nm->uNewState ^ nm->uOldState) & LVIS_STATEIMAGEMASK) && nm->iItem >= 0
            && nm->iItem < int(parts.size())) {
            bool on = ListView_GetCheckState(list, nm->iItem) != FALSE;
            if (parts[nm->iItem].second != on) {
                parts[nm->iItem].second = on;
                if (std::none_of(parts.begin(), parts.end(), [](const auto& p) { return p.second; })) {
                    parts[nm->iItem].second = true;
                    filling = true;
                    ListView_SetCheckState(list, nm->iItem, TRUE);
                    filling = false;
                    MessageBeep(MB_OK);
                    return;
                }
                StoreTiles();
            }
        }
        UpdateButtons();
    }
};

Window* instance = nullptr;

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    Window* w = instance;
    switch (msg) {
    case WM_CREATE:
        w->hwnd = hwnd;
        dark_window::Follow(hwnd);
        w->Create();
        w->FitHeight();
        return 0;
    case WM_SIZE:
        if (w)
            w->Layout();
        return 0;
    case WM_DPICHANGED:
        if (w)
            w->Rescale(HIWORD(wParam), *reinterpret_cast<const RECT*>(lParam));
        return 0;
    case DM_GETDEFID: // (Enter, see TakesDialogKeys)
        return MAKELRESULT(ID_DONE, DC_HASDEFID);
    case WM_COMMAND:
        if (w)
            w->OnCommand(LOWORD(wParam), HIWORD(wParam));
        return 0;
    case WM_NOTIFY:
        {
            auto* hdr = reinterpret_cast<NMHDR*>(lParam);
            if (w && hdr->idFrom == ID_TILES && hdr->code == LVN_ITEMCHANGED)
                w->OnItemChanged(reinterpret_cast<NMLISTVIEW*>(lParam));
        }
        return 0;
    case WM_CTLCOLORSTATIC:
        if (w && w->swatch && reinterpret_cast<HWND>(lParam) == GetDlgItem(hwnd, ID_SWATCH))
            return reinterpret_cast<LRESULT>(w->swatch);
        break;
    case WM_DESTROY:
        if (w) {
            DeleteObject(w->font);
            if (w->swatch)
                DeleteObject(w->swatch);
            delete w;
            instance = nullptr;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/// Opens the stats page options, owned by `owner` (so it closes with it)
void Show(HWND owner, lighting::Engine& engine)
{
    if (instance) {
        ShowWindow(instance->hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(instance->hwnd);
        return;
    }
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = WndProc;
        wc.hInstance = g_module;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.hIcon = LoadIcon(g_module, MAKEINTRESOURCE(ICO_PROGRAM));
        wc.lpszClassName = class_name;
        RegisterClassExW(&wc);
        registered = true;
    }
    instance = new Window;
    instance->engine = &engine;
    /* Beside the window that opened it; opened from the flyout, that is the tray's hidden
     * window, and then it goes to the middle of the monitor the pointer is on. */
    UINT dpi = GetDpiForWindow(owner);
    RECT orc;
    GetWindowRect(owner, &orc);
    int w = MulDiv(440, dpi, 96), h = MulDiv(400, dpi, 96);
    int x = orc.left + MulDiv(60, dpi, 96), y = orc.top + MulDiv(60, dpi, 96);
    if (!IsWindowVisible(owner)) {
        POINT pt;
        GetCursorPos(&pt);
        HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi = { sizeof(mi) };
        if (GetMonitorInfoW(mon, &mi)) {
            // Sized for that monitor's scale, which the window takes there, not the owner's
            UINT mdpi = 96, dummy;
            if (SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &mdpi, &dummy))) {
                w = MulDiv(440, mdpi, 96);
                h = MulDiv(400, mdpi, 96);
            }
            // No larger than the work area, and its title bar on it
            w = std::min(w, int(mi.rcWork.right - mi.rcWork.left)), h = std::min(h, int(mi.rcWork.bottom - mi.rcWork.top));
            x = std::max(int(mi.rcWork.left + mi.rcWork.right - w) / 2, int(mi.rcWork.left));
            y = std::max(int(mi.rcWork.top + mi.rcWork.bottom - h) / 2, int(mi.rcWork.top));
        }
    }
    HWND hwnd = CreateWindowExW(0, class_name, T(L"Lightswitch — Stats page"), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, x, y, w, h,
                                owner, nullptr, g_module, nullptr);
    if (!hwnd) {
        delete instance;
        instance = nullptr;
        return;
    }
    ShowWindow(hwnd, SW_SHOWNORMAL);
}

} // namespace stats_options

/* ---- Splitting a zone: a small window beside Lighting setup. An addressable header that
 * chains several fans (or strips) is one zone to its controller; here its LEDs are divided into
 * parts in chain order, and each part becomes a row of its own with its own switch and color. */
namespace split_dialog {

const wchar_t class_name[] = L"LightswitchSplitZone";

enum
{
    ID_INTRO = 400,
    ID_EVEN_LABEL,
    ID_EVEN,
    ID_EVEN_LABEL2,
    ID_EVEN_APPLY,
    ID_PARTS,
    ID_NAME_LABEL,
    ID_NAME,
    ID_LEDS_LABEL,
    ID_PART_LEDS,
    ID_GROUP_LABEL,
    ID_GROUP,
    ID_ADD,
    ID_REMOVE,
    ID_SUM,
    ID_WHOLE,
    ID_IDENTIFY,
    ID_APPLY,
    ID_DONE,
};

struct Window
{
    HWND hwnd = nullptr, owner = nullptr, list = nullptr;
    lighting::Engine* engine = nullptr;
    HFONT font = nullptr;
    UINT dpi = 96;
    window_parts::Row field; ///< a row with a field
    bool filling = false;
    std::string key;        ///< the whole zone
    std::wstring name;
    unsigned leds = 0;
    lighting::Group group = lighting::Group::FansStrips; ///< what a new part starts in
    std::vector<lighting::SplitPart> parts, applied; ///< ... and as the zone is split now

    int Scale(int v) const { return MulDiv(v, dpi, 96); }
    int Selected() const { return ListView_GetNextItem(list, -1, LVNI_SELECTED); }

    HWND Child(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex_style = 0)
    {
        HWND h = CreateWindowExW(ex_style, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_module, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return h;
    }

    unsigned Assigned() const
    {
        unsigned n = 0;
        for (const auto& p : parts)
            n += p.leds;
        return n;
    }

    void SetRow(int i)
    {
        const auto& p = parts[i];
        std::wstring count = std::to_wstring(p.leds);
        ListView_SetItemText(list, i, 0, const_cast<wchar_t*>(p.name.c_str()));
        ListView_SetItemText(list, i, 1, count.data());
        ListView_SetItemText(list, i, 2, const_cast<wchar_t*>(T(lighting::GroupName(p.group))));
    }

    void FillList(int select)
    {
        filling = true;
        ListView_DeleteAllItems(list);
        for (size_t i = 0; i < parts.size(); i++) {
            LVITEMW item = {};
            item.mask = LVIF_TEXT;
            item.iItem = int(i);
            item.pszText = const_cast<wchar_t*>(L"");
            ListView_InsertItem(list, &item);
            SetRow(int(i));
        }
        if (select >= 0 && select < int(parts.size())) {
            ListView_SetItemState(list, select, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(list, select, FALSE);
        }
        filling = false;
        UpdateFields();
        UpdateSum();
    }

    /// The fields under the list show the selected part
    void UpdateFields()
    {
        int sel = Selected();
        bool valid = sel >= 0 && sel < int(parts.size());
        filling = true;
        for (int id : { ID_NAME, ID_PART_LEDS, ID_GROUP, ID_REMOVE })
            EnableWindow(GetDlgItem(hwnd, id), valid);
        SetWindowTextW(GetDlgItem(hwnd, ID_NAME), valid ? parts[sel].name.c_str() : L"");
        SetWindowTextW(GetDlgItem(hwnd, ID_PART_LEDS), valid ? std::to_wstring(parts[sel].leds).c_str() : L"");
        ComboBox_SetCurSel(GetDlgItem(hwnd, ID_GROUP), valid ? int(parts[sel].group) : -1);
        EnableWindow(GetDlgItem(hwnd, ID_ADD), parts.size() < lighting::max_split_parts);
        filling = false;
    }

    void UpdateSum()
    {
        unsigned n = Assigned();
        std::wstring total = std::to_wstring(leds), text;
        if (parts.empty())
            text = TN(L"Not split: one row for all %1 LEDs.|Not split: one row for all %1 LEDs.", leds);
        else if (n == leds)
            text = TN(L"All %1 LEDs are in parts.|All %1 LEDs are in parts.", leds);
        else if (n < leds)
            // lang: %1: a number; %3: the LEDs left over, one or more; "Rest" as it is translated alone
            text = lang::Fill(T(L"%1 of %2 LEDs are in parts. The last %3 become a part named Rest."),
                              { std::to_wstring(n), total, std::to_wstring(leds - n) });
        else
            // lang: %1 and %2: numbers of LEDs
            text = lang::Fill(T(L"The parts add up to %1 LEDs, but the zone has %2. LEDs past the end are cut off."),
                              { std::to_wstring(n), total });
        SetWindowTextW(GetDlgItem(hwnd, ID_SUM), text.c_str());
        // (a text of more lines than the last one, in a longer language)
        if (sum_h && SumHeight() != sum_h)
            Layout();
    }

    void Create()
    {
        dpi = GetDpiForWindow(hwnd);
        NONCLIENTMETRICSW ncm = { sizeof(ncm) };
        SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
        font = lang::UiFont(ncm.lfMessageFont);
        // lang: %1: a number of LEDs (2 or more); %2: the zone's name; "Identify" is the button
        std::wstring intro = TN(L"%2 has %1 LED. Split them into parts in chain order, starting from the first LED. Each part gets its own row, "
                                L"switch and color under the group you choose. Identify lights each part in a different color so you "
                                L"can check the order.|"
                                L"%2 has %1 LEDs. Split them into parts in chain order, starting from the first LED. Each part gets its own row, "
                                L"switch and color under the group you choose. Identify lights each part in a different color so you "
                                L"can check the order.",
                                leds, name);
        Child(L"STATIC", intro.c_str(), 0, ID_INTRO);
        field = window_parts::Measure(hwnd, font);
        Child(L"STATIC", T(L"Parts of"), SS_CENTERIMAGE, ID_EVEN_LABEL); // lang: before a number field: "Parts of [12] LEDs each"
        // (a fan has 12 LEDs, most often; a zone of 12 or fewer starts as two halves)
        unsigned each = leds > 12 ? 12 : std::max(1u, leds / 2);
        HWND even = Child(WC_EDITW, std::to_wstring(each).c_str(), ES_NUMBER | WS_TABSTOP, ID_EVEN, WS_EX_CLIENTEDGE);
        SendMessageW(even, EM_SETLIMITTEXT, 4, 0);
        Child(L"STATIC", T(L"LEDs each"), SS_CENTERIMAGE, ID_EVEN_LABEL2); // lang: after a number field: "Parts of [12] LEDs each"
        Child(WC_BUTTONW, T(L"Split evenly"), BS_PUSHBUTTON | WS_TABSTOP, ID_EVEN_APPLY);
        list = Child(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP, ID_PARTS, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        const wchar_t* headers[] = { T(L"Part"), T(L"LEDs"), T(L"Group") }; // lang: the heads of a list's columns; Part: of a row of LEDs
        int widths[] = { 180, 60, 140 };
        for (int i = 0; i < 3; i++) {
            LVCOLUMNW col = {};
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.pszText = const_cast<wchar_t*>(headers[i]);
            col.cx = Scale(widths[i]);
            ListView_InsertColumn(list, i, &col);
        }
        Child(L"STATIC", T(L"Name:"), SS_CENTERIMAGE, ID_NAME_LABEL);
        HWND name_edit = Child(WC_EDITW, L"", ES_AUTOHSCROLL | WS_TABSTOP, ID_NAME, WS_EX_CLIENTEDGE);
        SendMessageW(name_edit, EM_SETLIMITTEXT, 40, 0);
        Child(L"STATIC", T(L"LEDs:"), SS_CENTERIMAGE, ID_LEDS_LABEL); // lang: a number follows
        HWND leds_edit = Child(WC_EDITW, L"", ES_NUMBER | WS_TABSTOP, ID_PART_LEDS, WS_EX_CLIENTEDGE);
        SendMessageW(leds_edit, EM_SETLIMITTEXT, 4, 0);
        Child(L"STATIC", T(L"Group:"), SS_CENTERIMAGE, ID_GROUP_LABEL);
        HWND combo = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_GROUP);
        for (int g = 0; g < int(lighting::Group::Smart); g++) // (a header's LEDs are never smart lights)
            ComboBox_AddString(combo, T(lighting::GroupName(lighting::Group(g))));
        Child(WC_BUTTONW, T(L"Add part"), BS_PUSHBUTTON | WS_TABSTOP, ID_ADD);
        Child(WC_BUTTONW, T(L"Remove"), BS_PUSHBUTTON | WS_TABSTOP, ID_REMOVE);
        Child(L"STATIC", L"", 0, ID_SUM);
        Child(WC_BUTTONW, T(L"Don't split"), BS_PUSHBUTTON | WS_TABSTOP, ID_WHOLE);
        Child(WC_BUTTONW, T(L"Identify"), BS_PUSHBUTTON | WS_TABSTOP, ID_IDENTIFY); // lang: a button: lights it up, so you see which one it is
        Child(WC_BUTTONW, T(L"Apply"), BS_DEFPUSHBUTTON | WS_TABSTOP, ID_APPLY);
        Child(WC_BUTTONW, T(L"Close"), BS_PUSHBUTTON | WS_TABSTOP, ID_DONE);
        parts = applied = engine->GetZoneSplit(key);
        FillList(parts.empty() ? -1 : 0);
    }

    int sum_h = 0; ///< the sum's height as last laid out
    int SumHeight() const
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        return window_parts::HeightFor(hwnd, ID_SUM, rc.right - 2 * Scale(12), Scale(34));
    }

    /// The client width its widest row needs (the last row of buttons, the even split's, the part's)
    int LeastClientWidth() const
    {
        auto wide = [&](int id, int least) { return window_parts::WidthFor(hwnd, id, Scale(least)); };
        int buttons = wide(ID_WHOLE, 110) + 3 * (Scale(8) + std::max({ wide(ID_IDENTIFY, 84), wide(ID_APPLY, 84), wide(ID_DONE, 84) }));
        int even = wide(ID_EVEN_LABEL, 52) + Scale(2) + Scale(56) + wide(ID_EVEN_LABEL2, 64) + Scale(6) + wide(ID_EVEN_APPLY, 100);
        int part = wide(ID_NAME_LABEL, 42) + wide(ID_LEDS_LABEL, 38) + wide(ID_GROUP_LABEL, 44) + 3 * Scale(2) + Scale(60) + Scale(48)
            + Scale(132) + 2 * Scale(8);
        return 2 * Scale(12) + std::max({ buttons, even, part });
    }

    void Layout()
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        // The window grows where the texts of the language in use need it
        if (int narrow = LeastClientWidth() - int(rc.right); narrow > 0) {
            LONG before = rc.right;
            window_parts::Grow(hwnd, narrow, 0);
            GetClientRect(hwnd, &rc);
            if (rc.right != before)
                return; // (done at the new size, from its WM_SIZE)
        }
        int w = rc.right, h = rc.bottom, m = Scale(12), gap = Scale(8);
        // Labels, fields and every button one height, their text on one line
        int fh = field.height ? field.height : Scale(26), drop = field.drop;
        auto wide = [&](int id, int least) { return window_parts::WidthFor(hwnd, id, least); };
        int intro_h = window_parts::HeightFor(hwnd, ID_INTRO, w - 2 * m, 0);
        sum_h = SumHeight();
        MoveWindow(GetDlgItem(hwnd, ID_INTRO), m, m, w - 2 * m, intro_h, TRUE);
        int y = m + intro_h + gap;
        int x = m, even_w = wide(ID_EVEN_LABEL, Scale(52));
        MoveWindow(GetDlgItem(hwnd, ID_EVEN_LABEL), x, y, even_w, fh, TRUE);
        x += even_w + Scale(2);
        MoveWindow(GetDlgItem(hwnd, ID_EVEN), x, y + drop, Scale(50), fh - drop, TRUE);
        x += Scale(56);
        even_w = wide(ID_EVEN_LABEL2, Scale(64));
        MoveWindow(GetDlgItem(hwnd, ID_EVEN_LABEL2), x, y, even_w, fh, TRUE);
        x += even_w + Scale(6);
        MoveWindow(GetDlgItem(hwnd, ID_EVEN_APPLY), x, y, wide(ID_EVEN_APPLY, Scale(100)), fh, TRUE);
        y += fh + gap;
        // Under the list: the part's row, Add and Remove, the sum, the last row and the margin
        int bottom = fh * 3 + sum_h + gap * 4 + m;
        int list_h = std::max(Scale(80), h - y - bottom);
        MoveWindow(list, m, y, w - 2 * m, list_h, TRUE);
        // (the last column takes the rest, less a scroll bar's room)
        RECT inside;
        GetClientRect(list, &inside);
        int rest = int(inside.right) - ListView_GetColumnWidth(list, 0) - ListView_GetColumnWidth(list, 1);
        ListView_SetColumnWidth(list, 2, std::max(Scale(100), rest - GetSystemMetricsForDpi(SM_CXVSCROLL, dpi)));
        y += list_h + gap;
        // The selected part: name, LED count, group
        x = m;
        int name_label_w = wide(ID_NAME_LABEL, Scale(42)), leds_label_w = wide(ID_LEDS_LABEL, Scale(38)),
            group_label_w = wide(ID_GROUP_LABEL, Scale(44));
        MoveWindow(GetDlgItem(hwnd, ID_NAME_LABEL), x, y, name_label_w, fh, TRUE);
        x += name_label_w + Scale(2);
        int group_w = Scale(132), leds_w = Scale(48);
        int name_w = std::max(Scale(60), w - m - x - leds_label_w - Scale(2) - leds_w - group_label_w - Scale(2) - group_w - 2 * gap);
        MoveWindow(GetDlgItem(hwnd, ID_NAME), x, y + drop, name_w, fh - drop, TRUE);
        x += name_w + gap;
        MoveWindow(GetDlgItem(hwnd, ID_LEDS_LABEL), x, y, leds_label_w, fh, TRUE);
        x += leds_label_w + Scale(2);
        MoveWindow(GetDlgItem(hwnd, ID_PART_LEDS), x, y + drop, leds_w, fh - drop, TRUE);
        x += leds_w + gap;
        MoveWindow(GetDlgItem(hwnd, ID_GROUP_LABEL), x, y, group_label_w, fh, TRUE);
        x += group_label_w + Scale(2);
        MoveWindow(GetDlgItem(hwnd, ID_GROUP), x, y, w - m - x, Scale(300), TRUE);
        SendMessageW(GetDlgItem(hwnd, ID_GROUP), CB_SETDROPPEDWIDTH, WPARAM(ComboWidth(GetDlgItem(hwnd, ID_GROUP), dpi)), 0); // (at least)
        y += fh + gap;
        int add_w = wide(ID_REMOVE, wide(ID_ADD, Scale(90)));
        MoveWindow(GetDlgItem(hwnd, ID_ADD), m, y, add_w, fh, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_REMOVE), m + add_w + gap, y, add_w, fh, TRUE);
        y += fh + gap;
        MoveWindow(GetDlgItem(hwnd, ID_SUM), m, y, w - 2 * m, sum_h, TRUE);
        y += sum_h + gap;
        int bw = wide(ID_IDENTIFY, wide(ID_APPLY, wide(ID_DONE, Scale(84))));
        MoveWindow(GetDlgItem(hwnd, ID_WHOLE), m, y, wide(ID_WHOLE, Scale(110)), fh, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_DONE), w - m - bw, y, bw, fh, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_APPLY), w - m - 2 * bw - gap, y, bw, fh, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_IDENTIFY), w - m - 3 * bw - 2 * gap, y, bw, fh, TRUE);
    }

    /// Moved to a monitor with another scale: the font, the rows and the list's columns (as wide
    /// as they were, at the new scale), the window where Windows puts it, laid out there
    void Rescale(UINT new_dpi, const RECT& suggested)
    {
        UINT old_dpi = dpi;
        dpi = new_dpi;
        font = window_parts::Refont(hwnd, font, dpi);
        field = window_parts::Measure(hwnd, font);
        for (int i = 0; i < 3; i++)
            ListView_SetColumnWidth(list, i, MulDiv(ListView_GetColumnWidth(list, i), int(dpi), int(old_dpi)));
        SetWindowPos(hwnd, nullptr, suggested.left, suggested.top, suggested.right - suggested.left,
                     suggested.bottom - suggested.top, SWP_NOZORDER | SWP_NOACTIVATE);
        Layout();
    }

    void Apply()
    {
        engine->SetZoneSplit(key, parts);
        applied = parts;
        SetTimer(owner, 1, 300, nullptr); // Lighting setup lists the rows again
    }

    void SplitEvenly()
    {
        BOOL ok = FALSE;
        UINT each = GetDlgItemInt(hwnd, ID_EVEN, &ok, FALSE);
        if (!ok || each == 0 || each > leds) {
            MessageBeep(MB_ICONWARNING);
            SetFocus(GetDlgItem(hwnd, ID_EVEN));
            return;
        }
        size_t count = std::min<size_t>(leds / each, lighting::max_split_parts);
        // (The names are stored, and the user's to change: not in the language of the moment.
        // Most fans have a dozen LEDs or two; a longer run is more likely a strip, and a zone that
        // isn't a fan header has parts)
        const wchar_t* base = group == lighting::Group::FansStrips && each <= 24 ? L"Fan " : L"Part ";
        parts.clear();
        for (size_t i = 0; i < count; i++)
            parts.push_back({ base + std::to_wstring(i + 1), each, group });
        FillList(0);
    }

    void OnCommand(int id, int code)
    {
        int sel = Selected();
        bool valid = sel >= 0 && sel < int(parts.size());
        switch (id) {
        case ID_EVEN_APPLY:
            SplitEvenly();
            break;
        case ID_NAME:
            if (code == EN_CHANGE && valid && !filling) {
                wchar_t text[64] = {};
                GetDlgItemTextW(hwnd, ID_NAME, text, 64);
                parts[sel].name = text;
                SetRow(sel);
            }
            break;
        case ID_PART_LEDS:
            if (code == EN_CHANGE && valid && !filling) {
                BOOL ok = FALSE;
                UINT n = GetDlgItemInt(hwnd, ID_PART_LEDS, &ok, FALSE);
                if (ok && n >= 1 && n <= 4096) {
                    parts[sel].leds = n;
                    SetRow(sel);
                    UpdateSum();
                }
            }
            break;
        case ID_GROUP:
            if (code == CBN_SELCHANGE && valid && !filling) {
                int g = ComboBox_GetCurSel(GetDlgItem(hwnd, ID_GROUP));
                if (g >= 0 && g < lighting::GroupCount) {
                    parts[sel].group = lighting::Group(g);
                    SetRow(sel);
                }
            }
            break;
        case ID_ADD:
            if (parts.size() < lighting::max_split_parts) {
                unsigned used = Assigned();
                unsigned n = used < leds ? leds - used : 12;
                parts.push_back({ L"Part " + std::to_wstring(parts.size() + 1), n, valid ? parts[sel].group : group });
                FillList(int(parts.size()) - 1);
                SetFocus(GetDlgItem(hwnd, ID_NAME));
                SendMessageW(GetDlgItem(hwnd, ID_NAME), EM_SETSEL, 0, -1);
            }
            break;
        case ID_REMOVE:
            if (valid) {
                parts.erase(parts.begin() + sel);
                FillList(std::min(sel, int(parts.size()) - 1));
            }
            break;
        case ID_WHOLE:
            parts.clear();
            FillList(-1);
            Apply();
            break;
        case ID_IDENTIFY:
            Apply();
            engine->Identify(key);
            break;
        case ID_APPLY:
            Apply();
            break;
        case ID_DONE:
        case IDCANCEL:
            if (parts != applied) { // (a dozen fans named by hand aren't lost with one click)
                const HWND window = hwnd;
                const int answer = info_window::Ask(window, T(L"Lightswitch — Lighting setup"), T(L"Save your changes?"),
                                                    { { IDYES, T(L"&Save") }, { IDNO, T(L"Do&n't save") }, { IDCANCEL, T(L"Cancel") } }, IDYES, IDCANCEL);
                if (answer == IDCANCEL || !IsWindow(window))
                    break;
                if (answer == IDYES)
                    Apply();
            }
            DestroyWindow(hwnd);
            break;
        }
    }
};

Window* instance = nullptr;

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    Window* w = instance;
    switch (msg) {
    case WM_CREATE:
        w->hwnd = hwnd;
        dark_window::Follow(hwnd);
        w->Create();
        w->Layout();
        return 0;
    case WM_SIZE:
        if (w)
            w->Layout();
        return 0;
    case WM_DPICHANGED:
        if (w)
            w->Rescale(HIWORD(wParam), *reinterpret_cast<const RECT*>(lParam));
        return 0;
    case DM_GETDEFID: // (Enter, see TakesDialogKeys)
        return MAKELRESULT(ID_APPLY, DC_HASDEFID);
    case WM_CLOSE:
        if (w)
            w->OnCommand(ID_DONE, 0);
        return 0;
    case WM_GETMINMAXINFO:
        {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            UINT dpi = GetDpiForWindow(hwnd);
            mmi->ptMinTrackSize = window_parts::LeastSize(hwnd, { MulDiv(470, dpi, 96), MulDiv(420, dpi, 96) });
        }
        return 0;
    case WM_COMMAND:
        if (w)
            w->OnCommand(LOWORD(wParam), HIWORD(wParam));
        return 0;
    case WM_NOTIFY:
        {
            auto* hdr = reinterpret_cast<NMHDR*>(lParam);
            if (w && hdr->idFrom == ID_PARTS && hdr->code == LVN_ITEMCHANGED && !w->filling)
                w->UpdateFields();
        }
        return 0;
    case WM_DESTROY:
        if (w) {
            DeleteObject(w->font);
            delete w;
            instance = nullptr;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/// Opens the split window for a zone, owned by `owner` (so it closes with it)
void Show(HWND owner, lighting::Engine& engine, const std::string& key, const std::wstring& name, unsigned leds,
          lighting::Group group)
{
    if (instance)
        DestroyWindow(instance->hwnd); // (one at a time: it is about the row that is selected now)
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = WndProc;
        wc.hInstance = g_module;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.hIcon = LoadIcon(g_module, MAKEINTRESOURCE(ICO_PROGRAM));
        wc.lpszClassName = class_name;
        RegisterClassExW(&wc);
        registered = true;
    }
    instance = new Window;
    instance->engine = &engine;
    instance->owner = owner;
    instance->key = key;
    instance->name = name;
    instance->leds = leds;
    instance->group = group;
    UINT dpi = GetDpiForWindow(owner);
    RECT orc;
    GetWindowRect(owner, &orc);
    RECT at = window_parts::FitInto(window_parts::WorkArea(owner), orc.left + MulDiv(80, dpi, 96), orc.top + MulDiv(40, dpi, 96),
                                    MulDiv(500, dpi, 96), MulDiv(560, dpi, 96));
    std::wstring title = lang::Fill(T(L"Lightswitch — Split %1"), { name }); // lang: a window's title; %1: the name of a row of LEDs
    HWND hwnd = CreateWindowExW(0, class_name, title.c_str(), WS_OVERLAPPEDWINDOW & ~(WS_MINIMIZEBOX | WS_MAXIMIZEBOX),
                                at.left, at.top, at.right - at.left, at.bottom - at.top, owner, nullptr, g_module, nullptr);
    if (!hwnd) {
        delete instance;
        instance = nullptr;
        return;
    }
    ShowWindow(hwnd, SW_SHOWNORMAL);
}

} // namespace split_dialog

/// One line of the list: a zone of a device
struct Row
{
    std::string device, zone; ///< keys
    bool device_on = false, zone_on = false, supported = true, can_identify = false, resizable = false, own_look = false;
    unsigned leds = 0, leds_min = 0, leds_max = 0;
    // What "Split…" works on: the zone itself, or the whole zone this row is a part of
    bool can_split = false;
    bool key_colors = false, keys = false; ///< single LEDs can be given colors; they are keys
    std::string split_key;
    std::wstring split_name;
    unsigned split_leds = 0;
    lighting::Group group = lighting::Group::Other;
};

struct Window
{
    HWND hwnd = nullptr;
    lighting::Engine* engine = nullptr;
    HWND list = nullptr, leds = nullptr, spin = nullptr, status = nullptr;
    HFONT font = nullptr;
    std::vector<Row> rows;
    std::vector<lighting::DeviceView> shown; ///< what the list was filled from
    bool filling = false;
    std::pair<std::string, unsigned> leds_for; ///< the zone and the count its "LEDs:" field was set to
    UINT dpi = 96;
    int leds_label_w = 0; ///< "LEDs:" as wide as its text, so the gap after it is the row's gap
    int razer_box_w = 0;  ///< the Razer option as wide as its box and text, so "Close them" can follow it
    /* What is connected decides what is shown, so that no maker or program is named that means
     * nothing to the user: the Razer option with a Razer device (or a receiver of one, whose mouse
     * may sleep) and a Synapse that shows Lightswitch's colors, "Close them" with a program it closes in the way, the OpenRGB button with OpenRGB,
     * Reconnect with a Universal Screen. The row of the Razer option and "Close them" goes when
     * neither is there. */
    bool show_razer = true, show_close = false, show_openrgb = true, show_reconnect = false;
    /// This PC has a Universal Screen (its owner didn't say that it is gone): one that dropped off
    /// USB is still named, with the button that brings it back
    bool screen_seen = false;
    bool razer_offered = false; ///< the Razer option was there: it doesn't go under the pointer that has just ticked it
    bool OptionRow() const { return show_razer || show_close || smart_low; }
    /// "Smart lights…" is at the end of the zone row, over Close; on a display too narrow for that row
    /// (a small one at a high scale, or a language with long words) it is a row lower, at the same end
    bool smart_low = false;
    int status_h = 0;     ///< the status lines' height as last laid out
    int intro_h = 0;      ///< the same for the words above the list
    window_parts::Row field; ///< the zone row: it has a field

    int Scale(int v) const { return MulDiv(v, dpi, 96); }
    int Selected() const { return ListView_GetNextItem(list, -1, LVNI_SELECTED); }

    /* The rows of buttons, left to right (at 96 DPI). Buttons that belong together are `gap`
     * apart, groups twice that. The repair buttons and Close share the bottom row, so the window
     * is never narrower than that row (see MinClientWidth). */
    static constexpr int kGap = 8, kGroupGap = 16, kMargin = 12, kCloseW = 110, kCloseProgramsW = 120;
    static constexpr int kRepair[] = { ID_REFRESH, ID_START_OPENRGB, ID_OPEN_LOG, ID_SELFTEST, ID_RECONNECT_SCREEN };
    static constexpr int kRepairW[] = { 90, 130, 110, 130, 160 };

    /// The client width the bottom row needs at `dpi`: the repair buttons, a group's gap, Close
    /// (each scaled as LayoutChildren scales it)
    static int MinClientWidth(UINT dpi)
    {
        auto scale = [dpi](int v) { return MulDiv(v, int(dpi), 96); };
        int w = 2 * scale(kMargin) + scale(kGroupGap) + scale(kCloseW);
        for (size_t i = 0; i < std::size(kRepairW); i++)
            w += scale(kRepairW[i]) + (i ? scale(kGap) : 0);
        return w;
    }

    /// The first button of the zone row has room for either of its two texts
    int SwitchWidth() const
    {
        return std::max(window_parts::ButtonWidth(hwnd, font, T(L"Switch on"), Scale(100), dpi),
                        window_parts::ButtonWidth(hwnd, font, T(L"Switch off"), Scale(100), dpi));
    }

    /// The same for the other buttons: room for each text one has in turn
    int Widest(int id, int least) const
    {
        int w = window_parts::WidthFor(hwnd, id, least);
        auto also = [&](std::initializer_list<const wchar_t*> texts) {
            for (const wchar_t* text : texts)
                w = window_parts::ButtonWidth(hwnd, font, text, w, dpi);
        };
        switch (id) {
        case ID_START_OPENRGB: also({ T(L"Start OpenRGB"), T(L"Restart OpenRGB"), T(L"Restarting…") }); break;
        case ID_RECONNECT_SCREEN: also({ T(L"Reconnect the screen"), T(L"Reconnecting…") }); break;
        case ID_CLOSE_PROGRAMS: also({ T(L"Close them…"), T(L"Closing…") }); break;
        case ID_KEY_COLORS: also({ T(L"Key colors…"), T(L"LED colors…") }); break;
        }
        return w;
    }

    /// As MinClientWidth, or more where a row's texts, in the language in use, need it
    int LeastClientWidth() const
    {
        auto wide = [&](int id, int least) { return Widest(id, Scale(least)); };
        int option = 2 * Scale(kMargin) + (show_razer ? razer_box_w : 0) + (show_razer && show_close ? Scale(kGroupGap) : 0)
            + (show_close ? wide(ID_CLOSE_PROGRAMS, kCloseProgramsW) : 0)
            + (smart_low ? Scale(kGroupGap) + wide(ID_SMART_LIGHTS, kCloseW) : 0);
        int w = 2 * Scale(kMargin) + Scale(kGroupGap) + window_parts::WidthFor(hwnd, ID_CLOSE, Scale(kCloseW));
        for (size_t i = 0; i < std::size(kRepairW); i++)
            w += RepairWidth(i) + (i ? Scale(kGap) : 0);
        return std::max({ w, ZoneRowWidth(!smart_low), option });
    }
    /// The client width the zone row needs, with "Smart lights…" at its end or without it
    int ZoneRowWidth(bool smart) const
    {
        auto wide = [&](int id, int least) { return Widest(id, Scale(least)); };
        // (as LayoutChildren places them)
        return 2 * Scale(kMargin) + SwitchWidth() + wide(ID_IDENTIFY, 80) + wide(ID_OWN_COLOUR, 150) + leds_label_w + Scale(64)
            + wide(ID_APPLY_LEDS, 50) + wide(ID_SPLIT, 80) + wide(ID_KEY_COLORS, 100)
            + 5 * Scale(kGap) + 2 + 2 * Scale(kGroupGap) + (smart ? Scale(kGroupGap) + wide(ID_SMART_LIGHTS, kCloseW) : 0);
    }
    bool SmartLow() const
    {
        RECT work = window_parts::WorkArea(hwnd), frame {};
        AdjustWindowRectExForDpi(&frame, DWORD(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE, DWORD(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)), dpi);
        return ZoneRowWidth(true) > int(work.right - work.left) - int(frame.right - frame.left);
    }
    int RepairWidth(size_t i) const { return Widest(kRepair[i], Scale(kRepairW[i])); }
    int IntroHeight(int width) const { return window_parts::HeightFor(hwnd, ID_INTRO, width - 2 * Scale(kMargin), 0); }

    /// The height of every row under the list and of every button: the zone row's, which has a field
    int RowHeight() const { return field.height ? field.height : Scale(26); }

    /// The client height that holds the list's few rows, every status line and the rows under them
    /// (see LayoutChildren), with the status lines as tall as at `width`
    int NeededClientHeight(int width) const
    {
        int m = Scale(kMargin), rows = OptionRow() ? 3 : 2;
        return m + IntroHeight(width) + Scale(kGap) + Scale(100) + RowHeight() * rows + Scale(kGap) * (rows + 1) + m + StatusHeight(width - 2 * m);
    }

    /// The smallest client height: the status lines wrap most at the smallest width, so the window
    /// never cuts off the rows under them when it is made narrower
    int MinClientHeight() const { return NeededClientHeight(LeastClientWidth()); }

    /// The height the status lines take at `width`, every line whole (a vendor program that holds
    /// devices adds a line each, and a long one wraps)
    int StatusHeight(int width) const
    {
        int len = GetWindowTextLengthW(status);
        std::wstring text(size_t(len) + 1, L'\0');
        GetWindowTextW(status, text.data(), len + 1);
        text.resize(size_t(len));
        HDC dc = GetDC(status);
        HGDIOBJ old = SelectObject(dc, font);
        RECT rc = { 0, 0, std::max(width, 1), 0 };
        DrawTextW(dc, text.c_str(), -1, &rc, DT_CALCRECT | DT_WORDBREAK | DT_EXPANDTABS | DT_NOPREFIX);
        SelectObject(dc, old);
        ReleaseDC(status, dc);
        return int(rc.bottom);
    }
    const Row* SelectedRow() const
    {
        int i = Selected();
        return i >= 0 && i < int(rows.size()) ? &rows[i] : nullptr;
    }

    /// What the Switch column says
    static std::array<const wchar_t*, 5> Switches()
    {
        // lang: how a device's switch is, in a list; (zone): only this part of it is off
        return { T(L"Not supported"), T(L"Off"), T(L"Off (zone)"), T(L"On"), T(L"On (lighting off)") };
    }

    void Fill()
    {
        std::string sel_zone = SelectedRow() ? SelectedRow()->zone : std::string();
        // (a zone that was just split, or made whole again, has other rows now: the first of them)
        std::string sel_split = SelectedRow() ? SelectedRow()->split_key : std::string();
        bool sel_found = false;
        auto st = engine->GetStatus();
        // The same rows as before: only the texts that changed are set, so a long list stays where it
        // was scrolled to while a light somewhere in it answers or not
        std::vector<std::pair<std::string, lighting::Group>> before, now;
        for (const Row& r : rows)
            before.emplace_back(r.zone, r.group);
        for (const auto& d : st.devices)
            for (const auto& z : d.zones)
                now.emplace_back(z.key, z.group);
        const bool same = before == now;
        const int scrolled = GetScrollPos(list, SB_VERT);
        shown = st.devices;
        rows.clear();
        filling = true;
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        if (!same)
            ListView_DeleteAllItems(list);
        int index = 0;
        for (const auto& d : st.devices) {
            for (const auto& z : d.zones) {
                Row r;
                r.device = d.key;
                r.zone = z.key;
                r.device_on = d.on;
                r.zone_on = z.on;
                r.supported = d.supported;
                r.can_identify = d.can_identify && z.driven;
                r.resizable = z.resizable;
                r.leds = z.leds;
                r.leds_min = z.leds_min;
                r.leds_max = z.leds_max;
                r.own_look = z.look.has_value();
                r.can_split = z.splittable || !z.whole.empty();
                r.key_colors = lighting::HasKeyColors(d, z);
                r.keys = lighting::HasKeys(d, z);
                r.split_key = z.whole.empty() ? z.key : z.whole;
                r.split_name = z.whole.empty() ? z.name : z.whole_name;
                r.split_leds = z.whole.empty() ? z.leds : z.whole_leds;
                r.group = z.group;
                std::wstring device = d.name;
                std::wstring zone = z.name;
                std::wstring on = Switches()[!d.supported ? 0 : !d.on ? 1 : !z.on ? 2 : z.driven ? 3 : 4];
                std::wstring leds_text = z.backlight ? std::wstring(T(L"backlight")) : z.leds ? std::to_wstring(z.leds) : L"—";
                if (!z.layout.empty() && !z.backlight)
                    leds_text = lang::Fill(T(L"%1 (%2)"), { leds_text, T(z.layout.c_str()) }); // lang: a number of LEDs, and how they lie: "24 (linear)"
                // lang: %1: how it is reached: "OpenRGB"; %2: what it is: "Keyboard"
                std::wstring kind = lang::Fill(d.direct ? T(L"%1: %2") : T(L"%1: %2, built-in modes only"),
                                               { T(lighting::BackendName(d.backend)), T(d.kind.c_str()) });
                std::wstring state = T(d.state.c_str());
                if (!d.vendor_app.empty())
                    state += (state.empty() ? L"" : L"; ") + lang::Fill(T(L"%1 is running"), { d.vendor_app }); // lang: %1: a program
                if (!d.note.empty())
                    state += (state.empty() ? L"" : L"; ") + std::wstring(T(d.note.c_str()));
                LVITEMW item = {};
                item.mask = LVIF_TEXT | LVIF_GROUPID;
                item.iItem = index;
                item.iGroupId = int(z.group) + 1;
                item.pszText = device.data();
                if (!same)
                    ListView_InsertItem(list, &item);
                int column = 0;
                for (std::wstring* text : { &device, &zone, &on, &leds_text, &kind, &state })
                    SetCell(index, column++, *text);
                if (z.key == sel_zone) {
                    if (!same)
                        ListView_SetItemState(list, index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                    sel_found = true;
                }
                rows.push_back(r);
                index++;
            }
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        // (with groups shown the list scrolls by pixels)
        if (!same && scrolled > 0)
            ListView_Scroll(list, 0, scrolled - GetScrollPos(list, SB_VERT));
        for (size_t i = 0; i < rows.size() && !sel_found && !sel_split.empty(); i++)
            if (rows[i].split_key == sel_split) {
                ListView_SetItemState(list, int(i), LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                ListView_EnsureVisible(list, int(i), FALSE);
                sel_found = true;
            }
        filling = false;
        UpdateStatus();
        UpdateControls();
    }

    /// (only a text that changed: the list doesn't flicker, and a screen reader isn't told all of it again)
    void SetCell(int row, int column, std::wstring& text)
    {
        wchar_t now[600] = {};
        ListView_GetItemText(list, row, column, now, int(std::size(now)));
        if (text != now)
            ListView_SetItemText(list, row, column, text.data());
    }

    static std::wstring TextOf(HWND h)
    {
        int len = GetWindowTextLengthW(h);
        std::wstring text(size_t(len) + 1, L'\0');
        GetWindowTextW(h, text.data(), len + 1);
        text.resize(size_t(len));
        return text;
    }

    /// The words above the list: the LED counts only where a zone has one to set, OpenRGB only
    /// where it is installed
    static std::wstring IntroText(const lighting::Status& st)
    {
        bool openrgb = st.openrgb_installed || st.openrgb_connected || st.openrgb_service;
        std::wstring text = T(L"All lighting devices and zones found. Lightswitch doesn't change a device until you switch it on, "
                              L"here or on the Lighting page.");
        if (st.resizable_zones)
            // lang: header: the plug on the motherboard
            text += std::wstring(L" ") + T(L"Set the LED count for each addressable header (most fans have 12). A header with "
                                           L"several chained fans can be split into one row per fan.");
        // lang: Rescan: the button below
        text += std::wstring(L" ") + (openrgb ? T(L"If a device is missing or misbehaving, try Rescan or restart OpenRGB.")
                                              : T(L"If a device is missing or misbehaving, try Rescan."));
        return text + L" " + T(L"When asking for help, attach the self-test report.");
    }

    void UpdateStatus()
    {
        auto st = engine->GetStatus();
        // A line for each kind of lighting this PC has: none for a maker or a program that isn't here
        std::wstring text = st.master ? T(L"Lighting control: on")
            : st.devices.empty()           ? T(L"Lighting control: off")
                                           : T(L"Lighting control: off (switched-on devices are dark)");
        // lang: %1: a program or a maker; %2: how it is: "Connected"
        auto line = [&text](const wchar_t* name, const std::wstring& how) { text += L"\r\n" + lang::Fill(T(L"%1: %2"), { name, how }); };
        if (st.openrgb_installed || st.openrgb_connected || st.openrgb_service || st.openrgb_hint)
            // lang: %1: how OpenRGB is: "5 devices"
            line(L"OpenRGB", st.openrgb_ours ? lang::Fill(T(L"%1 (started by Lightswitch, stopped when it quits)"), { st.openrgb_status })
                                             : st.openrgb_status);
        if (st.razer_present)
            line(L"Razer", st.razer_status);
        if (st.lianli_present)
            line(L"Lian Li", st.lianli_status);
        screen_seen |= st.ScreenShown();
        if (!st.screen_status.empty() && screen_seen)
            // lang: %1: the name of a small USB screen: "Universal Screen"; %2: how it is or what it shows: "Off"
            text += L"\r\n" + lang::Fill(T(L"%1 LCD: %2"), { st.screen_name, st.screen_status });
        for (const auto& c : st.conflicts)
            // lang: %1: a program; %2: whole sentences, what to do about it
            text += L"\r\n" + lang::Fill(c.windowless ? T(L"%1 runs as background services (no window to quit). %2") : T(L"%1 is running. %2"),
                                         { c.app, T(c.advice.c_str()) });
        if (st.closing)
            text += std::wstring(L"\r\n") + T(L"Closing the other lighting programs…");
        else if (!st.close_result.empty())
            text += L"\r\n" + st.close_result;
        SetWindowTextW(status, text.c_str());
        std::wstring intro = IntroText(st);
        if (TextOf(GetDlgItem(hwnd, ID_INTRO)) != intro)
            SetDlgItemTextW(hwnd, ID_INTRO, intro.c_str());
        razer_offered |= st.razer_way_offered;
        bool razer = st.razer_present && razer_offered, closer = st.can_close || st.closing;
        bool reconnects = st.screen_can_reconnect && screen_seen;
        bool openrgb = st.openrgb_installed || st.openrgb_connected || st.openrgb_service;
        bool moved = razer != show_razer || closer != show_close || openrgb != show_openrgb
            || reconnects != show_reconnect;
        show_razer = razer;
        show_close = closer;
        show_openrgb = openrgb;
        show_reconnect = reconnects;
        if (RECT rc; GetClientRect(hwnd, &rc) && (moved || StatusHeight(rc.right - 2 * Scale(kMargin)) != status_h || IntroHeight(rc.right) != intro_h))
            LayoutChildren();
        ShowWindow(GetDlgItem(hwnd, ID_RAZER_OPENRGB), show_razer ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(hwnd, ID_START_OPENRGB), show_openrgb ? SW_SHOW : SW_HIDE);
        // "Close them": while a program it closes is in the way, and while it works
        HWND close_programs = GetDlgItem(hwnd, ID_CLOSE_PROGRAMS);
        ShowWindow(close_programs, show_close ? SW_SHOW : SW_HIDE);
        EnableWindow(close_programs, !st.closing);
        SetWindowTextW(close_programs, st.closing ? T(L"Closing…") : T(L"Close them…"));
        // (only where there is a Universal Screen)
        HWND reconnect = GetDlgItem(hwnd, ID_RECONNECT_SCREEN);
        ShowWindow(reconnect, show_reconnect ? SW_SHOW : SW_HIDE);
        EnableWindow(reconnect, !st.screen_reconnecting);
        SetWindowTextW(reconnect, st.screen_reconnecting ? T(L"Reconnecting…") : T(L"Reconnect the screen"));
        HWND start = GetDlgItem(hwnd, ID_START_OPENRGB);
        SetWindowTextW(start, st.openrgb_restarting                     ? T(L"Restarting…")
                                  : st.openrgb_service || st.openrgb_ours ? T(L"Restart OpenRGB")
                                                                          : T(L"Start OpenRGB"));
        EnableWindow(start, !st.openrgb_restarting
                                && (st.OpenRgbRestartable() || (st.openrgb_installed && !st.openrgb_connected && !st.openrgb_too_old)));
    }

    void UpdateControls()
    {
        const Row* r = SelectedRow();
        HWND sw = GetDlgItem(hwnd, ID_SWITCH);
        EnableWindow(sw, r && r->supported);
        SetWindowTextW(sw, r && r->device_on && r->zone_on ? T(L"Switch off") : T(L"Switch on"));
        EnableWindow(GetDlgItem(hwnd, ID_IDENTIFY), r && r->can_identify);
        EnableWindow(GetDlgItem(hwnd, ID_OWN_COLOUR), r && r->own_look);
        bool resizable = r && r->resizable;
        EnableWindow(leds, resizable);
        EnableWindow(spin, resizable);
        EnableWindow(GetDlgItem(hwnd, ID_APPLY_LEDS), resizable);
        EnableWindow(GetDlgItem(hwnd, ID_SPLIT), r && r->can_split);
        HWND keys = GetDlgItem(hwnd, ID_KEY_COLORS);
        EnableWindow(keys, r && r->key_colors);
        SetWindowTextW(keys, r && r->key_colors && !r->keys ? T(L"LED colors…") : T(L"Key colors…"));
        // (a number being typed stays while the list is brought up to date)
        const std::pair<std::string, unsigned> field_for { resizable ? r->zone : std::string(), resizable ? r->leds : 0 };
        if (field_for == leds_for)
            return;
        leds_for = field_for;
        if (resizable) {
            SendMessageW(spin, UDM_SETRANGE32, r->leds_min, r->leds_max ? r->leds_max : 1000);
            SendMessageW(spin, UDM_SETPOS32, 0, r->leds);
        } else {
            SetWindowTextW(leds, L"");
        }
    }

    HWND Child(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex_style = 0)
    {
        HWND h = CreateWindowExW(ex_style, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_module, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return h;
    }

    /// "LEDs:" as wide as its text in the window's font
    void MeasureLedsLabel()
    {
        HWND leds_label = GetDlgItem(hwnd, ID_LABEL_LEDS);
        wchar_t text[64] = {};
        GetWindowTextW(leds_label, text, int(std::size(text)));
        leds_label_w = window_parts::TextWidth(leds_label, font, text) + 1;
    }

    /// The box, the gap Windows draws after it, and the text, as the button measures them
    void MeasureRazerBox()
    {
        SIZE ideal {};
        razer_box_w = Button_GetIdealSize(GetDlgItem(hwnd, ID_RAZER_OPENRGB), &ideal) ? int(ideal.cx) : Scale(400);
    }

    /// Moved to a monitor with another scale: the font, the rows and what is measured in it, the
    /// list's columns (as wide as they were, at the new scale), the window where Windows puts it,
    /// laid out there
    void Rescale(UINT new_dpi, const RECT& suggested)
    {
        UINT old_dpi = dpi;
        dpi = new_dpi;
        font = window_parts::Refont(hwnd, font, dpi);
        field = window_parts::Measure(hwnd, font);
        MeasureLedsLabel();
        MeasureRazerBox();
        for (int i = 0; i < 6; i++)
            ListView_SetColumnWidth(list, i, MulDiv(ListView_GetColumnWidth(list, i), int(dpi), int(old_dpi)));
        SetWindowPos(hwnd, nullptr, suggested.left, suggested.top, suggested.right - suggested.left,
                     suggested.bottom - suggested.top, SWP_NOZORDER | SWP_NOACTIVATE);
        LayoutChildren();
    }

    void Create()
    {
        dpi = GetDpiForWindow(hwnd);
        NONCLIENTMETRICSW ncm = { sizeof(ncm) };
        SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
        font = lang::UiFont(ncm.lfMessageFont);

        Child(L"STATIC", IntroText(engine->GetStatus()).c_str(), 0, ID_INTRO);
        field = window_parts::Measure(hwnd, font);
        list = Child(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP, ID_LIST, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        // lang: the heads of a list's columns
        const wchar_t* headers[] = { T(L"Device"), T(L"Zone"), T(L"Switch"), T(L"LEDs"), T(L"Connection and type"), T(L"Notes") };
        int widths[] = { 210, 150, 90, 130, 190, 260 };
        for (int i = 0; i < 6; i++) {
            LVCOLUMNW col = {};
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.pszText = const_cast<wchar_t*>(headers[i]);
            col.cx = Scale(widths[i]);
            // (the Switch column as wide as its longest text in another language)
            if (i == 2 && lang::current.load())
                for (const wchar_t* text : Switches())
                    col.cx = std::max(col.cx, window_parts::TextWidth(hwnd, font, text) + Scale(14));
            ListView_InsertColumn(list, i, &col);
        }
        ListView_EnableGroupView(list, TRUE);
        for (int g = 0; g < lighting::GroupCount; g++) {
            LVGROUP lg = { sizeof(lg) };
            lg.mask = LVGF_HEADER | LVGF_GROUPID | LVGF_STATE;
            lg.pszHeader = const_cast<wchar_t*>(T(lighting::GroupName(lighting::Group(g))));
            lg.iGroupId = g + 1;
            lg.stateMask = LVGS_COLLAPSIBLE;
            lg.state = LVGS_COLLAPSIBLE;
            ListView_InsertGroup(list, -1, &lg);
        }
        Child(WC_BUTTONW, T(L"Switch on"), BS_PUSHBUTTON | WS_TABSTOP, ID_SWITCH); // lang: a button: the selected device or zone
        Child(WC_BUTTONW, T(L"Identify"), BS_PUSHBUTTON | WS_TABSTOP, ID_IDENTIFY); // lang: a button: lights it up, so you see which one it is
        Child(WC_BUTTONW, T(L"Use the group’s color"), BS_PUSHBUTTON | WS_TABSTOP, ID_OWN_COLOUR);
        Child(L"STATIC", T(L"LEDs:"), SS_CENTERIMAGE, ID_LABEL_LEDS); // lang: a number follows
        MeasureLedsLabel();
        leds = Child(WC_EDITW, L"", ES_NUMBER | WS_TABSTOP, ID_LEDS, WS_EX_CLIENTEDGE);
        spin = Child(UPDOWN_CLASSW, L"", UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_NOTHOUSANDS, ID_SPIN);
        SendMessageW(spin, UDM_SETBUDDY, reinterpret_cast<WPARAM>(leds), 0);
        Child(WC_BUTTONW, T(L"Set"), BS_PUSHBUTTON | WS_TABSTOP, ID_APPLY_LEDS); // lang: a button: sets the number of LEDs
        Child(WC_BUTTONW, T(L"Split…"), BS_PUSHBUTTON | WS_TABSTOP, ID_SPLIT); // lang: a button: divides a row of LEDs into parts
        Child(WC_BUTTONW, T(L"Key colors…"), BS_PUSHBUTTON | WS_TABSTOP, ID_KEY_COLORS);
        Child(WC_BUTTONW, T(L"Smart lights…"), BS_PUSHBUTTON | WS_TABSTOP, ID_SMART_LIGHTS);
        status = Child(L"STATIC", L"", SS_NOPREFIX, ID_STATUS);
        Child(WC_BUTTONW, T(L"Start OpenRGB"), BS_PUSHBUTTON | WS_TABSTOP, ID_START_OPENRGB);
        HWND razer_box = Child(WC_BUTTONW, T(L"Drive Razer devices directly (not through Synapse’s Chroma SDK)"),
                               BS_AUTOCHECKBOX | WS_TABSTOP, ID_RAZER_OPENRGB);
        Button_SetCheck(razer_box, engine->GetRazerViaOpenRGB() ? BST_CHECKED : BST_UNCHECKED);
        MeasureRazerBox();
        Child(WC_BUTTONW, T(L"Close them…"), BS_PUSHBUTTON | WS_TABSTOP, ID_CLOSE_PROGRAMS); // lang: a button: the other lighting programs
        Child(WC_BUTTONW, T(L"Rescan"), BS_PUSHBUTTON | WS_TABSTOP, ID_REFRESH); // lang: a button: look for devices again
        Child(WC_BUTTONW, T(L"Open diagnostics log"), BS_PUSHBUTTON | WS_TABSTOP, ID_OPEN_LOG);
        Child(WC_BUTTONW, T(L"Run the self-test"), BS_PUSHBUTTON | WS_TABSTOP, ID_SELFTEST);
        Child(WC_BUTTONW, T(L"Reconnect the screen"), BS_PUSHBUTTON | WS_TABSTOP, ID_RECONNECT_SCREEN);
        Child(WC_BUTTONW, T(L"Close"), BS_DEFPUSHBUTTON | WS_TABSTOP, ID_CLOSE);
        Fill();
    }

    void LayoutChildren()
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        // A status line that came or grew since the window was sized (a vendor program that holds
        // devices) gets its room: the window grows by what is missing, and is laid out at that size
        // (and the bottom row its width, where another language's buttons are wider)
        smart_low = SmartLow();
        int narrow = std::max(0, LeastClientWidth() - int(rc.right));
        if (int missing = std::max(0, NeededClientHeight(rc.right + narrow) - int(rc.bottom));
            (missing > 0 || narrow > 0) && !IsZoomed(hwnd) && !IsIconic(hwnd)) {
            window_parts::Grow(hwnd, narrow, missing);
            GetClientRect(hwnd, &rc);
            if (NeededClientHeight(rc.right) <= rc.bottom && LeastClientWidth() <= rc.right)
                return; // (done at the new size, from its WM_SIZE)
        }
        int w = rc.right, h = rc.bottom;
        int m = Scale(kMargin), gap = Scale(kGap), group_gap = Scale(kGroupGap);
        auto wide = [&](int id, int least) { return Widest(id, least); };
        intro_h = IntroHeight(w);
        MoveWindow(GetDlgItem(hwnd, ID_INTRO), m, m, w - 2 * m, intro_h, TRUE);
        int list_top = m + intro_h + gap;
        // The status lines get the room they need; the list what is left (at least a few rows)
        status_h = StatusHeight(w - 2 * m);
        // Every row under the list is one height: the zone row (its label, field and buttons, their
        // text on one line), the Razer option and "Close them" (when either is there) and the bottom
        // row of buttons
        int fh = RowHeight();
        int rows = OptionRow() ? 3 : 2;
        int fixed = fh * rows + gap * (rows + 1) + m;
        int list_h = std::max(Scale(100), h - list_top - fixed - status_h);
        MoveWindow(list, m, list_top, w - 2 * m, list_h, TRUE);
        int y = list_top + list_h + gap;
        // The selected zone's buttons, its LED count, and Split
        int x = m;
        int height = fh;
        auto place = [&](HWND child, int width, int after) {
            MoveWindow(child, x, y, width, height, TRUE);
            x += width + after;
        };
        place(GetDlgItem(hwnd, ID_SWITCH), SwitchWidth(), gap);
        place(GetDlgItem(hwnd, ID_IDENTIFY), wide(ID_IDENTIFY, Scale(80)), gap);
        place(GetDlgItem(hwnd, ID_OWN_COLOUR), wide(ID_OWN_COLOUR, Scale(150)), group_gap);
        // (a button is drawn a pixel inside its rectangle, an edit to its edge: one pixel more
        // beside the edit keeps what shows of the gaps equal)
        place(GetDlgItem(hwnd, ID_LABEL_LEDS), leds_label_w, gap + 1);
        MoveWindow(leds, x, y + field.drop, Scale(64), height - field.drop, TRUE);
        x += Scale(64) + gap + 1;
        SendMessageW(spin, UDM_SETBUDDY, reinterpret_cast<WPARAM>(leds), 0);
        place(GetDlgItem(hwnd, ID_APPLY_LEDS), wide(ID_APPLY_LEDS, Scale(50)), group_gap);
        place(GetDlgItem(hwnd, ID_SPLIT), wide(ID_SPLIT, Scale(80)), gap);
        place(GetDlgItem(hwnd, ID_KEY_COLORS), wide(ID_KEY_COLORS, Scale(100)), 0);
        // (at the right end, over Close: it is not about the row that is selected)
        int smart_w = wide(ID_SMART_LIGHTS, Scale(kCloseW));
        if (!smart_low)
            MoveWindow(GetDlgItem(hwnd, ID_SMART_LIGHTS), w - m - smart_w, y, smart_w, fh, TRUE);
        y += fh + gap;
        MoveWindow(status, m, y, w - 2 * m, status_h, TRUE);
        y += status_h + gap;
        // The Razer option and "Close them" on a line of their own; under it what repairs things, and Close
        if (OptionRow()) {
            MoveWindow(GetDlgItem(hwnd, ID_RAZER_OPENRGB), m, y, razer_box_w, fh, TRUE);
            MoveWindow(GetDlgItem(hwnd, ID_CLOSE_PROGRAMS), show_razer ? m + razer_box_w + group_gap : m, y,
                       wide(ID_CLOSE_PROGRAMS, Scale(kCloseProgramsW)), fh, TRUE);
            if (smart_low)
                MoveWindow(GetDlgItem(hwnd, ID_SMART_LIGHTS), w - m - smart_w, y, smart_w, fh, TRUE);
            y += fh + gap;
        }
        // (the buttons that are there, side by side)
        const bool shown[] = { true, show_openrgb, true, true, show_reconnect };
        x = m;
        for (size_t i = 0; i < std::size(kRepair); i++)
            if (shown[i])
                place(GetDlgItem(hwnd, kRepair[i]), RepairWidth(i), gap);
        int close_w = wide(ID_CLOSE, Scale(kCloseW));
        MoveWindow(GetDlgItem(hwnd, ID_CLOSE), w - m - close_w, y, close_w, fh, TRUE);
    }

    void OnCommand(int id, int code)
    {
        const Row* r = SelectedRow();
        switch (id) {
        case ID_SWITCH:
            if (r && r->supported) {
                bool on = !(r->device_on && r->zone_on);
                // A device that was off comes on with only the zone asked for: its others may be
                // stored as on from before it was switched off
                if (on && !r->device_on)
                    for (const Row& other : rows)
                        if (other.device == r->device && other.zone != r->zone && other.zone_on)
                            engine->SetZoneOn(other.zone, false);
                engine->SetZoneOn(r->zone, on);
                SetTimer(hwnd, 1, 1200, nullptr);
            }
            break;
        case ID_OWN_COLOUR:
            if (r) {
                engine->SetZoneLook(r->zone, std::nullopt);
                SetTimer(hwnd, 1, 1200, nullptr);
            }
            break;
        case ID_APPLY_LEDS:
            if (r && r->resizable) {
                BOOL ok = FALSE;
                UINT n = GetDlgItemInt(hwnd, ID_LEDS, &ok, FALSE);
                if (ok)
                    engine->ResizeZone(r->zone, n);
                SetTimer(hwnd, 1, 1500, nullptr);
            }
            break;
        case ID_SPLIT:
            if (r && r->can_split)
                split_dialog::Show(hwnd, *engine, r->split_key, r->split_name, r->split_leds, r->group);
            break;
        case ID_KEY_COLORS:
            if (r && r->key_colors)
                key_colors_window::Show(*engine, r->zone);
            break;
        case ID_RAZER_OPENRGB:
            engine->SetRazerViaOpenRGB(Button_GetCheck(GetDlgItem(hwnd, ID_RAZER_OPENRGB)) == BST_CHECKED);
            SetTimer(hwnd, 1, 2500, nullptr);
            break;
        case ID_IDENTIFY:
            if (r && r->can_identify)
                engine->Identify(r->zone);
            break;
        case ID_REFRESH:
            engine->RescanDevices();
            SetTimer(hwnd, 1, 1500, nullptr);
            break;
        case ID_START_OPENRGB:
            engine->StartOpenRGB();
            SetTimer(hwnd, 1, 6000, nullptr);
            break;
        case ID_CLOSE_PROGRAMS:
            AskClosePrograms(hwnd, *engine);
            SetTimer(hwnd, 1, 1500, nullptr);
            break;
        case ID_RECONNECT_SCREEN:
            engine->ReconnectScreen();
            SetTimer(hwnd, 1, 8000, nullptr);
            break;
        case ID_SMART_LIGHTS:
            smart_lights_window::Show(*engine);
            break;
        case ID_OPEN_LOG:
        case ID_SELFTEST:
            // The tray program's own commands (the self-test's report opens when it is done)
            if (HWND main = FindWindowW(app_ids::window_class, nullptr))
                PostMessageW(main, WM_COMMAND, id == ID_OPEN_LOG ? CMD_OPEN_LOG : CMD_SELFTEST, 0);
            break;
        case ID_CLOSE:
        case IDCANCEL:
            DestroyWindow(hwnd);
            break;
        }
    }
};

static Window* instance = nullptr;

bool AskClosePrograms(HWND owner, lighting::Engine& engine, size_t program)
{
    // One confirmation at a time (the flyout's notice and this window's button both ask)
    static bool asking = false;
    if (asking)
        return false;
    auto st = engine.GetStatus();
    if (st.closing)
        return false; // (the status says so)
    // What its notices name: every program shown that "Close them" closes, or the one notice's
    std::set<size_t> programs;
    for (const auto& c : st.conflicts)
        if (c.closable && (program == SIZE_MAX || c.program == program))
            programs.insert(c.program);
    // What runs now, not what ran when the button was shown
    auto plan = close_programs::Make(programs);
    if (plan.items.empty())
        return engine.ClosePrograms(std::move(plan)); // (says that nothing was left, and looks again)
    std::wstring instruction = lang::Fill(T(L"Close %1?"), { plan.Programs() }); // lang: a question; %1: programs: "a and b"
    std::wstring content = close_programs::ConfirmText(plan);
    TASKDIALOG_BUTTON buttons[] = { { IDOK, T(L"Close them") }, { IDCANCEL, T(L"Cancel") } };
    TASKDIALOGCONFIG cfg = { sizeof(cfg) };
    // (over Lighting setup when it is open, whoever asked)
    cfg.hwndParent = owner ? owner : instance ? instance->hwnd : nullptr;
    cfg.hInstance = g_module;
    cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    cfg.pszWindowTitle = T(L"Lightswitch — Close other lighting programs");
    cfg.pszMainIcon = plan.NeedsAdmin() ? TD_SHIELD_ICON : nullptr;
    cfg.pszMainInstruction = instruction.c_str();
    cfg.pszContent = content.c_str();
    cfg.pButtons = buttons;
    cfg.cButtons = UINT(std::size(buttons));
    cfg.nDefaultButton = IDCANCEL;
    int button = IDCANCEL;
    if (dark_window::Now()) {
        // (a task dialog is white whatever the theme; the program's own window says the same)
        info_window::Page page;
        page.heading = instruction;
        page.text = content;
        page.buttons = { { IDOK, buttons[0].pszButtonText }, { IDCANCEL, buttons[1].pszButtonText } };
        page.enter = page.closes = IDCANCEL;
        page.icon = page.shield = plan.NeedsAdmin();
        info_window::Window window;
        if (window.Create(cfg.pszWindowTitle, 420, cfg.hwndParent)) {
            window.on_press = [&button](int id) {
                button = id;
                return true;
            };
            window.Set(page);
            asking = true;
            window.Run();
            asking = false;
        }
    } else {
        asking = true;
        modal::Scope dialog_loop;
        if (FAILED(TaskDialogIndirect(&cfg, &button, nullptr, nullptr)))
            button = IDCANCEL;
        asking = false;
    }
    if (button != IDOK)
        return false;
    return engine.ClosePrograms(std::move(plan));
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    Window* w = instance;
    switch (msg) {
    case WM_CREATE:
        w->hwnd = hwnd;
        dark_window::Follow(hwnd);
        w->Create();
        w->LayoutChildren();
        return 0;
    case WM_SIZE:
        if (w)
            w->LayoutChildren();
        return 0;
    case WM_DPICHANGED:
        if (w)
            w->Rescale(HIWORD(wParam), *reinterpret_cast<const RECT*>(lParam));
        return 0;
    case DM_GETDEFID: // (Enter, see TakesDialogKeys)
        return MAKELRESULT(ID_CLOSE, DC_HASDEFID);
    case WM_GETMINMAXINFO:
        {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            UINT dpi = GetDpiForWindow(hwnd);
            // Tall enough for a few rows of the list and every status line
            int client_h = w && w->status ? w->MinClientHeight() : 0;
            RECT frame = { 0, 0, w && w->status ? w->LeastClientWidth() : Window::MinClientWidth(dpi), client_h };
            AdjustWindowRectExForDpi(&frame, DWORD(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE,
                                     DWORD(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)), dpi);
            // (540 is more than a small or highly scaled display has room for: there the list shrinks
            // to what the window needs)
            LONG comfortable = window_parts::LeastSize(hwnd, { 0, MulDiv(540, dpi, 96) }).y;
            mmi->ptMinTrackSize = { frame.right - frame.left, std::max(frame.bottom - frame.top, comfortable) };
        }
        return 0;
    case WM_COMMAND:
        if (w)
            w->OnCommand(LOWORD(wParam), HIWORD(wParam));
        return 0;
    case WM_NOTIFY:
        {
            auto* hdr = reinterpret_cast<NMHDR*>(lParam);
            if (w && hdr->idFrom == ID_LIST && hdr->code == LVN_ITEMCHANGED && !w->filling)
                w->UpdateControls();
            if (hdr->idFrom == ID_LIST && hdr->code == LVN_GETEMPTYMARKUP) {
                window_parts::EmptyListText(lParam, T(L"No lighting devices found so far"));
                return TRUE;
            }
        }
        return 0;
    case WM_TIMER:
        KillTimer(hwnd, wParam);
        if (w)
            w->Fill();
        return 0;
    case WM_CTLCOLORSTATIC:
        break;
    case WM_DESTROY:
        if (w) {
            DeleteObject(w->font);
            delete w;
            instance = nullptr;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void Show(lighting::Engine& engine, unsigned seen)
{
    if (instance) {
        ShowWindow(instance->hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(instance->hwnd);
        instance->Fill();
        return;
    }
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = WndProc;
        wc.hInstance = g_module;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.hIcon = LoadIcon(g_module, MAKEINTRESOURCE(ICO_PROGRAM));
        wc.lpszClassName = class_name;
        RegisterClassExW(&wc);
        registered = true;
    }
    instance = new Window;
    instance->engine = &engine;
    instance->screen_seen = (seen & availability::Screen) != 0;
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    UINT dpi = 96, dummy;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dummy);
    int w = MulDiv(1000, dpi, 96), h = MulDiv(620, dpi, 96);
    // No larger than the work area, and its title bar on it (a small or high-scale display)
    w = std::min(w, int(mi.rcWork.right - mi.rcWork.left)), h = std::min(h, int(mi.rcWork.bottom - mi.rcWork.top));
    int x = std::max(int(mi.rcWork.left + mi.rcWork.right - w) / 2, int(mi.rcWork.left));
    int y = std::max(int(mi.rcWork.top + mi.rcWork.bottom - h) / 2, int(mi.rcWork.top));
    HWND hwnd = CreateWindowExW(0, class_name, T(L"Lightswitch — Lighting setup"), WS_OVERLAPPEDWINDOW, x, y, w, h,
                                nullptr, nullptr, g_module, nullptr);
    if (!hwnd) {
        delete instance;
        instance = nullptr;
        return;
    }
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);
}

void SelectZone(const std::string& zone_key, bool split)
{
    if (!instance)
        return;
    auto& w = *instance;
    for (size_t i = 0; i < w.rows.size(); i++) {
        if (w.rows[i].zone != zone_key)
            continue;
        ListView_SetItemState(w.list, int(i), LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(w.list, int(i), FALSE);
        w.UpdateControls();
        if (split && w.rows[i].can_split)
            PostMessageW(w.hwnd, WM_COMMAND, ID_SPLIT, 0);
        else if (w.rows[i].resizable)
            SetFocus(w.leds);
        return;
    }
}

void Refresh()
{
    if (!instance)
        return;
    if (!(instance->engine->GetStatus().devices == instance->shown))
        instance->Fill();
    else
        instance->UpdateStatus();
}

/// The kinds of files a dialog offers: pictures (`patterns`), or all
static std::wstring PictureFilter(const std::wstring& patterns)
{
    // lang: a kind of files in a file dialog; %1: "*.png;*.jpg"
    return lang::Fill(T(L"Pictures (%1)"), { patterns }) + L'\0' + patterns + L'\0' + T(L"All files") + L'\0' + L"*.*" + L'\0';
}

bool PickScreenPicture(HWND owner, lighting::Engine& engine)
{
    auto scr = engine.GetScreen();
    wchar_t file[1024] = {};
    wcsncpy_s(file, scr.picture.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = owner;
    const std::wstring filter = PictureFilter(L"*.gif;*.png;*.jpg;*.jpeg;*.bmp;*.webp");
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile = file;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = T(L"Picture or GIF for the Universal Screen");
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn))
        return false;
    // Read again: the Stats page window or the flyout may have changed the screen meanwhile
    scr = engine.GetScreen();
    scr.picture = file;
    scr.mode = screen::Mode::Picture;
    engine.SetScreen(scr);
    return true;
}

bool PickScreenBackground(HWND owner, lighting::Engine& engine)
{
    auto scr = engine.GetScreen();
    wchar_t file[1024] = {};
    wcsncpy_s(file, scr.background.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = owner;
    const std::wstring filter = PictureFilter(L"*.png;*.jpg;*.jpeg;*.bmp;*.webp;*.gif");
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile = file;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = T(L"Background picture for the stats page (Cancel keeps the current one)");
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    std::wstring path = scr.background;
    if (GetOpenFileNameW(&ofn))
        path = file;
    if (modal::QuitRequested())
        return false; // the dialog was closed for a quit: no picker after it
    if (path.empty())
        return false;
    screen::Crop crop = path == scr.background ? scr.background_crop : screen::Crop {};
    bool horizontal = scr.rotation == screen::Rotation::Right || scr.rotation == screen::Rotation::Left;
    auto result = screen_background::Pick(owner, path, horizontal, crop);
    // Read again: the Stats page window or the flyout may have changed the screen meanwhile
    scr = engine.GetScreen();
    if (result == screen_background::Result::Chosen) {
        scr.background = path;
        scr.background_crop = crop;
        scr.mode = screen::Mode::Stats;
    } else if (result == screen_background::Result::Removed) {
        scr.background.clear();
        scr.background_crop = {};
    } else {
        return false;
    }
    engine.SetScreen(scr);
    return true;
}

void Close()
{
    if (stats_options::instance && stats_options::instance->hwnd)
        DestroyWindow(stats_options::instance->hwnd);
    if (split_dialog::instance && split_dialog::instance->hwnd)
        DestroyWindow(split_dialog::instance->hwnd);
    if (instance && instance->hwnd)
        DestroyWindow(instance->hwnd);
}

bool TakesDialogKeys(HWND window)
{
    wchar_t name[64] = {};
    if (!GetClassNameW(window, name, int(std::size(name))))
        return false;
    return wcscmp(name, class_name) == 0 || wcscmp(name, stats_options::class_name) == 0
           || wcscmp(name, split_dialog::class_name) == 0;
}

} // namespace lighting_setup
