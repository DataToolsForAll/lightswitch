#include "Modal.hpp"
#include "LightingSetup.hpp"

#include "ResourceIds.h"
#include "ScreenBackground.hpp"

#include "Theme.hpp"
#include "WinBuild.h"

#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <string>
#include <vector>

namespace lighting_setup {

static const wchar_t class_name[] = L"LightswitchLightingSetup";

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
    ID_START_OPENRGB,
    ID_CLOSE,
    ID_STATUS,
    ID_INTRO,
    ID_LABEL_LEDS,
    ID_RAZER_OPENRGB,
    ID_LABEL_SCREEN,
    ID_SCREEN_MODE,
    ID_SCREEN_BROWSE,
    ID_SCREEN_ROTATION,
    ID_SCREEN_PATH,
    ID_SCREEN_BACKGROUND,
    ID_SCREEN_STATS,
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
        font = CreateFontIndirectW(&ncm.lfMessageFont);
        Child(L"STATIC",
              L"What the Universal Screen’s stats page shows, in this order (left to right when the screen is "
              L"horizontal, top to bottom when it is vertical). Tick a part to show it. Changes show at once.",
              0, ID_INTRO);
        list = Child(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOCOLUMNHEADER | WS_TABSTOP,
                     ID_TILES, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW col = {};
        col.mask = LVCF_WIDTH;
        col.cx = Scale(200);
        ListView_InsertColumn(list, 0, &col);
        Child(WC_BUTTONW, L"Move up", BS_PUSHBUTTON | WS_TABSTOP, ID_UP);
        Child(WC_BUTTONW, L"Move down", BS_PUSHBUTTON | WS_TABSTOP, ID_DOWN);
        Child(L"STATIC", L"Temperatures:", SS_CENTERIMAGE, ID_LABEL_TEMP);
        HWND temp = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP, ID_TEMP);
        ComboBox_AddString(temp, L"Celsius (°C)");
        ComboBox_AddString(temp, L"Fahrenheit (°F)");
        Child(L"STATIC", L"Clock:", SS_CENTERIMAGE, ID_LABEL_CLOCK);
        HWND clock = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP, ID_CLOCK);
        ComboBox_AddString(clock, L"As Windows shows the time");
        ComboBox_AddString(clock, L"12-hour (3:45 PM)");
        ComboBox_AddString(clock, L"24-hour (15:45)");
        Child(L"STATIC", L"Colours:", SS_CENTERIMAGE, ID_LABEL_COLOUR);
        HWND colour = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP, ID_COLOUR_MODE);
        ComboBox_AddString(colour, L"Each part its own colour");
        ComboBox_AddString(colour, L"One colour for all");
        Child(WC_BUTTONW, L"Choose…", BS_PUSHBUTTON | WS_TABSTOP, ID_COLOUR_PICK);
        Child(L"STATIC", L"", 0, ID_SWATCH, WS_EX_CLIENTEDGE);
        Child(WC_BUTTONW, L"Default", BS_PUSHBUTTON | WS_TABSTOP, ID_DEFAULT);
        Child(WC_BUTTONW, L"Close", BS_DEFPUSHBUTTON | WS_TABSTOP, ID_DONE);
        Load();
    }

    void Layout()
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right, m = Scale(12), row = Scale(26), gap = Scale(8);
        MoveWindow(GetDlgItem(hwnd, ID_INTRO), m, m, w - 2 * m, Scale(50), TRUE);
        int y = m + Scale(56);
        int list_w = w - 2 * m - Scale(108), list_h = Scale(116);
        MoveWindow(list, m, y, list_w, list_h, TRUE);
        ListView_SetColumnWidth(list, 0, list_w - Scale(8));
        MoveWindow(GetDlgItem(hwnd, ID_UP), w - m - Scale(100), y, Scale(100), row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_DOWN), w - m - Scale(100), y + row + gap, Scale(100), row, TRUE);
        y += list_h + gap * 2;
        int label_w = Scale(96), field_x = m + label_w + gap, field_w = w - field_x - m;
        MoveWindow(GetDlgItem(hwnd, ID_LABEL_TEMP), m, y, label_w, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_TEMP), field_x, y, field_w, Scale(200), TRUE);
        y += row + gap;
        MoveWindow(GetDlgItem(hwnd, ID_LABEL_CLOCK), m, y, label_w, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_CLOCK), field_x, y, field_w, Scale(200), TRUE);
        y += row + gap;
        MoveWindow(GetDlgItem(hwnd, ID_LABEL_COLOUR), m, y, label_w, row, TRUE);
        int combo_w = field_w - Scale(80) - Scale(30) - 2 * gap;
        MoveWindow(GetDlgItem(hwnd, ID_COLOUR_MODE), field_x, y, combo_w, Scale(200), TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_SWATCH), field_x + combo_w + gap, y + Scale(2), Scale(30), row - Scale(4), TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_COLOUR_PICK), w - m - Scale(80), y, Scale(80), row, TRUE);
        y += row + gap * 2;
        MoveWindow(GetDlgItem(hwnd, ID_DONE), w - m - Scale(90), y, Scale(90), row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_DEFAULT), w - m - Scale(188), y, Scale(90), row, TRUE);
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
                    if (!Current().accent) // cancelled: stay with each part's own colour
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
        w->Create();
        w->Layout();
        return 0;
    case WM_SIZE:
        if (w)
            w->Layout();
        return 0;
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
    UINT dpi = GetDpiForWindow(owner);
    RECT orc;
    GetWindowRect(owner, &orc);
    int w = MulDiv(440, dpi, 96), h = MulDiv(400, dpi, 96);
    HWND hwnd = CreateWindowExW(0, class_name, L"Lightswitch — Stats page", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                                orc.left + MulDiv(60, dpi, 96), orc.top + MulDiv(60, dpi, 96), w, h, owner, nullptr, g_module, nullptr);
    if (!hwnd) {
        delete instance;
        instance = nullptr;
        return;
    }
    BOOL dark = theme::IsSystemDark();
    DWORD dark_attribute = winbuild::Current() >= winbuild::Win10_2004 ? 20 : 19;
    DwmSetWindowAttribute(hwnd, dark_attribute, &dark, sizeof(dark));
    ShowWindow(hwnd, SW_SHOWNORMAL);
}

} // namespace stats_options

