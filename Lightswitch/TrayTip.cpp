// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "TrayTip.hpp"

#include <algorithm>

#include <commctrl.h>
#include <shellscalingapi.h>
#include <uxtheme.h>


TrayTip::TrayTip(HWND owner_window) : owner(owner_window) {}

TrayTip::~TrayTip()
{
    if (tip)
        DestroyWindow(tip);
}

void TrayTip::Create()
{
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);
    tip = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TRANSPARENT, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                          CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, owner, nullptr, g_module, nullptr);
    if (!tip)
        return;
    // A tracking tool: shown and placed only when told, never by the pointer
    TOOLINFOW tool = {};
    tool.cbSize = TTTOOLINFOW_V1_SIZE;
    tool.uFlags = TTF_TRACK | TTF_ABSOLUTE;
    tool.hwnd = owner;
    tool.uId = 1;
    tool.lpszText = const_cast<wchar_t*>(L"");
    SendMessageW(tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    // (a width limit is what lets the text break at '\n')
    SendMessageW(tip, TTM_SETMAXTIPWIDTH, 0, 1200);
}

void TrayTip::Show(std::wstring_view new_text, const RECT& icon, bool dark)
{
    if (!tip)
        Create();
    if (!tip)
        return;
    if (theme != (dark ? 1 : 0)) {
        theme = dark ? 1 : 0;
        SetWindowTheme(tip, dark ? L"DarkMode_Explorer" : nullptr, nullptr);
    }
    if (shown && new_text == text)
        return;
    text = new_text;
    TOOLINFOW tool = {};
    tool.cbSize = TTTOOLINFOW_V1_SIZE;
    tool.hwnd = owner;
    tool.uId = 1;
    tool.lpszText = text.data();
    SendMessageW(tip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
    if (!shown) {
        // Where it goes is worked out from the icon once, when it appears
        POINT centre = { (icon.left + icon.right) / 2, (icon.top + icon.bottom) / 2 };
        HMONITOR monitor = MonitorFromPoint(centre, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(monitor, &mi);
        const RECT& work = mi.rcWork;
        UINT dpi = 96, dpi_y = 96;
        if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &dpi_y)))
            dpi = 96;
        int gap = MulDiv(8, int(dpi), 96);
        // The taskbar's side: where the icon lies outside the work area. Off the taskbar (the
        // overflow menu of hidden icons): above it, as on a bottom taskbar. The tip clears the
        // taskbar as well as the icon.
        if (icon.bottom <= work.top + 1) {
            side = Side::Below;
            anchor = { centre.x, std::max(icon.bottom, work.top) + gap };
        } else if (icon.left >= work.right - 1) {
            side = Side::Left;
            anchor = { std::min(icon.left, work.right) - gap, centre.y };
        } else if (icon.right <= work.left + 1) {
            side = Side::Right;
            anchor = { std::max(icon.right, work.left) + gap, centre.y };
        } else {
            side = Side::Above;
            anchor = { centre.x, (icon.top >= work.bottom - 1 ? std::min(icon.top, work.bottom) : icon.top) - gap };
        }
    }
    Place(icon);
    if (!shown) {
        TOOLINFOW tool_id = {};
        tool_id.cbSize = TTTOOLINFOW_V1_SIZE;
        tool_id.hwnd = owner;
        tool_id.uId = 1;
        SendMessageW(tip, TTM_TRACKACTIVATE, TRUE, reinterpret_cast<LPARAM>(&tool_id));
        shown = true;
        // (placed again now that it is up: its size is only sure once shown)
        Place(icon);
    }
}

/// Puts it by the anchor: centred along the taskbar, its edge that faces the icon at the anchor,
/// kept on the monitor
void TrayTip::Place(const RECT& icon)
{
    TOOLINFOW tool = {};
    tool.cbSize = TTTOOLINFOW_V1_SIZE;
    tool.hwnd = owner;
    tool.uId = 1;
    LRESULT size = SendMessageW(tip, TTM_GETBUBBLESIZE, 0, reinterpret_cast<LPARAM>(&tool));
    int width = LOWORD(size), height = HIWORD(size);
    int x = 0, y = 0;
    switch (side) {
    case Side::Above: x = anchor.x - width / 2; y = anchor.y - height; break;
    case Side::Below: x = anchor.x - width / 2; y = anchor.y; break;
    case Side::Left: x = anchor.x - width; y = anchor.y - height / 2; break;
    case Side::Right: x = anchor.x; y = anchor.y - height / 2; break;
    }
    MONITORINFO mi = { sizeof(mi) };
    POINT centre = { (icon.left + icon.right) / 2, (icon.top + icon.bottom) / 2 };
    GetMonitorInfoW(MonitorFromPoint(centre, MONITOR_DEFAULTTONEAREST), &mi);
    x = std::clamp(x, int(mi.rcMonitor.left), std::max(int(mi.rcMonitor.left), int(mi.rcMonitor.right) - width));
    y = std::clamp(y, int(mi.rcMonitor.top), std::max(int(mi.rcMonitor.top), int(mi.rcMonitor.bottom) - height));
    SendMessageW(tip, TTM_TRACKPOSITION, 0, MAKELPARAM(static_cast<WORD>(static_cast<SHORT>(x)), static_cast<WORD>(static_cast<SHORT>(y))));
}

void TrayTip::Hide()
{
    if (!tip || !shown)
        return;
    TOOLINFOW tool = {};
    tool.cbSize = TTTOOLINFOW_V1_SIZE;
    tool.hwnd = owner;
    tool.uId = 1;
    SendMessageW(tip, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&tool));
    shown = false;
    text.clear();
}
