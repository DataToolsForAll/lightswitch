// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "Tray.hpp"

#include "ResourceIds.h"
#include "Settings.hpp"
#include "Theme.hpp"

#include <algorithm>
#include <cwchar>
#include <string>

#include <commctrl.h>
#include <shellscalingapi.h>

namespace {

/// The program has one icon, so its number within the window is fixed
constexpr UINT kIconNumber = 1;
/// How often to try again while there is no notification area to add the icon to
constexpr UINT kRetryMs = 5000;

/// Copies text into one of NOTIFYICONDATAW's fixed arrays, cut to fit and always terminated
template<size_t Capacity> void Fill(wchar_t (&field)[Capacity], std::wstring_view text)
{
    size_t count = std::min(text.size(), Capacity - 1);
    std::wmemcpy(field, text.data(), count);
    field[count] = L'\0';
}

/// The DPI of the monitor the taskbar is on: notification icons are drawn for that
UINT TaskbarDpi()
{
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    HMONITOR monitor = taskbar ? MonitorFromWindow(taskbar, MONITOR_DEFAULTTOPRIMARY)
                               : MonitorFromPoint(POINT {}, MONITOR_DEFAULTTOPRIMARY);
    UINT x = 0, y = 0;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y)) || x == 0)
        return GetDpiForSystem();
    return x;
}

} // namespace

Tray::Tray(const Wiring& wiring_)
    : wiring(wiring_)
{
    // Explorer broadcasts this registered message when it (and so the taskbar) starts again
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    menu_resource = LoadMenuW(g_module, MAKEINTRESOURCEW(MENU_TRAY));
    menu = menu_resource ? GetSubMenu(menu_resource, 0) : nullptr;
    light_glyph = theme::TaskbarNeedsLightIcons();
    theme::MatchMenusToTaskbar(light_glyph);
}

Tray::~Tray()
{
    Hide();
    if (glyph)
        DestroyIcon(glyph);
    if (menu_resource)
        DestroyMenu(menu_resource);
}

NOTIFYICONDATAW Tray::Base() const
{
    NOTIFYICONDATAW data {};
    data.cbSize = sizeof(data);
    data.hWnd = wiring.window;
    data.uID = kIconNumber;
    // NIF_SHOWTIP: with version 4 the shell shows the standard tooltip only when asked to
    data.uFlags = NIF_MESSAGE | NIF_SHOWTIP;
    data.uCallbackMessage = wiring.callback_message;
    return data;
}

bool Tray::Send(DWORD message, NOTIFYICONDATAW& data) const
{
    if (Shell_NotifyIconW(message, &data))
        return true;
    // Not worth the log (it happens whenever Explorer is down); visible in a debugger
    wchar_t line[96];
    std::swprintf(line, std::size(line), L"Lightswitch tray: shell refused message %lu\n", static_cast<unsigned long>(message));
    OutputDebugStringW(line);
    return false;
}

void Tray::LoadGlyph()
{
    // Exactly the size the taskbar draws at, so the shell never scales it (and blurs it)
    glyph_dpi = TaskbarDpi();
    int width = GetSystemMetricsForDpi(SM_CXSMICON, glyph_dpi);
    int height = GetSystemMetricsForDpi(SM_CYSMICON, glyph_dpi);
    HICON fresh = nullptr;
    int which = hdr_on ? (light_glyph ? ICO_TRAY_HDR_ON_DARK : ICO_TRAY_HDR_ON_LIGHT)
                       : (light_glyph ? ICO_TRAY_HDR_OFF_DARK : ICO_TRAY_HDR_OFF_LIGHT);
    LoadIconWithScaleDown(g_module, MAKEINTRESOURCEW(which), width, height, &fresh);
    if (glyph)
        DestroyIcon(glyph); // the shell keeps its own copy of whatever it was given
    glyph = fresh;
}

bool Tray::AddToShell()
{
    LoadGlyph();
    NOTIFYICONDATAW data = Base();
    data.uFlags |= NIF_ICON | NIF_TIP;
    data.hIcon = glyph;
    Fill(data.szTip, tip);
    // An icon of ours can still be there (a copy that crashed): then it is taken over as it is
    shown = Send(NIM_ADD, data) || Send(NIM_MODIFY, data);
    if (!shown)
        return false;
    // Version 4: richer callbacks (NIN_SELECT, NIN_KEYSELECT, the cursor position in wParam)
    NOTIFYICONDATAW version = Base();
    version.uVersion = NOTIFYICON_VERSION_4;
    Send(NIM_SETVERSION, version);
    return true;
}

void Tray::ArmRetry()
{
    SetTimer(wiring.window, wiring.retry_timer, kRetryMs, nullptr);
}

