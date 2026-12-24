// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Menus.hpp"

#include "Lang.hpp"
#include "ResourceIds.h"
#include "Tray.hpp"

#include <algorithm>
#include <iterator>

namespace menus {

using availability::State;

namespace {

/// Appends a copy of each of `from`'s items to `to`, submenus and all
void AppendCopies(HMENU to, HMENU from)
{
    for (int i = 0, n = GetMenuItemCount(from); i < n; i++) {
        wchar_t text[256] = {};
        MENUITEMINFOW item {};
        item.cbSize = sizeof(item);
        item.fMask = MIIM_FTYPE | MIIM_ID | MIIM_STATE | MIIM_STRING | MIIM_SUBMENU;
        item.dwTypeData = text;
        item.cch = UINT(std::size(text));
        if (!GetMenuItemInfoW(from, UINT(i), TRUE, &item))
            continue;
        item.fMask = MIIM_FTYPE | MIIM_ID | MIIM_STATE | ((item.fType & MFT_SEPARATOR) ? 0u : MIIM_STRING);
        if (item.hSubMenu) {
            HMENU copy = CreatePopupMenu();
            AppendCopies(copy, item.hSubMenu);
            item.hSubMenu = copy;
            item.fMask |= MIIM_SUBMENU;
        }
        item.dwTypeData = text;
        InsertMenuItemW(to, UINT(GetMenuItemCount(to)), TRUE, &item);
    }
}

bool Has(HMENU menu, UINT command)
{
    return GetMenuState(menu, command, MF_BYCOMMAND) != UINT(-1);
}

/// The place in `menu` of the submenu that holds this command somewhere; -1: none does
int PlaceOfSubmenuWith(HMENU menu, UINT command)
{
    for (int i = 0, n = GetMenuItemCount(menu); i < n; i++)
        if (HMENU sub = GetSubMenu(menu, i); sub && Has(sub, command))
            return i;
    return -1;
}

bool IsSeparator(HMENU menu, int at)
{
    MENUITEMINFOW item {};
    item.cbSize = sizeof(item);
    item.fMask = MIIM_FTYPE;
    return GetMenuItemInfoW(menu, UINT(at), TRUE, &item) && (item.fType & MFT_SEPARATOR);
}

/// After items were taken out: no submenu without items, no separator first, last or after another
void Tidy(HMENU menu)
{
    for (int i = GetMenuItemCount(menu) - 1; i >= 0; i--)
        if (HMENU sub = GetSubMenu(menu, i)) {
            Tidy(sub);
            if (GetMenuItemCount(sub) == 0)
                DeleteMenu(menu, UINT(i), MF_BYPOSITION);
        }
    for (int i = GetMenuItemCount(menu) - 1; i >= 0; i--)
        if (IsSeparator(menu, i) && (i == 0 || i == GetMenuItemCount(menu) - 1 || IsSeparator(menu, i - 1)))
            DeleteMenu(menu, UINT(i), MF_BYPOSITION);
}

void SetItem(HMENU menu, UINT command, std::wstring text, UINT state)
{
    MENUITEMINFOW item {};
    item.cbSize = sizeof(item);
    item.fMask = MIIM_STRING | MIIM_STATE; // (SetMenuItemInfoW copies the text)
    item.fState = state;
    item.dwTypeData = text.data();
    SetMenuItemInfoW(menu, command, FALSE, &item);
}

/// The items as this PC and the stored settings have them
void Fit(HMENU menu, const Shape& shape)
{
    auto drop = [menu](UINT command) { DeleteMenu(menu, command, MF_BYCOMMAND); };

    if (shape.hdr == State::Never) {
        drop(CMD_HDR);
        drop(CMD_HDR_PROGRAMS);
        drop(CMD_BACKLIGHT_IN_HDR);
    } else if (shape.hdr == State::Away) {
        SetItem(menu, CMD_HDR, T(L"Use &HDR: the HDR display is off or not connected"), MFS_DISABLED); // lang: menu tray; place hdr
    } else {
        CheckMenuItem(menu, CMD_HDR, MF_BYCOMMAND | (shape.hdr_on ? MF_CHECKED : MF_UNCHECKED));
        EnableMenuItem(menu, CMD_HDR, MF_BYCOMMAND | (shape.hdr_switching ? MF_GRAYED : MF_ENABLED));
    }

    if (!shape.monitors)
        drop(CMD_MONITORS);
    else if (shape.monitors_off)
        SetItem(menu, CMD_MONITORS, T(L"Turn the &monitors on"), MFS_ENABLED); // lang: menu tray; place monitors

    if (shape.screen == State::Never)
        drop(CMD_SCREEN_STATS);
    else if (shape.screen == State::Away)
        SetItem(menu, CMD_SCREEN_STATS, T(L"St&ats page: the Universal Screen isn't connected"), MFS_DISABLED); // lang: menu settings; place stats

    // (Lighting setup stays: it is where devices are looked for)
    if (shape.lights == State::Never) {
        drop(CMD_AUTO_DARK);
        drop(CMD_MONITOR_DARK);
        if (!shape.lighting_has_icon)
            drop(CMD_LIGHTING_TRAY);
    }
    // The sensor helper's readings are for the lighting (Heat) and the Universal Screen
    if (shape.sensors_missing || (shape.lights == State::Never && shape.screen == State::Never && !shape.sensors_on && !shape.fans))
        drop(CMD_MEMORY_TEMPS);

    tray_menu::FillSettings(menu, shape.helper_busy, shape.lights != State::Never);
}

/// "Not available on this PC", or null when there is nothing to list
HMENU MissingMenu(const Shape& shape)
{
    const auto missing = NotAvailable(shape);
    if (missing.empty())
        return nullptr;
    HMENU menu = CreatePopupMenu();
    for (const Missing& m : missing)
        AppendMenuW(menu, MF_STRING, m.command, m.row.c_str());
    return menu;
}

void AppendMissing(HMENU to, const Shape& shape)
{
    if (HMENU missing = MissingMenu(shape))
        AppendMenuW(to, MF_POPUP, reinterpret_cast<UINT_PTR>(missing), T(L"&Not available on this PC")); // lang: menu settings
}

} // namespace

std::vector<Missing> NotAvailable(const Shape& shape)
{
    std::vector<Missing> list;
    if (shape.hdr == State::Never)
        // lang: menu not available
        list.push_back({ CMD_MISSING_HDR, T(L"&HDR: no display with HDR found (some have it switched off in their own menu)"),
                         T(L"Windows hasn't reported a display with HDR on this PC.\n\n"
                           L"Many monitors have HDR switched off in their own menu. Switch it on there, then choose Redetect on the "
                           L"Display page.\n\n"
                           L"Use HDR, HDR for programs and Monitor backlight while HDR is on then appear in the menu, and the HDR switch "
                           L"in the window.") });
    if (!shape.night_light)
        // lang: menu not available
        list.push_back({ CMD_MISSING_NIGHT, T(L"&Night light: Windows' setting can't be read"),
                         T(L"Lightswitch couldn't read Windows' Night light setting, so its switch is left out.\n\n"
                           L"If Night light was never used on this PC, switch it on once in Windows' Settings, under System, Display. The "
                           L"switch then appears in the window. If it doesn't, Windows can't use Night light with this display or "
                           L"graphics driver, or keeps the setting in a way this version of Lightswitch doesn't know.") });
    if (shape.lighting && shape.lights == State::Never)
        // lang: menu not available
        list.push_back({ CMD_MISSING_LIGHTS, T(L"&Lighting: no lighting device found (connect one, or install OpenRGB)"),
                         T(L"Lightswitch hasn't found a lighting device on this PC.\n\n"
                           L"Connect one, or install OpenRGB, which adds support for many mainboards, graphics cards and memory. The "
                           L"Lighting page finds new devices by itself and says what to do.\n\n"
                           L"The lighting switch, colors, scenes and lighting options then appear.") });
    if (shape.lighting && shape.screen == State::Never)
        // lang: menu not available
        list.push_back({ CMD_MISSING_SCREEN, T(L"&Stats page: needs a Lian Li Universal Screen on USB"),
                         T(L"The stats page is shown on a Lian Li Universal Screen (8.8 inch), and none has been found on USB.\n\n"
                           L"When one is connected, the Screen tab and the Stats page item appear.") });
    if (shape.sensors_missing && !(shape.lights == State::Never && shape.screen == State::Never))
        list.push_back({ CMD_MISSING_SENSORS,
                         shape.sensors_untrusted ? T(L"&Memory temperatures and CPU fan: the program folder isn't protected") // lang: menu not available; place sensors
                                                 : T(L"&Memory temperatures and CPU fan: needs the installed version"), // lang: menu not available; place sensors
                         shape.sensors_untrusted
                             ? T(L"Reading them needs a helper with administrator rights. It is only used from a folder that other users "
                                 L"and programs can't change, and this one can be changed.\n\n"
                                 L"Install Lightswitch with its installer, for all users, to use it.")
                             : T(L"Reading them needs a helper that comes with the installed version of Lightswitch, not with the "
                                 L"portable one.") });
    // What was there and isn't now stays where it was, greyed. A program can't tell whether it is only
    // away: that can be said here
    if (shape.hdr == State::Away)
        // lang: menu not available
        list.push_back({ CMD_MISSING_HDR, T(L"&HDR display: away for now, or gone for good?"),
                         T(L"The HDR display is off or not connected. Its controls stay, greyed, until it is back.\n\n"
                           L"If you don't have it any more, they can go. They come back by themselves once an HDR display is connected.\n\n"
                           L"Do you want them to go?"),
                         availability::Hdr });
    if (shape.displays == State::Away)
        // lang: menu not available
        list.push_back({ CMD_MISSING_DISPLAYS, T(L"Second &display: away for now, or gone for good?"),
                         T(L"Only one display is connected now. Link displays stays on the Display page until there is a second one.\n\n"
                           L"If you don't have it any more, the switch can go. It comes back by itself once a second display is connected.\n\n"
                           L"Do you want it to go?"),
                         availability::SeveralDisplays });
    if (shape.lighting && shape.lights == State::Away)
        // lang: menu not available
        list.push_back({ CMD_MISSING_LIGHTS, T(L"&Lighting: away for now, or gone for good?"),
                         T(L"No lighting device is connected now. The lighting switch, scenes and options stay until there is one.\n\n"
                           L"If you don't have any more, they can go. They come back by themselves once a lighting device is found, and "
                           L"your colors and scenes are kept.\n\n"
                           L"Do you want them to go?"),
                         availability::Lights });
    if (shape.lighting && shape.screen == State::Away)
        // lang: menu not available
        list.push_back({ CMD_MISSING_SCREEN, T(L"&Universal Screen: away for now, or gone for good?"),
                         T(L"The Universal Screen isn't connected on USB. The Stats page item stays, greyed, until it is back.\n\n"
                           L"If you don't have it any more, the item can go. It comes back by itself once a Universal Screen is connected.\n\n"
                           L"Do you want it to go?"),
                         availability::Screen });
    return list;
}

HMENU ForButton(HMENU source, const Shape& shape)
{
    if (!source)
        return nullptr;
    HMENU all = CreatePopupMenu(), menu = CreatePopupMenu();
    AppendCopies(all, source);
    Fit(all, shape);
    if (int at = PlaceOfSubmenuWith(all, CMD_HOTKEYS); at >= 0)
        AppendCopies(menu, GetSubMenu(all, at));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    if (int at = PlaceOfSubmenuWith(all, CMD_GUIDE); at >= 0) {
        // (moved over, not copied: the submenu goes with its item's text)
        wchar_t text[128] = {};
        GetMenuStringW(all, UINT(at), text, int(std::size(text)), MF_BYPOSITION);
        HMENU help = GetSubMenu(all, at);
        RemoveMenu(all, UINT(at), MF_BYPOSITION);
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(help), text);
    }
    AppendMissing(menu, shape);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    wchar_t quit[128] = {};
    GetMenuStringW(all, CMD_QUIT, quit, int(std::size(quit)), MF_BYCOMMAND);
    AppendMenuW(menu, MF_STRING, CMD_QUIT, quit);
    DestroyMenu(all);
    Tidy(menu);
    return menu;
}

