// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "FirstRun.hpp"

#include "AppIds.h"
#include "ResourceIds.h"
#include "Settings.hpp"
#include "WindowParts.hpp"
#include "lighting/Log.hpp"

#include <commctrl.h>

#include <iterator>
#include <string>

namespace first_run {

enum
{
    BTN_OPEN = 100,
    BTN_SETUP = 101,
    BTN_CLOSE = 102,
};

Choice Show(HWND owner, bool first_time)
{
    const std::wstring name = app_ids::product;
    const std::wstring content = GuideText();
    const std::wstring title = first_time ? L"Welcome to " + name : name + L" quick guide";
    const std::wstring autostart_text = L"Start " + name + L" when I sign in";

    const TASKDIALOG_BUTTON buttons[] = {
        { BTN_OPEN, L"&Open Lightswitch" },
        { BTN_SETUP, L"&Choose lights…" },
        { BTN_CLOSE, L"C&lose" },
    };

    TASKDIALOGCONFIG cfg = { sizeof(cfg) };
    cfg.hwndParent = owner;
    cfg.hInstance = g_module;
    cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_USE_HICON_MAIN | TDF_SIZE_TO_CONTENT;
    cfg.hMainIcon = LoadIconW(g_module, MAKEINTRESOURCEW(ICO_PROGRAM));
    cfg.pszWindowTitle = name.c_str();
    cfg.pszMainInstruction = title.c_str();
    cfg.pszContent = content.c_str();
    cfg.pButtons = buttons;
    cfg.cButtons = UINT(std::size(buttons));
    cfg.nDefaultButton = BTN_OPEN;
    // Offered, never pre-ticked: ticked only when autostart is already on
    cfg.pszVerificationText = autostart_text.c_str();
    cfg.pszFooter = L"To see this again: right-click the icon, then Help and troubleshooting, Quick guide.";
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
        return Choice::Nothing;
    }
    bool autostart_after = checked != FALSE;
    if (autostart_after != autostart_before) {
        settings::SetStartAtSignIn(autostart_after);
        hdrlog::Write("Guide: autostart turned %s", autostart_after ? "on" : "off");
    }
    return button == BTN_OPEN ? Choice::OpenFlyout : button == BTN_SETUP ? Choice::ChooseLights : Choice::Nothing;
}

} // namespace first_run