/// One line of the list: a zone of a device
struct Row
{
    std::string device, zone; ///< keys
    bool device_on = false, zone_on = false, supported = true, can_identify = false, resizable = false, own_look = false;
    unsigned leds = 0, leds_min = 0, leds_max = 0;
};

struct Window
{
    HWND hwnd = nullptr;
    lighting::Engine* engine = nullptr;
    HWND list = nullptr, leds = nullptr, spin = nullptr, status = nullptr;
    HWND screen_mode = nullptr, screen_rotation = nullptr, screen_path = nullptr;
    HFONT font = nullptr;
    std::vector<Row> rows;
    std::vector<lighting::DeviceView> shown; ///< what the list was filled from
    UINT dpi = 96;

    int Scale(int v) const { return MulDiv(v, dpi, 96); }
    int Selected() const { return ListView_GetNextItem(list, -1, LVNI_SELECTED); }
    const Row* SelectedRow() const
    {
        int i = Selected();
        return i >= 0 && i < int(rows.size()) ? &rows[i] : nullptr;
    }

    void Fill()
    {
        std::string sel_zone = SelectedRow() ? SelectedRow()->zone : std::string();
        auto st = engine->GetStatus();
        shown = st.devices;
        rows.clear();
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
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
                std::wstring device = d.name;
                std::wstring zone = z.name;
                std::wstring on = !d.supported ? L"Not supported"
                    : !d.on                    ? L"Off"
                    : !z.on                    ? L"Off (zone)"
                    : z.driven                 ? L"On"
                                               : L"On (lighting off)";
                std::wstring leds_text = z.backlight ? L"backlight" : z.leds ? std::to_wstring(z.leds) : L"—";
                if (!z.layout.empty() && !z.backlight)
                    leds_text += L" (" + z.layout + L")";
                std::wstring kind = std::wstring(lighting::BackendName(d.backend)) + L": " + d.kind
                    + (d.direct ? L"" : L", built-in modes only");
                std::wstring state = d.state;
                if (!d.vendor_app.empty())
                    state += (state.empty() ? L"" : L"; ") + d.vendor_app + L" is running";
                if (!d.note.empty())
                    state += (state.empty() ? L"" : L"; ") + d.note;
                LVITEMW item = {};
                item.mask = LVIF_TEXT | LVIF_GROUPID;
                item.iItem = index;
                item.iGroupId = int(z.group) + 1;
                item.pszText = device.data();
                ListView_InsertItem(list, &item);
                ListView_SetItemText(list, index, 1, zone.data());
                ListView_SetItemText(list, index, 2, on.data());
                ListView_SetItemText(list, index, 3, leds_text.data());
                ListView_SetItemText(list, index, 4, kind.data());
                ListView_SetItemText(list, index, 5, state.data());
                if (z.key == sel_zone)
                    ListView_SetItemState(list, index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                rows.push_back(r);
                index++;
            }
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        UpdateStatus();
        UpdateControls();
    }

