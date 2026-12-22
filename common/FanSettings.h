// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Where the sensor helper keeps fan control's settings and what it says about itself: in
 * HKLM\SOFTWARE\Lightswitch\Fans, which only administrators can write and everyone can read. The
 * tray reads it to show the choice, and changes it only by starting the helper with one of its fixed
 * words, behind Windows' question for administrator rights. */
#pragma once

namespace fansettings {

inline constexpr wchar_t key[] = L"SOFTWARE\\Lightswitch\\Fans";
/// DWORD 1: fan control may be used at all. Set only by "lsw-sensors fans-unlock"
inline constexpr wchar_t unlocked[] = L"Unlocked";
/// DWORD 0: the board decides, 1: quieter, 2: cooler
inline constexpr wchar_t profile[] = L"Profile";
/// DWORD 1: another program set the fans; left alone until the user chooses again
inline constexpr wchar_t other_program[] = L"OtherProgram";
/// What the fans' registers were (fan-control.h's Note), from the first fan taken until Windows starts again
inline constexpr wchar_t note[] = L"Note";

/// Below it, a key that is gone after a restart of Windows
inline constexpr wchar_t now_key[] = L"SOFTWARE\\Lightswitch\\Fans\\Now";
/// DWORD 1: Lightswitch sets the fans at the moment
inline constexpr wchar_t driving[] = L"Driving";
/// One line in English: the state, for "fans-status" and the self-test report
inline constexpr wchar_t state[] = L"State";
/// The last events with their time, one line each
inline constexpr wchar_t history[] = L"History";

/// The service that runs while the user has chosen Quieter or Cooler, and only then
inline constexpr wchar_t service[] = L"LightswitchFans";

/// The helper's words
inline constexpr wchar_t verb_board[] = L"fans-board";
inline constexpr wchar_t verb_quieter[] = L"fans-quieter";
inline constexpr wchar_t verb_cooler[] = L"fans-cooler";

} // namespace fansettings
