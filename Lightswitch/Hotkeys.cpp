// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Hotkeys.hpp"

#include "AppIds.h"
#include "Lang.hpp"
#include "Modal.hpp"
#include "ResourceIds.h"
#include "Settings.hpp"
#include "WindowParts.hpp"
#include "lighting/Lighting.hpp"
#include "lighting/Log.hpp"
#include "lighting/ReadyScenes.hpp"

#include <commctrl.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

namespace hotkeys {

namespace {

constexpr int kCount = int(Action::Count);

struct ActionInfo
{
    const wchar_t* value; ///< the registry value under the settings key
    const wchar_t* label; ///< what the Hotkeys window calls it
    const char* log;
    bool repeats;         ///< held down, it goes on (a step at a time); the switches don't
};

const ActionInfo kActions[kCount] = {
    { L"HotkeyLightingOnOff", TLater(L"Lighting on / off"), "lighting on / off", false },
    { L"HotkeyHdrOnOff", TLater(L"HDR on / off"), "HDR on / off", false },
    { L"HotkeyNextScene", TLater(L"Next scene"), "next scene", false },
    { L"HotkeyPreviousScene", TLater(L"Previous scene"), "previous scene", false },
    { L"HotkeyBrighter", TLater(L"Lighting brighter"), "lighting brighter", true },
    { L"HotkeyDimmer", TLater(L"Lighting dimmer"), "lighting dimmer", true },
    { L"HotkeyMicMute", TLater(L"Microphone mute on / off"), "microphone mute", false },
};

/// RegisterHotKey ids: the action's index plus one; the Hotkeys window tries a new shortcut
/// under its own id before it is stored
constexpr int kFirstId = 1;
constexpr int kTestId = 0x100;

/// The preset the last scene step applied, to go on from (this session only)
std::wstring last_scene;

WORD Load(int i)
{
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(settings::UserHive(), app_ids::settings_key, kActions[i].value, RRF_RT_REG_DWORD, nullptr, &value, &size)
        != ERROR_SUCCESS)
        return 0;
    return WORD(value & 0xFFFF);
}

void Store(int i, WORD key)
{
    HKEY reg = nullptr;
    if (RegCreateKeyExW(settings::UserHive(), app_ids::settings_key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &reg, nullptr)
        != ERROR_SUCCESS)
        return;
    if (key) {
        DWORD value = key;
        RegSetValueExW(reg, kActions[i].value, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    } else {
        RegDeleteValueW(reg, kActions[i].value);
    }
    RegCloseKey(reg);
}

bool IsFunctionKey13To24(BYTE vk)
{
    return vk >= VK_F13 && vk <= VK_F24;
}

/// Ctrl or Alt with it, so ordinary typing (Shift included) never sets one off; F13 to F24 are
/// on no ordinary keyboard's letters and may stand alone
bool Allowed(WORD key)
{
    BYTE vk = LOBYTE(key), mods = HIBYTE(key);
    return vk && (IsFunctionKey13To24(vk) || (mods & (HOTKEYF_CONTROL | HOTKEYF_ALT)));
}

static_assert((HOTKEYF_SHIFT | HOTKEYF_CONTROL | HOTKEYF_ALT) == 0x07 && (HOTKEYF_EXT & 0x07) == 0);

/// The hotkey control's modifiers in RegisterHotKey's terms
UINT Modifiers(WORD key, bool repeats)
{
    BYTE mods = HIBYTE(key);
    UINT out = repeats ? 0 : MOD_NOREPEAT;
    if (mods & HOTKEYF_CONTROL)
        out |= MOD_CONTROL;
    if (mods & HOTKEYF_ALT)
        out |= MOD_ALT;
    if (mods & HOTKEYF_SHIFT)
        out |= MOD_SHIFT;
    return out;
}

/// "Ctrl + Alt + L", in the keyboard's own names for the key
std::wstring KeyName(WORD key, bool for_log = false)
{
    BYTE vk = LOBYTE(key), mods = HIBYTE(key);
    std::wstring s;
    if (mods & HOTKEYF_CONTROL)
        s += for_log ? L"Ctrl + " : T(L"Ctrl + "); // lang: the key, as it is on the keyboards of the language
    if (mods & HOTKEYF_ALT)
        s += for_log ? L"Alt + " : T(L"Alt + "); // lang: the key
    if (mods & HOTKEYF_SHIFT)
        s += for_log ? L"Shift + " : T(L"Shift + "); // lang: the key
    if (vk >= VK_F1 && vk <= VK_F24)
        return s + L"F" + std::to_wstring(vk - VK_F1 + 1);
    wchar_t name[64] = {};
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    LONG param = LONG(scan << 16) | ((mods & HOTKEYF_EXT) ? (1L << 24) : 0L);
    if (scan && GetKeyNameTextW(param, name, int(std::size(name))) > 0)
        return s + name;
    return s + lang::Fill(for_log ? L"key %1" : T(L"key %1"), { std::to_wstring(vk) }); // lang: a key without a name; %1 is its number
}

//---------------------------------------------------------------------------------------------
// The Hotkeys window: one row per action (name, hotkey box, Clear), and a note under the rows
// when a shortcut can't be had; every change is tried with Windows and stored at once

const wchar_t class_name[] = L"LightswitchHotkeys";

enum
{
    ID_INTRO = 500,
    ID_CLOSE,
    ID_NOTE,
    ID_ROWS = 600, ///< + kParts * row + one of the Part values
};

enum Part
{
    kLabel,
    kBox,
    kClear,
    kParts,
};

int RowId(int row, Part part)
{
    return ID_ROWS + kParts * row + part;
}

struct Window
{
    HWND hwnd = nullptr;
    HWND focus = nullptr; ///< where the focus goes back to when the window is activated again
    HFONT font = nullptr;
    UINT dpi = 96;
    window_parts::Row field; ///< a row: label, box and Clear, their text on one line
    int note_row = -1;       ///< the row the note is about (-1: none)
    bool filling = false;
    WORD keys[kCount] = {};
    /* A row for something this PC has never had (HDR, lighting) is left out, unless it has a
     * shortcut already: that one can be seen and cleared */
    unsigned seen = availability::kEverything;
    bool shown[kCount] = {};
    int Rows() const { return int(std::count(std::begin(shown), std::end(shown), true)); }

    int Scale(int v) const { return MulDiv(v, dpi, 96); }

    HWND Child(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex_style = 0)
    {
        HWND h = CreateWindowExW(ex_style, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_module, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return h;
    }

    HWND Box(int row) const { return GetDlgItem(hwnd, RowId(row, kBox)); }

    void Put(int row, WORD key)
    {
        filling = true;
        SendMessageW(Box(row), HKM_SETHOTKEY, key, 0);
        filling = false;
    }

    /// The note under the rows, about row `row`; empty: the note goes, whichever row it was about.
    /// The window grows by the note's lines while it shows, and shrinks again when it goes.
    void Note(int row, const std::wstring& text)
    {
        if (text.empty() && note_row < 0)
            return;
        note_row = text.empty() ? -1 : row;
        SetDlgItemTextW(hwnd, ID_NOTE, text.empty() ? L"" : lang::Fill(T(L"%1: %2"), { T(kActions[row].label), text }).c_str());
        Fit();
    }

    /// The window's height to what it holds now, its top left corner kept
    void Fit()
    {
        RECT frame = { 0, 0, ClientWidth(), Measure().height };
        AdjustWindowRectExForDpi(&frame, DWORD(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE, 0, dpi);
        SetWindowPos(hwnd, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void Create()
    {
        NONCLIENTMETRICSW ncm = { sizeof(ncm) };
        SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
        font = lang::UiFont(ncm.lfMessageFont);
        for (int i = 0; i < kCount; i++) {
            keys[i] = Load(i);
            shown[i] = keys[i] || RowApplies(Action(i), seen);
        }
        std::wstring intro = T(L"Click a box and press the keys. Include Ctrl or Alt, or use F13 to F24 on their own. "
                               L"The shortcuts work in any program while Lightswitch is running.");
        if (Rows() < kCount)
            intro += std::wstring(L" ") + T(L"More shortcuts appear here once this PC has an HDR display or a lighting device.");
        Child(L"STATIC", intro.c_str(), 0, ID_INTRO);
        field = window_parts::Measure(hwnd, font);
        MeasureColumns();
        // Created in tab order: each row's box, then its Clear button
        for (int i = 0; i < kCount; i++) {
            if (!shown[i])
                continue;
            Child(L"STATIC", T(kActions[i].label), SS_CENTERIMAGE, RowId(i, kLabel));
            Child(HOTKEY_CLASSW, L"", WS_TABSTOP, RowId(i, kBox), WS_EX_CLIENTEDGE);
            Child(WC_BUTTONW, T(L"Clear"), BS_PUSHBUTTON | WS_TABSTOP, RowId(i, kClear));
            Put(i, keys[i]);
        }
        Child(L"STATIC", L"", SS_NOPREFIX, ID_NOTE);
        Child(WC_BUTTONW, T(L"Close"), BS_DEFPUSHBUTTON | WS_TABSTOP, ID_CLOSE);
        // A stored shortcut another program took first does nothing: the note says so (the
        // program's own are not registered while this window is open)
        for (int i = 0; i < kCount && note_row < 0; i++)
            if (keys[i])
                Note(i, Problem(i, keys[i]));
    }

    /// The columns, wider where the texts of the language in use need it
    int label_w = 0, clear_w = 0, close_w = 0;
    void MeasureColumns()
    {
        label_w = Scale(130);
        for (const ActionInfo& a : kActions)
            label_w = std::max(label_w, window_parts::TextWidth(hwnd, font, T(a.label)) + Scale(2));
        clear_w = window_parts::ButtonWidth(hwnd, font, T(L"Clear"), Scale(70), dpi);
        close_w = window_parts::ButtonWidth(hwnd, font, T(L"Close"), Scale(90), dpi);
    }

    /// The rows' width: what the window is wide (with its margins)
    int ContentWidth() const { return label_w + Scale(8) + Scale(180) + Scale(8) + clear_w; }
    int ClientWidth() const { return ContentWidth() + 2 * Scale(12); }

    /// The height `text` takes wrapped to the rows' width
    int TextHeight(const wchar_t* text) const
    {
        HDC dc = GetDC(hwnd);
        HGDIOBJ old = SelectObject(dc, font);
        RECT rc = { 0, 0, ContentWidth(), 0 };
        DrawTextW(dc, text, -1, &rc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        int h = int(rc.bottom);
        SelectObject(dc, old);
        ReleaseDC(hwnd, dc);
        return h;
    }

    /// The height of every row and button: the field's, so Clear and Close are alike
    int RowHeight() const { return field.height ? field.height : Scale(26); }

    /// Where Layout puts things: the rows' top, the note's top and height, Close's top, and the
    /// client height. Without a note Close follows the rows; a note goes between them.
    struct Places
    {
        int intro_h, rows, note, note_h, close, height;
    };
    Places Measure() const
    {
        Places at {};
        int m = Scale(12), fh = RowHeight();
        wchar_t intro[512] = {}, note[512] = {};
        GetDlgItemTextW(hwnd, ID_INTRO, intro, int(std::size(intro)));
        GetDlgItemTextW(hwnd, ID_NOTE, note, int(std::size(note)));
        at.intro_h = TextHeight(intro);
        at.rows = m + at.intro_h + m;
        at.note = at.rows + Rows() * fh + (Rows() - 1) * Scale(10) + m;
        at.note_h = note[0] ? TextHeight(note) : 0;
        at.close = note[0] ? at.note + at.note_h + m : at.note;
        at.height = at.close + fh + m;
        return at;
    }

    void Layout()
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right, m = Scale(12), gap = Scale(8), fh = RowHeight();
        Places at = Measure();
        MoveWindow(GetDlgItem(hwnd, ID_INTRO), m, m, w - 2 * m, at.intro_h, TRUE);
        int y = at.rows;
        int box_w = Scale(180);
        for (int i = 0; i < kCount; i++) {
            if (!shown[i])
                continue;
            int x = m;
            MoveWindow(GetDlgItem(hwnd, RowId(i, kLabel)), x, y, label_w, fh, TRUE);
            x += label_w + gap;
            MoveWindow(Box(i), x, y + field.drop, box_w, fh - field.drop, TRUE);
            x += box_w + gap;
            MoveWindow(GetDlgItem(hwnd, RowId(i, kClear)), x, y, clear_w, fh, TRUE);
            y += fh + Scale(10);
        }
        MoveWindow(GetDlgItem(hwnd, ID_NOTE), m, at.note, w - 2 * m, at.note_h, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_CLOSE), w - m - close_w, at.close, close_w, fh, TRUE);
    }

    /// Moved to a monitor with another scale: the font and the rows at that scale, the window
    /// where Windows puts it and as tall as what it holds there
    void Rescale(UINT new_dpi, const RECT& suggested)
    {
        dpi = new_dpi;
        font = window_parts::Refont(hwnd, font, dpi);
        field = window_parts::Measure(hwnd, font);
        MeasureColumns();
        SetWindowPos(hwnd, nullptr, suggested.left, suggested.top, suggested.right - suggested.left,
                     suggested.bottom - suggested.top, SWP_NOZORDER | SWP_NOACTIVATE);
        Fit();
        Layout();
    }

    /// Why `key` can't be the shortcut for row `row`, or empty
    std::wstring Problem(int row, WORD key) const
    {
        if (!Allowed(key))
            return T(L"Add Ctrl or Alt so the key still works for typing.");
        for (int i = 0; i < kCount; i++)
            if (i != row && SameShortcut(keys[i], key))
                return lang::Fill(T(L"Already used for %1."), { T(kActions[i].label) }); // lang: %1 is what another hotkey does
        // Tried with Windows first: one another program holds is refused there
        if (!RegisterHotKey(hwnd, kTestId, Modifiers(key, kActions[row].repeats), LOBYTE(key))) {
            if (GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED)
                return lang::Fill(T(L"Another program already uses %1."), { KeyName(key) }); // lang: %1 is a shortcut, like Ctrl + L
            return lang::Fill(T(L"Windows refused %1."), { KeyName(key) }); // lang: %1 is a shortcut
        }
        UnregisterHotKey(hwnd, kTestId);
        return {};
    }

    void Changed(int row)
    {
        WORD key = WORD(SendMessageW(Box(row), HKM_GETHOTKEY, 0, 0));
        if (key == keys[row]) {
            if (note_row == row)
                Note(row, L"");
            return;
        }
        if (!LOBYTE(key)) {
            // Only modifiers so far, or let go of without a key: the stored shortcut stays
            // (Clear is the way to remove it)
            if (GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0 && GetKeyState(VK_SHIFT) >= 0)
                Put(row, keys[row]);
            return;
        }
        // A note goes once a shortcut is taken, also one about another row
        std::wstring problem = Problem(row, key);
        Note(row, problem);
        if (!problem.empty()) {
            MessageBeep(MB_ICONWARNING);
            Put(row, keys[row]);
            return;
        }
        keys[row] = key;
        Store(row, key);
    }

    void Clear(int row)
    {
        keys[row] = 0;
        Store(row, 0);
        Put(row, 0);
        Note(row, L"");
        SetFocus(Box(row));
    }

    void OnCommand(int id, int code)
    {
        if (id >= ID_ROWS && id < RowId(kCount, kLabel)) {
            int row = (id - ID_ROWS) / kParts;
            Part part = Part((id - ID_ROWS) % kParts);
            if (part == kBox && code == EN_CHANGE && !filling)
                Changed(row);
            else if (part == kClear && code == BN_CLICKED)
                Clear(row);
            return;
        }
        switch (id) {
        case ID_CLOSE:
        case IDOK:
        case IDCANCEL:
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
    case WM_ACTIVATE:
        // A plain window doesn't keep its focus as a dialog does: it is put back by hand
        if (w) {
            if (LOWORD(wParam) == WA_INACTIVE)
                w->focus = GetFocus();
            else if (w->focus && IsChild(hwnd, w->focus))
                SetFocus(w->focus);
        }
        return 0;
    case WM_COMMAND:
        if (w)
            w->OnCommand(LOWORD(wParam), HIWORD(wParam));
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (w)
            DeleteObject(w->font);
        return 0; // ends Show's loop (no WM_QUIT: that one belongs to the application)
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

void RegisterAll(HWND window)
{
    int registered = 0;
    for (int i = 0; i < kCount; i++) {
        WORD key = Load(i);
        if (!key)
            continue;
        if (!Allowed(key)) {
            hdrlog::Write("Hotkeys: the stored shortcut for %s has no Ctrl or Alt; left out", kActions[i].log);
            continue;
        }
        if (!RegisterHotKey(window, kFirstId + i, Modifiers(key, kActions[i].repeats), LOBYTE(key))) {
            hdrlog::Write("Hotkeys: %ls for %s couldn't be registered (error %lu; another program may use it)",
                          KeyName(key, true).c_str(), kActions[i].log, GetLastError());
            continue;
        }
        registered++;
    }
    if (registered)
        hdrlog::Write("Hotkeys: %d registered", registered);
}

void UnregisterAll(HWND window)
{
    for (int i = 0; i < kCount; i++)
        UnregisterHotKey(window, kFirstId + i);
}

std::optional<Action> FromId(WPARAM id)
{
    if (id >= WPARAM(kFirstId) && id < WPARAM(kFirstId + kCount))
        return Action(int(id) - kFirstId);
    return std::nullopt;
}

const char* LogName(Action action)
{
    int i = int(action);
    return i >= 0 && i < kCount ? kActions[i].log : "?";
}

void SceneRenamed(const std::wstring& from, const std::wstring& to)
{
    if (_wcsicmp(last_scene.c_str(), from.c_str()) == 0)
        last_scene = to;
}

lighting::SceneResult StepScene(lighting::Engine& engine, int direction)
{
    const std::vector<std::wstring> names = lighting::ready_scenes::ForStepping(engine.ListPresets());
    int n = int(names.size()), at = -1;
    for (int i = 0; i < n; i++)
        if (_wcsicmp(names[i].c_str(), last_scene.c_str()) == 0)
            at = i;
    // The first step starts at either end of the list
    int next = at < 0 ? (direction > 0 ? 0 : n - 1) : ((at + direction) % n + n) % n;
    last_scene = names[next];
    return engine.ApplyPreset(names[next]);
}

void Show(HWND window, unsigned seen)
{
    if (instance) {
        ShowWindow(instance->hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(instance->hwnd);
        return;
    }
    static bool registered = false;
    if (!registered) {
        INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_HOTKEY_CLASS };
        InitCommonControlsEx(&controls);
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = WndProc;
        wc.hInstance = g_module;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.hIcon = LoadIcon(g_module, MAKEINTRESOURCE(ICO_PROGRAM));
        wc.lpszClassName = class_name;
        registered = RegisterClassExW(&wc) != 0;
    }

    // On the monitor the pointer is on (where the tray menu was), at that monitor's scale
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    UINT dpi = 96, dummy;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dummy);

    Window win;
    win.dpi = dpi;
    win.seen = seen;
    // The frame of the other settings windows (no minimise or maximise box), as wide as the rows
    // and as tall as what it holds, which is measured once its font is made
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;

    // Pressing a shortcut in the window assigns it, so none may be carried out meanwhile
    UnregisterAll(window);
    instance = &win;
    HWND hwnd = CreateWindowExW(0, class_name, T(L"Lightswitch — Hotkeys"), style, mi.rcWork.left, mi.rcWork.top, win.ClientWidth(),
                                MulDiv(400, dpi, 96), nullptr, nullptr, g_module, nullptr);
    if (hwnd) {
        RECT frame = { 0, 0, win.ClientWidth(), win.Measure().height };
        AdjustWindowRectExForDpi(&frame, style, FALSE, 0, dpi);
        int w = frame.right - frame.left, h = frame.bottom - frame.top;
        SetWindowPos(hwnd, nullptr, (mi.rcWork.left + mi.rcWork.right - w) / 2, (mi.rcWork.top + mi.rcWork.bottom - h) / 2, w, h,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(hwnd);
        // (one row, the microphone's, is always there)
        SetFocus(win.Box(int(std::find(std::begin(win.shown), std::end(win.shown), true) - std::begin(win.shown))));

        modal::Scope scope;
        MSG msg;
        while (IsWindow(hwnd)) {
            BOOL r = GetMessageW(&msg, nullptr, 0, 0);
            if (r <= 0) {
                // The application is quitting: hand its WM_QUIT back to the main loop
                if (r == 0)
                    PostQuitMessage(static_cast<int>(msg.wParam));
                DestroyWindow(hwnd);
                break;
            }
            if (!IsDialogMessageW(hwnd, &msg) && !modal::DialogKey(msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            // A quit asked for meanwhile waits for this loop: it closes as if Close was pressed
            if (modal::QuitRequested() && IsWindow(hwnd))
                DestroyWindow(hwnd);
        }
    }
    instance = nullptr;
    RegisterAll(window);
}

} // namespace hotkeys
