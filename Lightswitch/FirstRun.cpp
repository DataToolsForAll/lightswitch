// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "FirstRun.hpp"

#include "AppIds.h"
#include "Lang.hpp"
#include "Settings.hpp"
#include "lighting/Log.hpp"

#include <string>

namespace first_run {

enum
{
    BTN_OPEN = 100,
    BTN_SETUP,
    BTN_CLOSE,
    CHK_AUTOSTART,
    CHK_TELL,
};

constexpr int kWidth = 500;

info_window::Page GuidePage(bool first_time, bool starts_at_sign_in, bool tells_of_versions, bool hdr)
{
    info_window::Page page;
    page.icon = true;
    page.heading = first_time ? T(L"Welcome to Lightswitch") : T(L"Lightswitch quick guide");
    page.text = GuideText(hdr);
    page.small_print = T(L"To see this again: right-click the icon, then Help and troubleshooting, Quick guide."); // lang: the names are those in the menu
    // Offered, never pre-ticked: ticked only when they are on already
    page.choices = {
        { CHK_AUTOSTART, T(L"&Start Lightswitch when I sign in"), starts_at_sign_in }, // lang: menu welcome
        { CHK_TELL, T(L"&Tell me about new versions (asks GitHub once a week)"), tells_of_versions }, // lang: menu welcome
    };
    page.buttons = {
        { BTN_OPEN, T(L"&Open Lightswitch") },   // lang: a button; menu welcome
        { BTN_SETUP, T(L"&Choose lights…") }, // lang: a button: opens Lighting setup; menu welcome
        { BTN_CLOSE, T(L"C&lose") },         // lang: a button; menu welcome
    };
    page.closes = BTN_CLOSE;
    return page;
}

Choice Show(HWND owner, bool first_time, bool hdr)
{
    // Asked for again while it is open: that one comes to the front
    static HWND open = nullptr;
    if (open) {
        SetForegroundWindow(open);
        return Choice::Nothing;
    }
    bool autostart_before = settings::StartsAtSignIn(), tell_before = settings::GetTellVersions();
    info_window::Window window;
    if (!window.Create(app_ids::product, kWidth)) {
        hdrlog::Write("Guide: its window can't be made (error %lu)", GetLastError());
        MessageBoxW(owner, GuideText(hdr).c_str(), app_ids::product, MB_OK | MB_ICONINFORMATION);
        return Choice::Nothing;
    }
    int button = 0;
    bool autostart = autostart_before, tell = tell_before;
    window.on_press = [&](int id) {
        autostart = window.Ticked(CHK_AUTOSTART);
        tell = window.Ticked(CHK_TELL);
        if (id == CHK_AUTOSTART || id == CHK_TELL)
            return false;
        button = id;
        return true;
    };
    window.Set(GuidePage(first_time, autostart_before, tell_before, hdr));
    open = window.Handle();
    window.Run();
    open = nullptr;
    if (autostart != autostart_before) {
        settings::SetStartAtSignIn(autostart);
        hdrlog::Write("Guide: autostart turned %s", autostart ? "on" : "off");
    }
    if (tell != tell_before)
        settings::SetTellVersions(tell); // (App.cpp passes it on to the weekly look)
    return button == BTN_OPEN ? Choice::OpenFlyout : button == BTN_SETUP ? Choice::ChooseLights : Choice::Nothing;
}

} // namespace first_run
