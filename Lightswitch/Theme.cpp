// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "Theme.hpp"

#include "Settings.hpp"
#include "WinBuild.h"

namespace theme {

namespace {

/// Where Windows keeps "Choose your mode", "Transparency effects" and "Show accent color on Start and taskbar"
constexpr wchar_t kPersonalize[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
/// Where Explorer keeps the shades of the accent color it computed
constexpr wchar_t kAccent[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent";

/// A DWORD from the user's personalisation settings, or `fallback` when it isn't there
DWORD PersonalizeValue(const wchar_t* name, DWORD fallback)
{
    DWORD value = 0, size = sizeof(value);
    LSTATUS status = RegGetValueW(settings::UserHive(), kPersonalize, name, RRF_RT_REG_DWORD, nullptr, &value, &size);
    return status == ERROR_SUCCESS ? value : fallback;
}

} // namespace

bool IsSystemDark()
{
    // Windows 10 before 1903 has no "SystemUsesLightTheme": its shell was always dark
    return PersonalizeValue(L"SystemUsesLightTheme", 0) == 0;
}

bool AreAppsDark()
{
    return PersonalizeValue(L"AppsUseLightTheme", 1) == 0;
}

bool TaskbarNeedsLightIcons()
{
    // An accent-colored taskbar is dark enough for a light glyph whatever the mode says
    return IsSystemDark() || PersonalizeValue(L"ColorPrevalence", 0) != 0;
}

bool TransparencyEnabled()
{
    return PersonalizeValue(L"EnableTransparency", 1) != 0;
}

bool IsHighContrast()
{
    HIGHCONTRASTW contrast {};
    contrast.cbSize = sizeof(contrast);
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, contrast.cbSize, &contrast, 0))
        return false;
    return (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

AccentColors GetAccentColors()
{
    /* "AccentPalette" holds the shades as eight RGBA entries (the eighth is unused). Without
     * it (a fresh profile, a policy) the shades of Windows' default blue are used. */
    BYTE rgba[32] = {};
    DWORD size = sizeof(rgba);
    LSTATUS status = RegGetValueW(settings::UserHive(), kAccent, L"AccentPalette", RRF_RT_REG_BINARY, nullptr, rgba, &size);
    if (status != ERROR_SUCCESS || size < 7 * 4)
        return { 0x99EBFF, 0x60CDFF, 0x0093F9, 0x0078D4, 0x005EB7, 0x003D92, 0x001968 };
    auto shade = [&rgba](int n) { return uint32_t(rgba[4 * n]) << 16 | uint32_t(rgba[4 * n + 1]) << 8 | rgba[4 * n + 2]; };
    return { shade(0), shade(1), shade(2), shade(3), shade(4), shade(5), shade(6) };
}

/*
 * Popup menus (TrackPopupMenu) have no documented dark mode. Since Windows 10 1903, uxtheme.dll
 * exports two functions only by number that switch a process's menus: #135 takes a mode (2 =
 * always dark, 3 = always light) and #136 drops the menu theme data already loaded, so the next
 * menu is drawn in the new mode. This is widely documented by the community of developers who
 * write dark-mode Win32 programs; there is no official replacement. On any older build, or if
 * either export is missing, menus simply stay in the system's default look.
 */
namespace {

enum class MenuMode : int
{
    AlwaysDark = 2,
    AlwaysLight = 3,
};

struct MenuThemeCalls
{
    using SetModeFn = int(WINAPI*)(MenuMode);
    using RefreshFn = void(WINAPI*)();
    SetModeFn set_mode = nullptr;
    RefreshFn refresh = nullptr;

    MenuThemeCalls()
    {
        if (!winbuild::AtLeast(winbuild::Win10_1903))
            return;
        HMODULE uxtheme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!uxtheme)
            return;
        auto by_number = [uxtheme](WORD n) { return reinterpret_cast<void*>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(n))); };
        set_mode = reinterpret_cast<SetModeFn>(by_number(135));
        refresh = reinterpret_cast<RefreshFn>(by_number(136));
    }
};

} // namespace

void MatchMenusToTaskbar(bool dark)
{
    static const MenuThemeCalls calls;
    if (!calls.set_mode || !calls.refresh)
        return;
    calls.set_mode(dark ? MenuMode::AlwaysDark : MenuMode::AlwaysLight);
    calls.refresh();
}

} // namespace theme
