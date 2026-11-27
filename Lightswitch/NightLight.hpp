// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Windows Night light: reading and switching it through the state value Windows keeps in the
// CloudStore part of the registry. Windows documents no API for this, and the value's format is
// undocumented too, so it is only read or written when it looks exactly like the layout known
// from Windows 11 (a Bond CompactBinary record in a CloudStore envelope). Anything else counts
// as "not supported" and is never written.

#ifndef NIGHTLIGHT_HPP_
#define NIGHTLIGHT_HPP_

#include "WinSdk.h"

#include <optional>

namespace nightlight {

/// On or off now; nullopt when the value is missing, has an unknown layout, or Windows says
/// Night light can't be used on this PC
std::optional<bool> Read();

bool IsSupported();
bool IsOn();

/// Switches Night light on or off (a manual change, as from Quick Settings). False when the
/// value is not one this code knows, or writing failed (logged).
bool Set(bool on);

/**
 * Posts `message` to `window` whenever the state value changes (Quick Settings, the schedule,
 * Settings, another program). Call Rearm() when the message arrives, before reading.
 */
class Watch
{
public:
    Watch(HWND window, UINT message);
    ~Watch();
    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;

    void Rearm();

private:
    HWND window = nullptr;
    UINT message = 0;
    HKEY key = nullptr;
    HANDLE event = nullptr;
    HANDLE wait = nullptr;

    bool Arm();
    static void CALLBACK Signalled(void* context, BOOLEAN timed_out);
};

} // namespace nightlight

#endif // NIGHTLIGHT_HPP_