    void UpdateStatus()
    {
        auto st = engine->GetStatus();
        std::wstring text = std::wstring(L"Lighting control: ") + (st.master ? L"on" : L"off (nothing is driven)")
            + L"\r\nOpenRGB: " + st.openrgb_status
            + (st.openrgb_ours ? L" (started by Lightswitch, stopped when it quits)" : L"") + L"\r\nRazer: " + st.razer_status
            + L"\r\nLian Li: " + st.lianli_status;
        if (!st.screen_status.empty())
            text += L"\r\nUniversal Screen LCD: " + st.screen_status;
        for (const auto& c : st.conflicts)
            text += L"\r\n" + c.app + L" is running: " + c.advice;
        SetWindowTextW(status, text.c_str());
        auto scr = engine->GetScreen();
        std::wstring shown_path = scr.picture.empty() ? L"(no picture chosen)" : scr.picture;
        SetWindowTextW(screen_path, shown_path.c_str());
        EnableWindow(GetDlgItem(hwnd, ID_SCREEN_BROWSE), scr.mode != screen::Mode::Stats);
        HWND start = GetDlgItem(hwnd, ID_START_OPENRGB);
        SetWindowTextW(start, st.openrgb_service || st.openrgb_ours ? L"Restart OpenRGB" : L"Start OpenRGB");
        EnableWindow(start, st.openrgb_installed && (st.openrgb_service || st.openrgb_ours || !st.openrgb_connected));
    }

