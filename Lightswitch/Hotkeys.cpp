// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Hotkeys.hpp"

#include "AppIds.h"
#include "Modal.hpp"
#include "ResourceIds.h"
#include "Settings.hpp"
#include "Theme.hpp"
#include "WinBuild.h"
#include "lighting/Lighting.hpp"
#include "lighting/Log.hpp"

#include <commctrl.h>
#include <dwmapi.h>
#include <shellscalingapi.h>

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
    { L"HotkeyLightingOnOff", L"Lighting on / off", "lighting on / off", false },
    { L"HotkeyHdrOnOff", L"HDR on / off", "HDR on / off", false },
    { L"HotkeyNextScene", L"Next scene", "next scene", false },
    { L"HotkeyPreviousScene", L"Previous scene", "previous scene", false },
    { L"HotkeyBrighter", L"Lighting brighter", "lighting brighter", true },
    { L"HotkeyDimmer", L"Lighting dimmer", "lighting dimmer", true },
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
std::wstring KeyName(WORD key)
{
    BYTE vk = LOBYTE(key), mods = HIBYTE(key);
    std::wstring s;
    if (mods & HOTKEYF_CONTROL)
        s += L"Ctrl + ";
    if (mods & HOTKEYF_ALT)
        s += L"Alt + ";
    if (mods & HOTKEYF_SHIFT)
        s += L"Shift + ";
    if (vk >= VK_F1 && vk <= VK_F24)
        return s + L"F" + std::to_wstring(vk - VK_F1 + 1);
    wchar_t name[64] = {};
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    LONG param = LONG(scan << 16) | ((mods & HOTKEYF_EXT) ? (1L << 24) : 0L);
    if (scan && GetKeyNameTextW(param, name, int(std::size(name))) > 0)
        return s + name;
    return s + L"key " + std::to_wstring(vk);
}

//---------------------------------------------------------------------------------------------
// The Hotkeys window: one row per action (name, hotkey box, Clear, a note); every change is
// tried with Windows and stored at once

const wchar_t class_name[] = L"LightswitchHotkeys";

enum
{
    ID_INTRO = 500,
    ID_CLOSE,
    ID_ROWS = 600, ///< + 4 * row + one of the Part values
};

enum Part
{
    kLabel,
    kBox,
    kClear,
    kNote,
};

int RowId(int row, Part part)
{
    return ID_ROWS + 4 * row + part;
}

struct Window
{
    HWND hwnd = nullptr;
    HWND focus = nullptr; ///< where the focus goes back to when the window is activated again
    HFONT font = nullptr;
    UINT dpi = 96;
    bool filling = false;
    WORD keys[kCount] = {};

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

    void Note(int row, const std::wstring& text) { SetDlgItemTextW(hwnd, RowId(row, kNote), text.c_str()); }

    void Create()
    {
        NONCLIENTMETRICSW ncm = { sizeof(ncm) };
        SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
        font = CreateFontIndirectW(&ncm.lfMessageFont);
        Child(L"STATIC",
              L"Click a box and press the keys. Use Ctrl or Alt with a key; F13 to F24 also work on their own. "
              L"The shortcuts work in every program while Lightswitch runs.",
              0, ID_INTRO);
        // Created in tab order: each row's box, then its Clear button
        for (int i = 0; i < kCount; i++) {
            Child(L"STATIC", kActions[i].label, SS_CENTERIMAGE, RowId(i, kLabel));
            Child(HOTKEY_CLASSW, L"", WS_TABSTOP, RowId(i, kBox), WS_EX_CLIENTEDGE);
            Child(WC_BUTTONW, L"Clear", BS_PUSHBUTTON | WS_TABSTOP, RowId(i, kClear));
            Child(L"STATIC", L"", 0, RowId(i, kNote));
            keys[i] = Load(i);
            Put(i, keys[i]);
        }
        Child(WC_BUTTONW, L"Close", BS_DEFPUSHBUTTON | WS_TABSTOP, ID_CLOSE);
    }