void Tray::Show(std::wstring_view tooltip)
{
    tip = tooltip;
    want_shown = true;
    if (!AddToShell())
        ArmRetry();
}

void Tray::Hide()
{
    want_shown = false;
    KillTimer(wiring.window, wiring.retry_timer);
    if (!shown)
        return;
    NOTIFYICONDATAW data = Base();
    Send(NIM_DELETE, data);
    shown = false;
}

void Tray::SetTooltip(std::wstring_view tooltip)
{
    if (tooltip == tip)
        return;
    tip = tooltip;
    if (!shown)
        return;
    NOTIFYICONDATAW data = Base();
    data.uFlags |= NIF_TIP;
    Fill(data.szTip, tip);
    Send(NIM_MODIFY, data);
}

void Tray::Notify(std::wstring_view title, std::wstring_view text, DWORD kind)
{
    if (!shown)
        return;
    NOTIFYICONDATAW data = Base();
    // NIF_REALTIME: a balloon that can't be shown now is dropped, not queued for later
    data.uFlags |= NIF_INFO | NIF_REALTIME;
    Fill(data.szInfoTitle, title);
    Fill(data.szInfo, text);
    data.dwInfoFlags = kind;
    Send(NIM_MODIFY, data);
}

std::optional<RECT> Tray::Bounds() const
{
    if (!shown)
        return std::nullopt;
    NOTIFYICONIDENTIFIER which {};
    which.cbSize = sizeof(which);
    which.hWnd = wiring.window;
    which.uID = kIconNumber;
    RECT area {};
    if (FAILED(Shell_NotifyIconGetRect(&which, &area)))
        return std::nullopt;
    return area;
}

void Tray::ReturnFocus()
{
    if (!shown)
        return;
    NOTIFYICONDATAW data = Base();
    Send(NIM_SETFOCUS, data);
}

void Tray::SetHdrOn(bool on)
{
    if (on == hdr_on)
        return;
    hdr_on = on;
    LoadGlyph();
    if (shown) {
        NOTIFYICONDATAW data = Base();
        data.uFlags |= NIF_ICON;
        data.hIcon = glyph;
        Send(NIM_MODIFY, data);
    }
}

void Tray::FollowTaskbarLook()
{
    bool light = theme::TaskbarNeedsLightIcons();
    if (light == light_glyph) {
        FollowTaskbarDpi();
        return;
    }
    light_glyph = light;
    theme::MatchMenusToTaskbar(light_glyph);
    LoadGlyph();
    if (shown) {
        NOTIFYICONDATAW data = Base();
        data.uFlags |= NIF_ICON;
        data.hIcon = glyph;
        Send(NIM_MODIFY, data);
    }
}

void Tray::FollowTaskbarDpi()
{
    if (TaskbarDpi() == glyph_dpi)
        return;
    LoadGlyph();
    if (shown) {
        NOTIFYICONDATAW data = Base();
        data.uFlags |= NIF_ICON;
        data.hIcon = glyph;
        Send(NIM_MODIFY, data);
    }
}

bool Tray::Handles(UINT message, WPARAM wparam)
{
    if (message == WM_TIMER && wparam == wiring.retry_timer) {
        if (shown || !want_shown || AddToShell())
            KillTimer(wiring.window, wiring.retry_timer);
        return true;
    }
    if (taskbar_created != 0 && message == taskbar_created) {
        // The old icon went with the old Explorer; the new one has never seen ours
        KillTimer(wiring.window, wiring.retry_timer);
        shown = false;
        if (want_shown && !AddToShell())
            ArmRetry();
        return true;
    }
    return false;
}

UINT Tray::Track(HMENU popup, HWND owner, POINT at, Anchor anchor)
{
    // A menu whose owner is not in the foreground does not close when the user clicks elsewhere
    SetForegroundWindow(owner);

    UINT flags = TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY;
    switch (anchor) {
    case Anchor::AtPoint: {
        bool right_to_left = GetSystemMetrics(SM_MENUDROPALIGNMENT) != 0;
        flags |= right_to_left ? TPM_RIGHTALIGN | TPM_HORNEGANIMATION : TPM_LEFTALIGN | TPM_HORPOSANIMATION;
        break;
    }
    case Anchor::AbovePoint:
        flags |= TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_VERNEGANIMATION;
        break;
    case Anchor::BelowPoint:
        flags |= TPM_LEFTALIGN | TPM_TOPALIGN;
        break;
    }
    UINT command = UINT(TrackPopupMenuEx(popup, flags, at.x, at.y, owner, nullptr));
    // Microsoft's advice for menus of notification icons: a message to the owner afterwards, so
    // the menu works again the next time it is opened
    PostMessageW(owner, WM_NULL, 0, 0);
    return command;
}