    void UpdateControls()
    {
        const Row* r = SelectedRow();
        HWND sw = GetDlgItem(hwnd, ID_SWITCH);
        EnableWindow(sw, r && r->supported);
        SetWindowTextW(sw, r && r->device_on && r->zone_on ? L"Switch off" : L"Switch on");
        EnableWindow(GetDlgItem(hwnd, ID_IDENTIFY), r && r->can_identify);
        EnableWindow(GetDlgItem(hwnd, ID_OWN_COLOUR), r && r->own_look);
        bool resizable = r && r->resizable;
        EnableWindow(leds, resizable);
        EnableWindow(spin, resizable);
        EnableWindow(GetDlgItem(hwnd, ID_APPLY_LEDS), resizable);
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

    void Create()
    {
        dpi = GetDpiForWindow(hwnd);
        NONCLIENTMETRICSW ncm = { sizeof(ncm) };
        SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
        font = CreateFontIndirectW(&ncm.lfMessageFont);

        Child(L"STATIC",
              L"Every lighting device and zone found, grouped by what it is. Nothing is written to a device until it is "
              L"switched on, here or on the flyout's Lighting page. “Identify” flashes a switched-on device; an "
              L"addressable header needs the number of LEDs on it (most fans: 12 each). The self-test in the menu writes a "
              L"report to attach when a device is missing or behaves oddly.",
              0, ID_INTRO);
        list = Child(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP, ID_LIST, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        const wchar_t* headers[] = { L"Device", L"Zone", L"Switch", L"LEDs", L"Connection and type", L"Notes" };
        int widths[] = { 210, 150, 90, 110, 190, 260 };
        for (int i = 0; i < 6; i++) {
            LVCOLUMNW col = {};
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.pszText = const_cast<wchar_t*>(headers[i]);
            col.cx = Scale(widths[i]);
            ListView_InsertColumn(list, i, &col);
        }
        ListView_EnableGroupView(list, TRUE);
        for (int g = 0; g < lighting::GroupCount; g++) {
            LVGROUP lg = { sizeof(lg) };
            lg.mask = LVGF_HEADER | LVGF_GROUPID | LVGF_STATE;
            lg.pszHeader = const_cast<wchar_t*>(lighting::GroupName(lighting::Group(g)));
            lg.iGroupId = g + 1;
            lg.stateMask = LVGS_COLLAPSIBLE;
            lg.state = LVGS_COLLAPSIBLE;
            ListView_InsertGroup(list, -1, &lg);
        }
        Child(WC_BUTTONW, L"Switch on", BS_PUSHBUTTON | WS_TABSTOP, ID_SWITCH);
        Child(WC_BUTTONW, L"Identify", BS_PUSHBUTTON | WS_TABSTOP, ID_IDENTIFY);
        Child(WC_BUTTONW, L"Use the group’s colour", BS_PUSHBUTTON | WS_TABSTOP, ID_OWN_COLOUR);
        Child(L"STATIC", L"LEDs:", SS_CENTERIMAGE, ID_LABEL_LEDS);
        leds = Child(WC_EDITW, L"", ES_NUMBER | WS_TABSTOP, ID_LEDS, WS_EX_CLIENTEDGE);
        spin = Child(UPDOWN_CLASSW, L"", UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_NOTHOUSANDS, ID_SPIN);
        SendMessageW(spin, UDM_SETBUDDY, reinterpret_cast<WPARAM>(leds), 0);
        Child(WC_BUTTONW, L"Set", BS_PUSHBUTTON | WS_TABSTOP, ID_APPLY_LEDS);
        status = Child(L"STATIC", L"", 0, ID_STATUS);
        Child(WC_BUTTONW, L"Start OpenRGB", BS_PUSHBUTTON | WS_TABSTOP, ID_START_OPENRGB);
        HWND razer_box = Child(WC_BUTTONW, L"Drive Razer devices directly (not through Synapse's Chroma SDK)",
                               BS_AUTOCHECKBOX | WS_TABSTOP, ID_RAZER_OPENRGB);
        Button_SetCheck(razer_box, engine->GetRazerViaOpenRGB() ? BST_CHECKED : BST_UNCHECKED);
        auto scr = engine->GetScreen();
        Child(L"STATIC", L"Screen:", SS_CENTERIMAGE, ID_LABEL_SCREEN);
        screen_mode = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_SCREEN_MODE);
        for (int m = 0; m <= int(screen::Mode::Stats); m++)
            ComboBox_AddString(screen_mode, screen::ModeName(screen::Mode(m)));
        ComboBox_SetCurSel(screen_mode, int(scr.mode));
        Child(WC_BUTTONW, L"Picture…", BS_PUSHBUTTON | WS_TABSTOP, ID_SCREEN_BROWSE);
        screen_rotation = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_SCREEN_ROTATION);
        for (int r = 0; r <= int(screen::Rotation::UpsideDown); r++)
            ComboBox_AddString(screen_rotation, screen::RotationName(screen::Rotation(r)));
        ComboBox_SetCurSel(screen_rotation, int(scr.rotation));
        screen_path = Child(L"STATIC", L"", SS_CENTERIMAGE | SS_PATHELLIPSIS, ID_SCREEN_PATH);
        Child(WC_BUTTONW, L"Background…", BS_PUSHBUTTON | WS_TABSTOP, ID_SCREEN_BACKGROUND);
        Child(WC_BUTTONW, L"Stats page…", BS_PUSHBUTTON | WS_TABSTOP, ID_SCREEN_STATS);
        Child(WC_BUTTONW, L"Rescan", BS_PUSHBUTTON | WS_TABSTOP, ID_REFRESH);
        Child(WC_BUTTONW, L"Close", BS_DEFPUSHBUTTON | WS_TABSTOP, ID_CLOSE);
        Fill();
    }

