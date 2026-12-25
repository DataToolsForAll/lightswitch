// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "About.hpp"

#include "AppIds.h"
#include "Lang.hpp"
#include "ShellRun.hpp"
#include "UpdateWindow.hpp"
#include "lighting/Log.hpp"

namespace about {

namespace {

enum
{
    BTN_CLOSE = 100,
    LINK_MAKER,
};

} // namespace

info_window::Page AboutPage()
{
    info_window::Page page;
    page.icon = true;
    page.heading = lang::Fill(T(L"Lightswitch %1"), { update::Wide(update_window::OwnVersion().Text()) }); // lang: %1 is the version
    page.text = T(L"HDR, brightness, sound and RGB lighting from one icon by the clock.");
    page.small_print = T(L"Free software under the GNU General Public License, version 3 or later. It comes with no warranty.");
    page.link = { LINK_MAKER, T(L"Built by Overbuilt Works") };
    page.buttons = { { BTN_CLOSE, T(L"Close") } };
    page.closes = BTN_CLOSE;
    return page;
}

void Show(HWND owner)
{
    // Asked for again while it is open: that one comes to the front
    static HWND open = nullptr;
    if (open) {
        SetForegroundWindow(open);
        return;
    }
    info_window::Window window;
    if (!window.Create(T(L"About Lightswitch"), 400, owner && IsWindowVisible(owner) ? owner : nullptr))
        return;
    window.on_press = [](int id) {
        if (id != LINK_MAKER)
            return true;
        if (!shell_run::OpenAsUser(app_ids::web_home))
            hdrlog::Write("About: the browser couldn't be opened");
        return false;
    };
    window.Set(AboutPage());
    open = window.Handle();
    window.Run();
    open = nullptr;
}

} // namespace about
