// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "FirstRun.hpp"

#include "AppIds.h"
#include "ResourceIds.h"
#include "Settings.hpp"
#include "WindowParts.hpp"
#include "lighting/Lighting.hpp"
#include "lighting/Log.hpp"

#include <commctrl.h>

#include <string>

namespace first_run {

enum
{
    BTN_LIGHTING = 100,
    BTN_SETUP = 101,
    BTN_CLOSE = 102,
};

void Show(HWND owner, bool first_time, lighting::Engine* engine, std::function<void()> open_setup, bool has_screen)
{
    const std::wstring name = app_ids::product;
    const bool lighting_off = engine && !engine->OutputsEnabled();
    const std::wstring content = name
        + L" runs in the notification area, next to the clock.\n\n"
          L"•  Click the icon to open the flyout with the HDR switch, a brightness slider for each display, and lighting. "
          L"Middle-click switches HDR. Right-click opens the menu.\n"
          L"•  Lighting stays as it is until you turn it on. The flyout's Lighting page lists the devices found, "
          L"grouped by type, each with its own switch. "
        + name
        + L" only controls the devices you turn on. It supports Windows Dynamic Lighting devices, hardware it has "
          L"built-in support for, and, if OpenRGB is installed, the devices OpenRGB supports (motherboard, memory, "
          L"graphics card, fans and strips).\n"
          L"•  Lighting turns off while the PC is locked, asleep or its displays are off. You can change this in "
          L"Settings in the menu, which also has hotkeys, scenes by time of day, and HDR for chosen programs.\n"
          L"•  When you quit, the devices go back to their own software.\n\n"
        + name
        + L" never runs with administrator rights. The optional memory temperatures and CPU fan speed for the Lian Li "
          L"Universal Screen's stats page (in the menu) use a small separate helper that asks for administrator rights once.";
    (void)has_screen; // (said on every PC: they are shown nowhere else)
    const std::wstring title = first_time ? L"Welcome to " + name : name + L" quick guide";
    const std::wstring autostart_text = L"Start " + name + L" when I sign in";

    TASKDIALOG_BUTTON buttons[3];
    UINT count = 0;
    // (no "turn lighting on" button any more: lighting is switched on device by device, on the
    // flyout's Lighting page or in Lighting setup)
    (void)lighting_off;
    buttons[count++] = { BTN_SETUP, L"Open the list of devices" };
    buttons[count++] = { BTN_CLOSE, L"Close" };

    TASKDIALOGCONFIG cfg = { sizeof(cfg) };
    cfg.hwndParent = owner;
    cfg.hInstance = g_module;
    cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_USE_HICON_MAIN | TDF_SIZE_TO_CONTENT;
    cfg.hMainIcon = LoadIconW(g_module, MAKEINTRESOURCEW(ICO_PROGRAM));
    cfg.pszWindowTitle = name.c_str();
    cfg.pszMainInstruction = title.c_str();
    cfg.pszContent = content.c_str();
    cfg.pButtons = buttons;
    cfg.cButtons = count;
    cfg.nDefaultButton = BTN_CLOSE;
    // Offered, never pre-ticked: ticked only when autostart is already on
    cfg.pszVerificationText = autostart_text.c_str();
    cfg.pszFooter = L"To see this guide again, choose “Quick guide…” in the icon's menu. The diagnostics log is there too.";
    cfg.cxWidth = 0;
    // The program's icon in the title bar, as the settings windows have it
    cfg.pfCallback = [](HWND hwnd, UINT note, WPARAM, LPARAM, LONG_PTR) -> HRESULT {
        if (note == TDN_CREATED)
            window_parts::ShowProgramIcon(hwnd);
        return S_OK;
    };
    bool autostart_before = settings::StartsAtSignIn();
    if (autostart_before)
        cfg.dwFlags |= TDF_VERIFICATION_FLAG_CHECKED;

    int button = 0;
    BOOL checked = FALSE;
    HRESULT hr = TaskDialogIndirect(&cfg, &button, nullptr, &checked);
    if (FAILED(hr)) {
        hdrlog::Write("Guide: TaskDialog failed (0x%08lx)", static_cast<unsigned long>(hr));
        MessageBoxW(owner, content.c_str(), name.c_str(), MB_OK | MB_ICONINFORMATION);
        return;
    }
    bool autostart_after = checked != FALSE;
    if (autostart_after != autostart_before) {
        settings::SetStartAtSignIn(autostart_after);
        hdrlog::Write("Guide: autostart turned %s", autostart_after ? "on" : "off");
    }
    if (button == BTN_LIGHTING && engine) {
        hdrlog::Write("Guide: lighting control turned on");
        engine->EnableOutputs();
    }
    if (button == BTN_SETUP && open_setup)
        open_setup();
}

} // namespace first_run
