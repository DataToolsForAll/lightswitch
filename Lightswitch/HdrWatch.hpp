// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// The tray's view of HDR: what state the PC is in, switching it without blocking the window,
// and noticing changes made elsewhere (Settings, Win+Alt+B, a game, another display).

#ifndef HDRWATCH_HPP_
#define HDRWATCH_HPP_

#include "WinSdk.h"

#include "DisplayHdr.h"

#include <atomic>
#include <optional>

class HdrWatch
{
public:
    /// The window that gets the switch's result (as `done_message`) and owns the two timers
    struct Wiring
    {
        HWND window = nullptr;
        UINT done_message = 0;
        UINT_PTR settle_timer = 0;
        UINT_PTR poll_timer = 0;
    };

    /// Reads the state once and starts looking again every couple of seconds
    explicit HdrWatch(const Wiring& wiring);
    ~HdrWatch();
    HdrWatch(const HdrWatch&) = delete;
    HdrWatch& operator=(const HdrWatch&) = delete;

    hdrctl::State Current() const { return state; }
    bool Switching() const { return switching; }

    /**
     * Switches HDR on a worker thread (the request can take a second or two): to `to`, or
     * without it off when any display is on and on otherwise. False, and nothing started, when
     * no display has HDR or a switch is already under way (a double click). `origin` names
     * what asked, for the log ("the flyout"); the request and its result are logged.
     */
    bool BeginSwitch(const char* origin, std::optional<bool> to = std::nullopt);

    /// The worker's result arrived (`done_message`). False when Windows did not switch;
    /// `moved` (if given) says whether Windows took the request for any display, rather than all
    /// being there already; `to`, which way the switch was to go.
    bool FinishSwitch(WPARAM wparam, LPARAM lparam, bool* moved = nullptr, bool* refused = nullptr, bool* to = nullptr);

    /// Reads the state again; true when it differs from what was known
    bool Refresh();

    /// Nobody is looking (locked, displays off): the state is read less often until somebody is
    /// back, and then at once. True when it differs from what was known.
    bool SetAway(bool away);

    /// WM_DISPLAYCHANGE: reads the state now and, if it looks unchanged, a few times more
    /// (it can take Windows a moment to report the new state). True when it changed now.
    bool OnDisplayChange();

    /**
     * The two timers. Returns whether `timer` was one of them; `changed` then says whether the
     * state differs from before.
     */
    bool OnTimer(UINT_PTR timer, bool& changed);

private:
    Wiring wiring;
    hdrctl::State state = hdrctl::State::Unavailable;
    std::atomic<bool> switching = false;
    unsigned settle_reads_left = 0;
    bool away = false;
    UINT pace = 0; ///< the poll timer's interval now

    void Pace();

    void SettleFor(unsigned reads);
};

#endif // HDRWATCH_HPP_
