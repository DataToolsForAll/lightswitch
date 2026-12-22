// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include <cstddef>
#include <string>

/**
 * What the notice by the icon says after the microphone mute hotkey. "Muted" is said only when
 * every microphone in use is muted: someone relies on it before speaking.
 *
 * Pure: no Windows calls, for the unit tests.
 */
namespace mic_mute {

/// `inputs`: the active microphones whose mute was set; `done`: how many of them took it;
/// `unreadable`: active microphones whose mute state Windows doesn't give, so none was set
inline std::wstring Notice(bool mute, size_t inputs, size_t done, size_t unreadable = 0)
{
    if (inputs == 0)
        return unreadable ? L"Couldn't mute the microphone" : L"No microphone";
    if (!mute)
        return done > 0 ? L"Microphone on" : L"Couldn't unmute the microphone";
    if (done == inputs && unreadable == 0)
        return L"Microphone muted";
    if (inputs + unreadable == 1)
        return L"Couldn't mute the microphone";
    size_t left = inputs - done + unreadable;
    return std::to_wstring(left) + (left == 1 ? L" microphone is still on" : L" microphones are still on");
}

/// Which lights show a muted microphone: what the user chose (`stored`, null when nothing was yet),
/// or else the keyboard once the mute hotkey is set. Without that hotkey a microphone muted long ago
/// in Windows would turn the keyboard red after an update, with nothing to say why.
inline int LightChoice(const unsigned* stored, bool hotkey, int keyboard, int most)
{
    if (stored && *stored <= unsigned(most))
        return int(*stored);
    return stored || hotkey ? keyboard : 0;
}

/// Whether the microphone shows as muted (the red dot, the red lights): only when the default
/// one and the one for calls, where there is another, are both muted. Null: there is none.
inline bool ShownMuted(const bool* default_muted, const bool* calls_muted)
{
    if (!default_muted && !calls_muted)
        return false;
    return (!default_muted || *default_muted) && (!calls_muted || *calls_muted);
}

} // namespace mic_mute