HMENU ForIcon(HMENU source, const Shape& shape, HMENU scenes)
{
    if (!source) {
        if (scenes)
            DestroyMenu(scenes);
        return nullptr;
    }
    HMENU menu = CreatePopupMenu();
    AppendCopies(menu, source);
    // "Audio…" is left out while audio has its own icon, whose menu and flyout are the way to it
    if (shape.audio_has_icon)
        DeleteMenu(menu, CMD_AUDIO_PAGE, MF_BYCOMMAND);
    if (scenes) {
        int after = 0;
        for (int i = 0, n = GetMenuItemCount(menu); i < n; i++)
            if (GetMenuItemID(menu, i) == CMD_LIGHTING_PAGE)
                after = i + 1;
        InsertMenuW(menu, UINT(after), MF_BYPOSITION | MF_POPUP, reinterpret_cast<UINT_PTR>(scenes), T(L"S&cenes")); // lang: menu tray
    }
    if (int at = PlaceOfSubmenuWith(menu, CMD_HOTKEYS); at >= 0) {
        AppendMenuW(GetSubMenu(menu, at), MF_SEPARATOR, 0, nullptr);
        AppendMissing(GetSubMenu(menu, at), shape);
    }
    Fit(menu, shape);
    Tidy(menu);
    return menu;
}

} // namespace menus