    void Layout()
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right, m = Scale(12), row = Scale(26), pitch = Scale(36), gap = Scale(8);
        MoveWindow(GetDlgItem(hwnd, ID_INTRO), m, m, w - 2 * m, Scale(36), TRUE);
        int y = m + Scale(46);
        int label_w = Scale(130), box_w = Scale(180), clear_w = Scale(70);
        for (int i = 0; i < kCount; i++, y += pitch) {
            int x = m;
            MoveWindow(GetDlgItem(hwnd, RowId(i, kLabel)), x, y, label_w, row, TRUE);
            x += label_w + gap;
            MoveWindow(Box(i), x, y, box_w, row, TRUE);
            x += box_w + gap;
            MoveWindow(GetDlgItem(hwnd, RowId(i, kClear)), x, y, clear_w, row, TRUE);
            x += clear_w + gap;
            // Two lines fit beside the row
            MoveWindow(GetDlgItem(hwnd, RowId(i, kNote)), x, y - Scale(2), w - m - x, pitch - Scale(4), TRUE);
        }
        y += gap;
        MoveWindow(GetDlgItem(hwnd, ID_CLOSE), w - m - Scale(90), y, Scale(90), row, TRUE);
    }

    /// The client height Layout needs
    int ClientHeight() const { return Scale(12) + Scale(46) + kCount * Scale(36) + Scale(8) + Scale(26) + Scale(12); }

    /// Why `key` can't be the shortcut for row `row`, or empty
    std::wstring Problem(int row, WORD key) const
    {
        if (!Allowed(key))
            return L"Add Ctrl or Alt: without them the key is needed for typing.";
        for (int i = 0; i < kCount; i++)
            if (i != row && keys[i] == key)
                return std::wstring(L"Already the shortcut for ") + kActions[i].label + L".";
        // Tried with Windows first: one another program holds is refused there
        if (!RegisterHotKey(hwnd, kTestId, Modifiers(key, kActions[row].repeats), LOBYTE(key))) {
            if (GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED)
                return L"Another program uses " + KeyName(key) + L" already.";
            return L"Windows refused " + KeyName(key) + L".";
        }
        UnregisterHotKey(hwnd, kTestId);
        return {};
    }

    void Changed(int row)
    {
        WORD key = WORD(SendMessageW(Box(row), HKM_GETHOTKEY, 0, 0));
        if (key == keys[row]) {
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
            int row = (id - ID_ROWS) / 4;
            Part part = Part((id - ID_ROWS) % 4);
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
                          KeyName(key).c_str(), kActions[i].log, GetLastError());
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

bool StepScene(lighting::Engine& engine, int direction)
{
    std::vector<std::wstring> names = engine.ListPresets();
    if (names.empty())
        return false;
    int n = int(names.size()), at = -1;
    for (int i = 0; i < n; i++)
        if (_wcsicmp(names[i].c_str(), last_scene.c_str()) == 0)
            at = i;
    // The first step starts at either end of the list
    int next = at < 0 ? (direction > 0 ? 0 : n - 1) : ((at + direction) % n + n) % n;
    last_scene = names[next];
    return engine.ApplyPreset(names[next]);
}

void Show(HWND window)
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
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT frame = { 0, 0, MulDiv(680, dpi, 96), win.ClientHeight() };
    AdjustWindowRectExForDpi(&frame, style, FALSE, 0, dpi);
    int w = frame.right - frame.left, h = frame.bottom - frame.top;
    int x = (mi.rcWork.left + mi.rcWork.right - w) / 2, y = (mi.rcWork.top + mi.rcWork.bottom - h) / 2;

    // Pressing a shortcut in the window assigns it, so none may be carried out meanwhile
    UnregisterAll(window);
    instance = &win;
    HWND hwnd = CreateWindowExW(0, class_name, L"Lightswitch — Hotkeys", style, x, y, w, h, nullptr, nullptr, g_module, nullptr);
    if (hwnd) {
        BOOL dark = theme::IsSystemDark();
        // DWMWA_USE_IMMERSIVE_DARK_MODE is 20 from Windows 10 20H1 (build 19041), 19 before
        DWORD dark_attribute = winbuild::Current() >= winbuild::Win10_2004 ? 20 : 19;
        DwmSetWindowAttribute(hwnd, dark_attribute, &dark, sizeof(dark));
        ShowWindow(hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(hwnd);
        SetFocus(win.Box(0));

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
            if (!IsDialogMessageW(hwnd, &msg)) {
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