    void LayoutChildren()
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right, h = rc.bottom;
        int m = Scale(12), row = Scale(26), gap = Scale(8);
        MoveWindow(GetDlgItem(hwnd, ID_INTRO), m, m, w - 2 * m, Scale(52), TRUE);
        int list_top = m + Scale(56);
        int status_h = Scale(92);
        int bottom_area = row * 3 + status_h + gap * 5;
        MoveWindow(list, m, list_top, w - 2 * m, h - list_top - bottom_area, TRUE);
        int y = h - bottom_area + gap;
        int x = m;
        MoveWindow(GetDlgItem(hwnd, ID_SWITCH), x, y, Scale(100), row, TRUE);
        x += Scale(108);
        MoveWindow(GetDlgItem(hwnd, ID_IDENTIFY), x, y, Scale(80), row, TRUE);
        x += Scale(88);
        MoveWindow(GetDlgItem(hwnd, ID_OWN_COLOUR), x, y, Scale(150), row, TRUE);
        x += Scale(162);
        MoveWindow(GetDlgItem(hwnd, ID_LABEL_LEDS), x, y, Scale(38), row, TRUE);
        x += Scale(40);
        MoveWindow(leds, x, y, Scale(64), row, TRUE);
        SendMessageW(spin, UDM_SETBUDDY, reinterpret_cast<WPARAM>(leds), 0);
        x += Scale(70);
        MoveWindow(GetDlgItem(hwnd, ID_APPLY_LEDS), x, y, Scale(50), row, TRUE);
        y += row + gap;
        // Screen row: label, content combo, picture button, rotation combo, background, file name
        x = m;
        MoveWindow(GetDlgItem(hwnd, ID_LABEL_SCREEN), x, y, Scale(46), row, TRUE);
        x += Scale(48);
        MoveWindow(screen_mode, x, y, Scale(170), Scale(200), TRUE);
        x += Scale(178);
        MoveWindow(GetDlgItem(hwnd, ID_SCREEN_BROWSE), x, y, Scale(80), row, TRUE);
        x += Scale(88);
        MoveWindow(screen_rotation, x, y, Scale(180), Scale(200), TRUE);
        x += Scale(188);
        MoveWindow(GetDlgItem(hwnd, ID_SCREEN_BACKGROUND), x, y, Scale(100), row, TRUE);
        x += Scale(108);
        MoveWindow(GetDlgItem(hwnd, ID_SCREEN_STATS), x, y, Scale(100), row, TRUE);
        x += Scale(108);
        MoveWindow(screen_path, x, y, std::max(Scale(40), w - m - x), row, TRUE);
        y += row + gap;
        MoveWindow(status, m, y, w - 2 * m, status_h, TRUE);
        y += status_h + gap;
        int bw = Scale(110);
        MoveWindow(GetDlgItem(hwnd, ID_CLOSE), w - m - bw, y, bw, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_REFRESH), w - m - 2 * bw - gap, y, bw, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_START_OPENRGB), m, y, Scale(130), row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_RAZER_OPENRGB), m + Scale(140), y, w - 2 * m - 2 * bw - gap - Scale(150), row, TRUE);
    }

    void OnCommand(int id, int code)
    {
        const Row* r = SelectedRow();
        switch (id) {
        case ID_SWITCH:
            if (r && r->supported) {
                bool on = !(r->device_on && r->zone_on);
                if (on && !r->device_on)
                    engine->SetDeviceOn(r->device, true);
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
        case ID_RAZER_OPENRGB:
            engine->SetRazerViaOpenRGB(Button_GetCheck(GetDlgItem(hwnd, ID_RAZER_OPENRGB)) == BST_CHECKED);
            SetTimer(hwnd, 1, 2500, nullptr);
            break;
        case ID_SCREEN_MODE:
            if (code == CBN_SELCHANGE) {
                auto scr = engine->GetScreen();
                int choice = ComboBox_GetCurSel(screen_mode);
                if (choice >= 0 && choice <= int(screen::Mode::Stats)) {
                    scr.mode = screen::Mode(choice);
                    if (scr.mode == screen::Mode::Picture && scr.picture.empty())
                        PickScreenPicture(hwnd, *engine);
                    else
                        engine->SetScreen(scr);
                    SetTimer(hwnd, 1, 1500, nullptr);
                }
            }
            break;
        case ID_SCREEN_ROTATION:
            if (code == CBN_SELCHANGE) {
                auto scr = engine->GetScreen();
                int choice = ComboBox_GetCurSel(screen_rotation);
                if (choice >= 0 && choice <= int(screen::Rotation::UpsideDown)) {
                    scr.rotation = screen::Rotation(choice);
                    engine->SetScreen(scr);
                    SetTimer(hwnd, 1, 1500, nullptr);
                }
            }
            break;
        case ID_SCREEN_BACKGROUND:
            if (PickScreenBackground(hwnd, *engine)) {
                ComboBox_SetCurSel(screen_mode, int(engine->GetScreen().mode));
                SetTimer(hwnd, 1, 1500, nullptr);
            }
            break;
        case ID_SCREEN_STATS:
            stats_options::Show(hwnd, *engine);
            break;
        case ID_SCREEN_BROWSE:
            if (PickScreenPicture(hwnd, *engine)) {
                ComboBox_SetCurSel(screen_mode, int(engine->GetScreen().mode));
                SetTimer(hwnd, 1, 1500, nullptr);
            }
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
        case ID_CLOSE:
        case IDCANCEL:
            DestroyWindow(hwnd);
            break;
        }
    }
};

