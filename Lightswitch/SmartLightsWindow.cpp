// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "SmartLightsWindow.hpp"

#include "Lang.hpp"
#include "DarkWindow.hpp"
#include "InfoWindow.hpp"
#include "Modal.hpp"
#include "ResourceIds.h"
#include "WindowParts.hpp"
#include "lighting/net/SmartLights.hpp"

#include <commctrl.h>
#include <oleacc.h>
#include <shellscalingapi.h>
#include <uiautomation.h>
#include <windowsx.h>

#include <algorithm>
#include <string>
#include <vector>

namespace smart_lights_window {

namespace {

const wchar_t class_name[] = L"LightswitchSmartLights";

enum
{
    ID_INTRO = 100,
    ID_LIST,
    ID_ADD,
    ID_FORGET,
    ID_DARK,
    ID_STATUS,
    ID_ADDRESS_LABEL,
    ID_ADDRESS,
    ID_BY_ADDRESS,
    ID_FIND,
    ID_CLOSE,
};
constexpr int kColumns = 4;
constexpr int kGroupAdded = 1, kGroupFound = 2;
constexpr int kMargin = 12, kGap = 8;
constexpr UINT_PTR kTimer = 1;

using State = net::Progress::State;

/// One line of the list
struct Row
{
    std::string key; ///< the light's, or what is to be paired
    net::Kind kind = net::Kind::Wled;
    bool added = false, pair = false, dark = false, needs_pairing = false;
    std::wstring name, address, status;
    bool operator==(const Row&) const = default;
};

struct Window
{
    HWND hwnd = nullptr, list = nullptr, status = nullptr, had_focus = nullptr;
    lighting::Engine* engine = nullptr;
    std::shared_ptr<net::Manager> lights;
    HFONT font = nullptr;
    UINT dpi = 96;
    window_parts::Row field;
    bool filling = false;
    std::vector<Row> rows;
    std::wstring said, asked_address;
    IAccPropServices* spoken = nullptr; ///< (see Create)