namespace tray_menu {

namespace {

/// The submenu of `menu` that holds this command, or none
HMENU SubmenuWith(HMENU menu, UINT command)
{
    for (int i = 0, n = GetMenuItemCount(menu); i < n; i++) {
        HMENU sub = GetSubMenu(menu, i);
        if (sub && GetMenuState(sub, command, MF_BYCOMMAND) != UINT(-1))
            return sub;
    }
    return nullptr;
}

/// Appends a copy of each of `from`'s items (text, command, state; separators) to `to`
void AppendCopies(HMENU to, HMENU from)
{
    for (int i = 0, n = GetMenuItemCount(from); i < n; i++) {
        wchar_t text[256] = {};
        MENUITEMINFOW item {};
        item.cbSize = sizeof(item);
        item.fMask = MIIM_FTYPE | MIIM_ID | MIIM_STATE | MIIM_STRING;
        item.dwTypeData = text;
        item.cch = UINT(std::size(text));
        if (!GetMenuItemInfoW(from, UINT(i), TRUE, &item))
            continue;
        item.fMask = MIIM_FTYPE | MIIM_ID | MIIM_STATE | ((item.fType & MFT_SEPARATOR) ? 0u : MIIM_STRING);
        item.dwTypeData = text;
        InsertMenuItemW(to, UINT(GetMenuItemCount(to)), TRUE, &item);
    }
}

void AppendSeparator(HMENU menu)
{
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
}

} // namespace

HMENU BuildSettings(HMENU tray_menu)
{
    if (!tray_menu)
        return nullptr;
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return nullptr;
    if (HMENU settings = SubmenuWith(tray_menu, CMD_HOTKEYS)) {
        AppendCopies(menu, settings);
        AppendSeparator(menu);
    }
    if (HMENU help = SubmenuWith(tray_menu, CMD_GUIDE)) {
        AppendCopies(menu, help);
        AppendSeparator(menu);
    }
    wchar_t quit[128] = {};
    GetMenuStringW(tray_menu, CMD_QUIT, quit, int(std::size(quit)), MF_BYCOMMAND);
    AppendMenuW(menu, MF_STRING, CMD_QUIT, quit);
    return menu;
}

void FillSettings(HMENU menu, bool helper_busy)
{
    auto tick = [menu](UINT id, bool on) { CheckMenuItem(menu, id, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED)); };
    tick(CMD_SIGN_IN_START, settings::StartsAtSignIn());
    tick(CMD_BACKLIGHT_IN_HDR, settings::GetBacklightInHdr());
    tick(CMD_AUTO_DARK, settings::GetAutoDark());

    // A menu item's text and state in one call (SetMenuItemInfoW copies the text)
    auto set_item = [menu](UINT id, std::wstring text, UINT state) {
        MENUITEMINFOW item {};
        item.cbSize = sizeof(item);
        item.fMask = MIIM_STRING | MIIM_STATE;
        item.fState = state;
        item.dwTypeData = text.data();
        SetMenuItemInfoW(menu, id, FALSE, &item);
    };

    // Memory temperatures and the CPU fan come from the helper installed beside this program;
    // where there is none, or it can't be trusted, the item is greyed and says why
    switch (settings::SensorHelperAvailability()) {
    case settings::SensorHelper::Available:
        set_item(CMD_MEMORY_TEMPS, L"Memory &temperatures and CPU fan (asks for administrator rights)",
                 (settings::MemorySensorsInstalled() ? MFS_CHECKED : MFS_UNCHECKED) | (helper_busy ? MFS_DISABLED : 0u));
        break;
    case settings::SensorHelper::Missing:
        set_item(CMD_MEMORY_TEMPS, L"Memory temperatures and CPU fan: not in the portable version (use the installer)", MFS_DISABLED);
        break;
    case settings::SensorHelper::Untrusted:
        set_item(CMD_MEMORY_TEMPS, L"Memory temperatures and CPU fan: off, the program folder can be changed by non-administrators",
                 MFS_DISABLED);
        break;
    }
}

void AddStatsPage(HMENU menu)
{
    if (GetMenuState(menu, CMD_SCREEN_STATS, MF_BYCOMMAND) == UINT(-1))
        InsertMenuW(menu, CMD_HDR_PROGRAMS, MF_BYCOMMAND | MF_STRING, CMD_SCREEN_STATS, L"St&ats page…");
}

void RemoveStatsPage(HMENU menu)
{
    DeleteMenu(menu, CMD_SCREEN_STATS, MF_BYCOMMAND);
}

} // namespace tray_menu
