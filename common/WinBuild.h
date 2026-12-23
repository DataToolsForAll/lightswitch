// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Every decision this project makes on the Windows version goes through here, by build number.

#pragma once

#include "WinSdk.h"

namespace winbuild {

// Build numbers of the Windows releases that something in this project depends on
inline constexpr DWORD Win10_1803 = 17134; // oldest build the program accepts (see Minimum)
inline constexpr DWORD Win10_1809 = 17763; // dark standard controls
inline constexpr DWORD Win10_1903 = 18362; // light system theme, the menu color switch
inline constexpr DWORD Win10_2004 = 19041; // the documented dark title bar attribute
inline constexpr DWORD Win11_21H2 = 22000; // Windows 11 shapes (rounded corners)
inline constexpr DWORD Win11_22H2 = 22621; // system backdrop (Mica / acrylic) for windows
inline constexpr DWORD Win11_24H2 = 26100; // separate HDR state requests in DisplayConfig

/// The program and the command-line tool refuse to run on anything older: before it, Windows
/// lacks DisplayConfig requests they rely on for HDR and the SDR white level.
inline constexpr DWORD Minimum = Win10_1803;

/**
 * The build number of the running Windows, or 0 when it can't be read. GetVersionEx would
 * report whatever the executable's manifest claims to support, so the number comes from
 * RtlGetVersion in ntdll, which reports the real one. Read once, then cached.
 */
inline DWORD Current()
{
    static const DWORD number = [] {
        using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (!ntdll)
            return DWORD(0);
        auto get = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")));
        OSVERSIONINFOW os {};
        os.dwOSVersionInfoSize = sizeof(os);
        return get && get(&os) == 0 ? os.dwBuildNumber : DWORD(0);
    }();
    return number;
}

/// Whether Windows is at least this build. An unreadable build number counts as new enough:
/// refusing to run on a current PC would be the worse mistake.
inline bool AtLeast(DWORD build)
{
    DWORD now = Current();
    return now == 0 || now >= build;
}

} // namespace winbuild