    int Scale(int v) const { return MulDiv(v, dpi, 96); }
    HWND Item(int id) const { return GetDlgItem(hwnd, id); }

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
        font = lang::UiFont(ncm.lfMessageFont);
        field = window_parts::Measure(hwnd, font);
        Child(L"STATIC",
              T(L"WLED, Philips Hue, Nanoleaf and Govee lights on your home network. Lightswitch looks for them only when you press "
                L"“Find smart lights”, only on this network, and afterwards talks only to the lights you add.\n\n"
                L"Windows may ask whether Lightswitch may use the network. Govee lights need that on private networks; the others "
                L"work either way."),
              SS_NOPREFIX, ID_INTRO);
        list = Child(WC_LISTVIEWW, T(L"Smart lights"), LVS_REPORT | LVS_SHOWSELALWAYS | WS_TABSTOP, ID_LIST, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        const wchar_t* headers[kColumns] = { T(L"Light"), T(L"Type"), T(L"Address"), T(L"Status") };
        const int widths[kColumns] = { 190, 90, 105, 185 };
        for (int i = 0; i < kColumns; i++) {
            LVCOLUMNW col = {};
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.pszText = const_cast<wchar_t*>(headers[i]);
            col.cx = Scale(widths[i]);
            ListView_InsertColumn(list, i, &col);
        }
        ListView_EnableGroupView(list, TRUE);
        // (what was found comes first: under two dozen lights added already nobody would see it)
        for (auto [id, text] : { std::pair { kGroupFound, T(L"Found on your network") }, std::pair { kGroupAdded, T(L"Added") } }) {
            LVGROUP lg = { sizeof(lg) };
            lg.mask = LVGF_HEADER | LVGF_GROUPID;
            lg.pszHeader = const_cast<wchar_t*>(text);
            lg.iGroupId = id;
            ListView_InsertGroup(list, -1, &lg);
        }
        Child(WC_BUTTONW, T(L"Add"), BS_PUSHBUTTON | WS_TABSTOP, ID_ADD);
        Child(WC_BUTTONW, T(L"Forget"), BS_PUSHBUTTON | WS_TABSTOP, ID_FORGET);
        Child(WC_BUTTONW, T(L"Dark with the PC (locked, asleep, shut down)"), BS_AUTOCHECKBOX | WS_TABSTOP, ID_DARK);
        status = Child(L"STATIC", L"", SS_NOPREFIX, ID_STATUS);
        Child(L"STATIC", T(L"Not found? Its address:"), SS_CENTERIMAGE, ID_ADDRESS_LABEL);
        HWND address = Child(WC_EDITW, L"", ES_AUTOHSCROLL | WS_TABSTOP, ID_ADDRESS, WS_EX_CLIENTEDGE);
        SendMessageW(address, EM_SETLIMITTEXT, 15, 0);
        SendMessageW(address, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"192.168.1.20"));
        Child(WC_BUTTONW, T(L"Look there"), BS_PUSHBUTTON | WS_TABSTOP, ID_BY_ADDRESS);
        Child(WC_BUTTONW, T(L"Find smart lights"), BS_PUSHBUTTON | WS_TABSTOP, ID_FIND);
        Child(WC_BUTTONW, T(L"Close"), BS_PUSHBUTTON | WS_TABSTOP, ID_CLOSE);
        // A screen reader reads the status line when it changes ("Press the button on the bridge")
        if (SUCCEEDED(CoCreateInstance(CLSID_AccPropServices, nullptr, CLSCTX_INPROC_SERVER, IID_IAccPropServices,
                                       reinterpret_cast<void**>(&spoken)))) {
            VARIANT polite;
            VariantInit(&polite);
            polite.vt = VT_I4;
            polite.lVal = Polite;
            spoken->SetHwndProp(status, DWORD(OBJID_CLIENT), CHILDID_SELF, LiveSetting_Property_GUID, polite);
            // (without a name of its own the list would get the text above it for one, all of it)
            spoken->SetHwndPropStr(list, DWORD(OBJID_CLIENT), CHILDID_SELF, Name_Property_GUID, T(L"Smart lights"));
        }
        Update();
        SetFocus(Item(ID_FIND));
    }

    void Destroyed()
    {
        if (spoken) {
            spoken->ClearHwndProps(status, DWORD(OBJID_CLIENT), CHILDID_SELF, &LiveSetting_Property_GUID, 1);
            spoken->ClearHwndProps(list, DWORD(OBJID_CLIENT), CHILDID_SELF, &Name_Property_GUID, 1);
            spoken->Release();
        }
        // (what was asked of the lights themselves goes on)
        lights->Leave();
        DeleteObject(font);
    }

    int TextHeight(int id, int width) const
    {
        HWND item = Item(id);
        std::wstring text(size_t(GetWindowTextLengthW(item)) + 1, 0);
        GetWindowTextW(item, text.data(), int(text.size()));
        HDC dc = GetDC(item);
        HGDIOBJ old = SelectObject(dc, font);
        RECT rc = { 0, 0, width, 0 };
        DrawTextW(dc, text.c_str(), -1, &rc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, old);
        ReleaseDC(item, dc);
        return rc.bottom;
    }

    int TextWidth(int id) const
    {
        HWND item = Item(id);
        wchar_t text[200] = {};
        GetWindowTextW(item, text, int(std::size(text)));
        HDC dc = GetDC(item);
        HGDIOBJ old = SelectObject(dc, font);
        SIZE size = {};
        GetTextExtentPoint32W(dc, text, int(wcslen(text)), &size);
        SelectObject(dc, old);
        ReleaseDC(item, dc);
        return size.cx;
    }
    int ButtonWidth(int id, int least) const { return std::max(Scale(least), TextWidth(id) + Scale(24)); }

