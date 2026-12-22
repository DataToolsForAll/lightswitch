// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include "WinSdk.h"

#include "SessionCore.hpp"

#include <functional>

namespace sessions {

/**
 * Whether this copy drives the devices, or the copy of somebody else who uses the PC now does
 * (see Core). Told by Windows when a session is locked, connected or left; one timer runs only
 * for a moment after that. The window's thread only (the lock belongs to a thread).
 */
class Watch
{
public:
    struct Wiring
    {
        HWND window = nullptr;
        UINT_PTR timer = 0;
        std::function<void()> let_go; ///< hand every device back; returns when that is done
        std::function<void()> take;   ///< take them again
    };

    /// Looks once: Drives() says how this copy starts (neither function is called yet)
    explicit Watch(Wiring wiring);
    ~Watch();
    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;

    bool Drives() const { return core.Drives(); }
    /// This session is locked now (asked at the start and as its user returns: Windows only tells
    /// of changes)
    static bool Locked();

    /// WM_WTSSESSION_CHANGE. True when it is a lock or unlock of this copy's own session (the
    /// window hears of every session's).
    bool OnMessage(WPARAM what, LPARAM session);
    /// The timer
    void OnTimer();

private:
    Wiring wiring;
    Core core;
    HANDLE lock = nullptr;
    bool locked_here = false; ///< the lock is this thread's
    bool decided = false;     ///< the first look is over
    bool all_told = false;    ///< Windows tells of every session's changes, not only this one's
    bool busy = false;        ///< in one of the two functions
    DWORD own = 0;
    unsigned looks = 0; ///< looks still to come after the last message

    bool TryLock();
    bool May() const;
    bool InUse() const;
    void Look();
};

} // namespace sessions