static Window* instance = nullptr;

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    Window* w = instance;
    switch (msg) {
    case WM_CREATE:
        w->hwnd = hwnd;
        w->Create();
        w->LayoutChildren();
        return 0;
    case WM_SIZE:
        if (w)
            w->LayoutChildren();
        return 0;
    case WM_GETMINMAXINFO:
        {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            UINT dpi = GetDpiForWindow(hwnd);
            mmi->ptMinTrackSize = { MulDiv(760, dpi, 96), MulDiv(540, dpi, 96) };
        }
        return 0;
    case WM_COMMAND:
        if (w)
            w->OnCommand(LOWORD(wParam), HIWORD(wParam));
        return 0;
    case WM_NOTIFY:
        {
            auto* hdr = reinterpret_cast<NMHDR*>(lParam);
            if (w && hdr->idFrom == ID_LIST && hdr->code == LVN_ITEMCHANGED)
                w->UpdateControls();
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

void Show(lighting::Engine& engine)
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
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    UINT dpi = 96, dummy;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dummy);
    int w = MulDiv(840, dpi, 96), h = MulDiv(620, dpi, 96);
    int x = (mi.rcWork.left + mi.rcWork.right - w) / 2, y = (mi.rcWork.top + mi.rcWork.bottom - h) / 2;
    HWND hwnd = CreateWindowExW(0, class_name, L"Lightswitch — Lighting setup", WS_OVERLAPPEDWINDOW, x, y, w, h,
                                nullptr, nullptr, g_module, nullptr);
    if (!hwnd) {
        delete instance;
        instance = nullptr;
        return;
    }
    BOOL dark = theme::IsSystemDark();
    // DWMWA_USE_IMMERSIVE_DARK_MODE is 20 from Windows 10 20H1 (build 19041), 19 before
    DWORD dark_attribute = winbuild::Current() >= winbuild::Win10_2004 ? 20 : 19;
    DwmSetWindowAttribute(hwnd, dark_attribute, &dark, sizeof(dark));
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);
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

bool PickScreenPicture(HWND owner, lighting::Engine& engine)
{
    auto scr = engine.GetScreen();
    wchar_t file[1024] = {};
    wcsncpy_s(file, scr.picture.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"Pictures (*.gif;*.png;*.jpg;*.jpeg;*.bmp;*.webp)\0*.gif;*.png;*.jpg;*.jpeg;*.bmp;*.webp\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = L"Picture or GIF for the Universal Screen";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn))
        return false;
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
    ofn.lpstrFilter = L"Pictures (*.png;*.jpg;*.jpeg;*.bmp;*.webp;*.gif)\0*.png;*.jpg;*.jpeg;*.bmp;*.webp;*.gif\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = L"Background picture for the stats page (Cancel keeps the current one)";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    std::wstring path = scr.background;
    if (GetOpenFileNameW(&ofn))
        path = file;
    if (path.empty())
        return false;
    screen::Crop crop = path == scr.background ? scr.background_crop : screen::Crop {};
    bool horizontal = scr.rotation == screen::Rotation::Right || scr.rotation == screen::Rotation::Left;
    auto result = screen_background::Pick(owner, path, horizontal, crop);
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
    if (instance)
        DestroyWindow(instance->hwnd);
}

} // namespace lighting_setup