    /// The window's width that the buttons and the option beside them need, in the language in use
    int LeastWidth() const
    {
        // (the frame as it is around an open window: a minimized one has another)
        RECT frame = {};
        AdjustWindowRectExForDpi(&frame, DWORD(GetWindowLongPtrW(hwnd, GWL_STYLE)) & ~WS_MINIMIZE, FALSE,
                                 DWORD(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)), dpi);
        int row = add_width + ButtonWidth(ID_FORGET, 84) + 3 * Scale(kGap) + TextWidth(ID_DARK) + Scale(24);
        return row + 2 * Scale(kMargin) + int(frame.right - frame.left);
    }

    /// Three lines, the longest thing said there: the list doesn't jump with what is said
    int StatusHeight(int width) const { return std::max(TextHeight(ID_STATUS, width), Scale(48)); }

    void Layout()
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        int m = Scale(kMargin), gap = Scale(kGap), w = rc.right - 2 * m;
        int fh = field.height ? field.height : Scale(26);
        int intro = TextHeight(ID_INTRO, w), said_h = StatusHeight(w);
        MoveWindow(Item(ID_INTRO), m, m, w, intro, TRUE);
        int y = m + intro + gap;
        int below = 3 * (fh + gap) + said_h + gap + m;
        int list_h = std::max(Scale(70), int(rc.bottom) - y - below);
        MoveWindow(list, m, y, w, list_h, TRUE);
        y += list_h + gap;
        int x = m;
        auto place = [&](int id, int width) {
            MoveWindow(Item(id), x, y, width, fh, TRUE);
            x += width + gap;
        };
        // (as wide as the longest text it takes)
        place(ID_ADD, add_width);
        place(ID_FORGET, ButtonWidth(ID_FORGET, 84));
        x += gap;
        place(ID_DARK, std::min(TextWidth(ID_DARK) + Scale(24), int(rc.right) - m - x));
        y += fh + gap;
        MoveWindow(status, m, y, w, said_h, TRUE);
        y += said_h + gap;
        x = m;
        place(ID_ADDRESS_LABEL, TextWidth(ID_ADDRESS_LABEL) + Scale(4));
        MoveWindow(Item(ID_ADDRESS), x, y + field.drop, Scale(120), fh - field.drop, TRUE);
        x += Scale(120) + gap;
        place(ID_BY_ADDRESS, ButtonWidth(ID_BY_ADDRESS, 90));
        y += fh + gap;
        x = m;
        place(ID_FIND, find_width);
        int close = ButtonWidth(ID_CLOSE, 84);
        MoveWindow(Item(ID_CLOSE), rc.right - m - close, y, close, fh, TRUE);
        InvalidateRect(hwnd, nullptr, TRUE);
    }

    int add_width = 0, find_width = 0;
    /// The buttons whose text changes are as wide as their longest text
    void MeasureButtons()
    {
        wchar_t now[100] = {};
        auto widest = [&](int id, std::initializer_list<const wchar_t*> texts, int least) {
            GetWindowTextW(Item(id), now, int(std::size(now)));
            int width = 0;
            for (const wchar_t* text : texts) {
                SetWindowTextW(Item(id), text);
                width = std::max(width, ButtonWidth(id, least));
            }
            SetWindowTextW(Item(id), now);
            return width;
        };
        add_width = widest(ID_ADD, { T(L"Add"), T(L"Pair"), T(L"Pair again") }, 84);
        find_width = widest(ID_FIND, { T(L"Find smart lights"), T(L"Stop") }, 130);
    }

    static std::wstring Condition(const net::LightView& v, bool on)
    {
        switch (v.condition) {
        case net::Condition::Connecting: return T(L"Connecting…");
        case net::Condition::Lit: return T(L"Lit by Lightswitch");
        case net::Condition::Dark: return T(L"Off with the PC");
        case net::Condition::NotReachable: return T(L"Doesn’t answer");
        case net::Condition::NotPaired: return T(L"Has to be paired again");
        case net::Condition::WrongKey: return T(L"Not the bridge you paired");
        case net::Condition::NotListening: return T(L"Doesn’t take colors");
        case net::Condition::PortTaken: return T(L"Can’t be reached");
        default: return on ? T(L"Has its own colors") : T(L"Off on the Lighting page");
        }
    }

    std::vector<Row> Rows() const
    {
        std::vector<Row> out;
        auto status_now = engine->GetStatus();
        for (const auto& v : lights->Lights()) {
            Row r;
            r.key = v.light.Key();
            r.kind = v.light.kind;
            r.added = true;
            r.dark = v.light.dark_with_pc;
            r.needs_pairing = v.condition == net::Condition::NotPaired || v.condition == net::Condition::WrongKey;
            r.name = v.light.name;
            r.address = Wide(net::AddressText(v.light.ip));
            bool on = std::any_of(status_now.devices.begin(), status_now.devices.end(),
                                  [&](const lighting::DeviceView& d) { return d.key == r.key && d.on; });
            r.status = Condition(v, on);
            out.push_back(std::move(r));
        }
        for (const auto& c : lights->Candidates()) {
            Row r;
            r.pair = c.pair;
            r.key = c.pair ? c.light.Owner() : c.light.Key();
            r.kind = c.light.kind;
            r.name = c.light.name;
            r.address = Wide(net::AddressText(c.light.ip));
            r.status = c.pair ? T(L"Has to be paired") : T(L"Ready to add");
            out.push_back(std::move(r));
        }
        return out;
    }

    static std::wstring Wide(const std::string& ascii) { return std::wstring(ascii.begin(), ascii.end()); }

    /// What the search or the pairing is doing, and what to do next
    std::wstring Say(const net::Progress& p) const
    {
        std::wstring port = p.port_taken ? std::wstring(L" ")
                + T(L"Govee lights couldn’t be looked for: another program uses UDP port 4002. Close it and search again.")
                                         : std::wstring();
        switch (p.state) {
        case State::Searching:
            return T(L"Looking for smart lights. This takes about ten seconds.");
        case State::Searched: {
            size_t found = 0, pair = 0;
            for (const auto& r : rows) {
                found += !r.added;
                pair += !r.added && r.pair;
            }
            if (!found)
                return T(L"No new smart lights found. Check that they have power and are on the same network as this PC. For Govee, "
                         L"turn on LAN Control for the light in the Govee Home app.")
                    + port;
            return std::wstring(pair == found ? T(L"Select a light and press Pair.")
                                    : pair    ? T(L"Select a light and press Add or Pair.")
                                              : T(L"Select the lights you want (Ctrl+A for all) and press Add."))
                + port;
        }
        case State::PressHue:
            return T(L"Press the round button on the Hue Bridge now. Lightswitch waits up to a minute for it.");
        case State::HoldNanoleaf:
            return T(L"Hold the power button on the Nanoleaf controller for 5 to 7 seconds, until its light flashes. Lightswitch waits "
                     L"up to a minute for it.");
        case State::Paired:
            return p.about.rfind("net|hue|", 0) == 0
                ? T(L"Paired. Select the lamps you want (Ctrl+A for all) and press Add.")
                : T(L"Paired and added. Switch it on under Smart lights on the Lighting page.");
        case State::PairingTimedOut:
            return T(L"The button wasn’t pressed in time. Press Pair to try again.");
        case State::PairingFailed:
            return T(L"Pairing didn’t work: the light refused, or stopped answering. Try again, or switch it off and on first.");
        case State::AskingAddress:
            return lang::Fill(T(L"Asking %1…"), { asked_address });
        case State::NoLightThere:
            return lang::Fill(T(L"No WLED, Hue, Nanoleaf or Govee light answers at %1."), { asked_address }) + port;
        case State::Added:
            return T(L"Added. Switch on what you added under Smart lights on the Lighting page.");
        case State::TooMany:
            return T(L"The list is full. Forget a light you don’t use, then add this one.");
        default:
            return rows.empty() ? T(L"No smart lights added yet. Switch them on, then press “Find smart lights”.") : L"";
        }
    }

    static bool Busy(State s)
    {
        return s == State::Searching || s == State::PressHue || s == State::HoldNanoleaf || s == State::AskingAddress;
    }

    /// The engine makes its list of lights again when the PC goes to another user and back: the
    /// one from before has ended, and would take a change without showing it
    void Follow()
    {
        if (auto now = engine->SmartLights(); now != lights)
            lights = std::move(now);
    }

    void Update()
    {
        Follow();
        auto now = Rows();
        if (now != rows)
            Fill(std::move(now));
        auto progress = lights->GetProgress();
        std::wstring text = Say(progress);
        if (text != said)
            Tell(text);
        const wchar_t* find = Busy(progress.state) ? T(L"Stop") : T(L"Find smart lights");
        SetText(ID_FIND, find);
        UpdateButtons();
        // (a second's delay is fine for what the lights do; what the user waits for shows sooner)
        SetTimer(hwnd, kTimer, Busy(progress.state) ? 300 : 1000, nullptr);
    }

    void Tell(const std::wstring& text)
    {
        said = text;
        RECT rc;
        GetClientRect(hwnd, &rc);
        int width = rc.right - 2 * Scale(kMargin), before = StatusHeight(width);
        SetWindowTextW(status, text.c_str());
        if (StatusHeight(width) != before)
            Layout();
        NotifyWinEvent(EVENT_OBJECT_LIVEREGIONCHANGED, status, OBJID_CLIENT, CHILDID_SELF);
    }

    void SetText(int id, const wchar_t* text)
    {
        wchar_t now[100] = {};
        GetWindowTextW(Item(id), now, int(std::size(now)));
        if (wcscmp(now, text) != 0)
            SetWindowTextW(Item(id), text);
    }

    void Fill(std::vector<Row> now)
    {
        // The selection and the focus stay on the same lights
        std::vector<std::string> selected;
        std::string focused;
        for (int i = 0; i < int(rows.size()); i++) {
            UINT state = ListView_GetItemState(list, i, LVIS_SELECTED | LVIS_FOCUSED);
            if (state & LVIS_SELECTED)
                selected.push_back(rows[size_t(i)].key);
            if (state & LVIS_FOCUSED)
                focused = rows[size_t(i)].key;
        }
        bool same = now.size() == rows.size()
            && std::equal(now.begin(), now.end(), rows.begin(), [](const Row& a, const Row& b) { return a.key == b.key && a.added == b.added; });
        rows = std::move(now);
        filling = true;
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        if (!same)
            ListView_DeleteAllItems(list);
        for (int i = 0; i < int(rows.size()); i++) {
            const Row& r = rows[size_t(i)];
            std::wstring type = net::KindName(r.kind);
            if (!same) {
                LVITEMW item = {};
                item.mask = LVIF_TEXT | LVIF_GROUPID | LVIF_STATE;
                item.iItem = i;
                item.pszText = const_cast<wchar_t*>(r.name.c_str());
                item.iGroupId = r.added ? kGroupAdded : kGroupFound;
                item.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
                if (std::find(selected.begin(), selected.end(), r.key) != selected.end())
                    item.state |= LVIS_SELECTED;
                if (r.key == focused)
                    item.state |= LVIS_FOCUSED;
                ListView_InsertItem(list, &item);
            }
            const wchar_t* cells[kColumns] = { r.name.c_str(), type.c_str(), r.address.c_str(), r.status.c_str() };
            for (int c = 0; c < kColumns; c++)
                SetCell(i, c, cells[c]);
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        // (nothing selected yet: the first one found, so that Add works at once)
        if (!same && ListView_GetSelectedCount(list) == 0)
            for (int i = 0; i < int(rows.size()); i++)
                if (!rows[size_t(i)].added) {
                    ListView_SetItemState(list, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                    break;
                }
        filling = false;
    }

    /// (only what changed: the list doesn't flicker, and a screen reader isn't told all of it again)
    void SetCell(int row, int column, const wchar_t* text)
    {
        wchar_t now[200] = {};
        ListView_GetItemText(list, row, column, now, int(std::size(now)));
        if (wcscmp(now, text) != 0)
            ListView_SetItemText(list, row, column, const_cast<wchar_t*>(text));
    }

    std::vector<const Row*> Selected() const
    {
        std::vector<const Row*> out;
        for (int i = ListView_GetNextItem(list, -1, LVNI_SELECTED); i >= 0; i = ListView_GetNextItem(list, i, LVNI_SELECTED))
            if (i < int(rows.size()))
                out.push_back(&rows[size_t(i)]);
        return out;
    }

    static bool CanPair(const Row& r) { return r.pair || (r.added && (r.kind == net::Kind::Hue || r.kind == net::Kind::Nanoleaf)); }

    void UpdateButtons()
    {
        auto chosen = Selected();
        bool add = std::any_of(chosen.begin(), chosen.end(), [](const Row* r) { return !r->added && !r->pair; });
        bool pair = !add && chosen.size() == 1 && CanPair(*chosen[0]);
        bool forget = std::any_of(chosen.begin(), chosen.end(), [](const Row* r) { return r->added; });
        SetText(ID_ADD, pair ? (chosen[0]->added ? T(L"Pair again") : T(L"Pair")) : T(L"Add"));
        Enable(ID_ADD, add || pair);
        Enable(ID_FORGET, forget);
        Enable(ID_DARK, forget);
        bool dark = forget && std::all_of(chosen.begin(), chosen.end(), [](const Row* r) { return !r->added || r->dark; });
        if ((Button_GetCheck(Item(ID_DARK)) == BST_CHECKED) != dark)
            Button_SetCheck(Item(ID_DARK), dark ? BST_CHECKED : BST_UNCHECKED);
    }

    /// (a button that goes gray under the keyboard passes it to the list)
    void Enable(int id, bool on)
    {
        HWND item = Item(id);
        if (bool(IsWindowEnabled(item)) == on)
            return;
        if (!on && GetFocus() == item)
            SetFocus(list);
        EnableWindow(item, on);
    }

    void ByAddress()
    {
        wchar_t text[40] = {};
        GetWindowTextW(Item(ID_ADDRESS), text, int(std::size(text)));
        std::wstring typed = text;
        while (!typed.empty() && iswspace(typed.back()))
            typed.pop_back();
        while (!typed.empty() && iswspace(typed.front()))
            typed.erase(typed.begin());
        std::string ascii;
        for (wchar_t c : typed)
            ascii += c < 128 ? char(c) : '?';
        auto ip = net::ReadAddress(ascii);
        if (!ip) {
            Tell(T(L"That isn’t an address on a home network. It looks like 192.168.1.20; your router’s list of devices, or the "
                   L"light’s own app, shows it."));
            SetFocus(Item(ID_ADDRESS));
            SendMessageW(Item(ID_ADDRESS), EM_SETSEL, 0, -1);
            // (until something else is to be said)
            SetTimer(hwnd, kTimer, 15000, nullptr);
            return;
        }
        asked_address = typed;
        lights->AddByAddress(*ip);
        Update();
    }

    /// Asked first: lights just added stay selected, and Delete would forget them all. False too when
    /// the window has gone meanwhile (then nothing of it may be touched)
    bool MayForget(size_t count, const std::wstring& name) const
    {
        const std::wstring text = (count == 1 ? lang::Fill(T(L"Forget “%1”?"), { name }) // lang: a question; %1: a light's name
                                              : TN(L"Forget %1 light?|Forget %1 lights?", static_cast<long long>(count)))
            + L"\n\n"
            + T(L"Lightswitch gives back what it lit and forgets the switch and colors it had here. Nanoleaf lights, and the last light "
                L"of a Hue Bridge, have to be paired again if you want them back.");
        const HWND window = hwnd;
        return info_window::Ask(window, T(L"Lightswitch — Smart lights"), text, { { IDOK, T(L"&Forget") }, { IDCANCEL, T(L"Cancel") } }, IDCANCEL, IDCANCEL) == IDOK // lang: a button: the light is not Lightswitch's any more
            && IsWindow(window);
    }

    /// Ctrl+A: every light that is found and not added yet, or every one added, as the one the keyboard is at
    void SelectAlike()
    {
        const int at = ListView_GetNextItem(list, -1, LVNI_FOCUSED);
        if (at < 0 || at >= int(rows.size()))
            return;
        filling = true;
        for (int i = 0; i < int(rows.size()); i++)
            ListView_SetItemState(list, i, rows[size_t(i)].added == rows[size_t(at)].added ? LVIS_SELECTED : 0u, LVIS_SELECTED);
        filling = false;
        UpdateButtons();
    }

    void OnCommand(int id)
    {
        Follow();
        switch (id) {
        case ID_FIND:
            if (Busy(lights->GetProgress().state))
                lights->StopSearch();
            else
                lights->Search();
            Update();
            break;
        case ID_ADD: {
            // (copies: the rows change while they are added)
            std::vector<Row> chosen;
            for (const Row* r : Selected())
                chosen.push_back(*r);
            bool adding = std::any_of(chosen.begin(), chosen.end(), [](const Row& r) { return !r.added && !r.pair; });
            for (const Row& r : chosen)
                if (adding ? !r.added && !r.pair : chosen.size() == 1 && CanPair(r))
                    adding ? lights->Add(r.key) : lights->Pair(r.added ? OwnerOf(r.key) : r.key);
            engine->DevicesChanged(); // (the Lighting page shows it at once)
            Update();
            break;
        }
        case ID_FORGET: {
            std::vector<std::string> keys;
            std::wstring name;
            for (const Row* r : Selected())
                if (r->added) {
                    keys.push_back(r->key);
                    name = r->name;
                }
            if (keys.empty() || !MayForget(keys.size(), name))
                break;
            for (const auto& key : keys)
                engine->ForgetSmartLight(key);
            Update();
            break;
        }
        case ID_DARK: {
            bool on = Button_GetCheck(Item(ID_DARK)) == BST_CHECKED;
            for (const Row* r : Selected())
                if (r->added)
                    lights->SetDarkWithPc(r->key, on);
            Update();
            break;
        }
        case ID_BY_ADDRESS:
            ByAddress();
            break;
        case ID_CLOSE:
        case IDCANCEL:
            DestroyWindow(hwnd);
            break;
        }
    }

    /// "net|hue|<bridge>" of "net|hue|<bridge>|<lamp>"; a Nanoleaf's key is its owner's
    static std::string OwnerOf(const std::string& key)
    {
        size_t bar = key.find('|', 4);
        bar = bar == std::string::npos ? bar : key.find('|', bar + 1);
        return key.substr(0, bar);
    }

    void Rescale(UINT new_dpi, const RECT& suggested)
    {
        UINT old_dpi = dpi;
        dpi = new_dpi;
        font = window_parts::Refont(hwnd, font, dpi);
        field = window_parts::Measure(hwnd, font);
        MeasureButtons();
        for (int i = 0; i < kColumns; i++)
            ListView_SetColumnWidth(list, i, MulDiv(ListView_GetColumnWidth(list, i), int(dpi), int(old_dpi)));
        SetWindowPos(hwnd, nullptr, suggested.left, suggested.top, suggested.right - suggested.left, suggested.bottom - suggested.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        Layout();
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
        w->MeasureButtons();
        w->Layout();
        return 0;
    case WM_SIZE:
        if (w && w->list)
            w->Layout();
        return 0;
    case WM_DPICHANGED:
        if (w)
            w->Rescale(HIWORD(wParam), *reinterpret_cast<const RECT*>(lParam));
        return 0;
    case WM_ACTIVATE:
        // The keyboard comes back to where it was (a plain window would forget it)
        if (w && LOWORD(wParam) == WA_INACTIVE)
            w->had_focus = GetFocus();
        break;
    case WM_SETFOCUS:
        if (w)
            SetFocus(w->had_focus && IsChild(hwnd, w->had_focus) ? w->had_focus : w->Item(ID_FIND));
        return 0;
    case DM_GETDEFID: // Enter: what the keyboard is at (see TakesDialogKeys)
        if (w) {
            HWND focus = GetFocus();
            // (a button that got the keyboard by a click: Enter presses that one, not the search)
            if (focus && IsChild(hwnd, focus) && SendMessageW(focus, WM_GETDLGCODE, 0, 0) & (DLGC_UNDEFPUSHBUTTON | DLGC_DEFPUSHBUTTON))
                return MAKELRESULT(GetDlgCtrlID(focus), DC_HASDEFID);
            int id = focus == w->Item(ID_ADDRESS) ? ID_BY_ADDRESS : focus == w->list && IsWindowEnabled(w->Item(ID_ADD)) ? ID_ADD : ID_FIND;
            return MAKELRESULT(id, DC_HASDEFID);
        }
        return 0;
    case WM_GETMINMAXINFO:
        {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            UINT dpi = GetDpiForWindow(hwnd);
            LONG least = w && w->add_width ? w->LeastWidth() : 0;
            mmi->ptMinTrackSize = window_parts::LeastSize(hwnd, { std::max<LONG>(MulDiv(500, dpi, 96), least), MulDiv(440, dpi, 96) });
        }
        return 0;
    case WM_COMMAND:
        if (w && (HIWORD(wParam) == BN_CLICKED || HIWORD(wParam) == 1))
            w->OnCommand(LOWORD(wParam));
        return 0;
    case WM_NOTIFY:
        {
            auto* hdr = reinterpret_cast<NMHDR*>(lParam);
            if (!w || hdr->idFrom != ID_LIST || w->filling)
                return 0;
            if (hdr->code == LVN_ITEMCHANGED)
                w->UpdateButtons();
            else if (hdr->code == NM_DBLCLK && IsWindowEnabled(w->Item(ID_ADD)) && w->Selected().size() == 1 && !w->Selected()[0]->added)
                w->OnCommand(ID_ADD);
            else if (hdr->code == LVN_KEYDOWN && reinterpret_cast<NMLVKEYDOWN*>(lParam)->wVKey == VK_DELETE)
                w->OnCommand(ID_FORGET);
            else if (hdr->code == LVN_KEYDOWN && reinterpret_cast<NMLVKEYDOWN*>(lParam)->wVKey == 'A' && GetKeyState(VK_CONTROL) < 0)
                w->SelectAlike();
        }
        return 0;
    case WM_TIMER:
        if (w)
            w->Update();
        return 0;
    case WM_DESTROY:
        if (w) {
            KillTimer(hwnd, kTimer);
            w->Destroyed();
            delete w;
            instance = nullptr;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

void Show(lighting::Engine& engine)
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
    instance->lights = engine.SmartLights();
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    UINT dpi = 96, dummy;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dummy);
    int w = MulDiv(630, dpi, 96), h = MulDiv(560, dpi, 96);
    const RECT& work = mi.rcWork;
    RECT at = window_parts::FitInto(work, (work.left + work.right - w) / 2, (work.top + work.bottom - h) / 2, w, h);
    HWND hwnd = CreateWindowExW(0, class_name, T(L"Lightswitch — Smart lights"), WS_OVERLAPPEDWINDOW, at.left, at.top, at.right - at.left,
                                at.bottom - at.top, nullptr, nullptr, g_module, nullptr);
    if (!hwnd) {
        delete instance;
        instance = nullptr;
        return;
    }
    RECT now;
    GetWindowRect(hwnd, &now);
    if (int narrow = instance->LeastWidth() - int(now.right - now.left); narrow > 0)
        window_parts::Grow(hwnd, narrow, 0);
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);
}

void Close()
{
    if (instance && instance->hwnd)
        DestroyWindow(instance->hwnd);
}

bool TakesDialogKeys(HWND window) { return instance && window == instance->hwnd; }

} // namespace smart_lights_window
