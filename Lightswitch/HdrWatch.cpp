// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "HdrWatch.hpp"

#include <thread>

namespace {

/// No notification covers every way HDR can change, so it is also read on a timer
constexpr UINT kPollMs = 2000;
/// After a switch or a display change: read again this often, this many times
constexpr UINT kSettleMs = 500;
constexpr unsigned kSettleReadsAfterSwitch = 6;
constexpr unsigned kSettleReadsAfterDisplayChange = 10;

/// How the worker's result travels in the done message: wParam is 1 when Windows switched,
/// lParam the state afterwards
LPARAM Pack(hdrctl::State state)
{
    return LPARAM(state);
}

hdrctl::State Unpack(LPARAM value)
{
    switch (value) {
    case LPARAM(hdrctl::State::On): return hdrctl::State::On;
    case LPARAM(hdrctl::State::Off): return hdrctl::State::Off;
    default: return hdrctl::State::Unavailable;
    }
}

} // namespace

HdrWatch::HdrWatch(const Wiring& wiring_)
    : wiring(wiring_)
{
    state = hdrctl::SystemState();
    SetTimer(wiring.window, wiring.poll_timer, kPollMs, nullptr);
}

HdrWatch::~HdrWatch()
{
    KillTimer(wiring.window, wiring.poll_timer);
    KillTimer(wiring.window, wiring.settle_timer);
}

bool HdrWatch::BeginSwitch()
{
    if (state == hdrctl::State::Unavailable)
        return false;
    if (switching.exchange(true))
        return false;
    HWND window = wiring.window;
    UINT done = wiring.done_message;
    std::thread([window, done] {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch HDR switch");
        // A colour mode change makes Windows put the mouse pointer in the middle of the
        // screen. Where it was is noted first and given back afterwards.
        POINT pointer {};
        bool know_pointer = GetCursorPos(&pointer) != FALSE;
        std::optional<hdrctl::State> after = hdrctl::Flip();
        if (know_pointer)
            SetCursorPos(pointer.x, pointer.y);
        PostMessageW(window, done, after ? 1 : 0, Pack(after.value_or(hdrctl::State::Unavailable)));
    }).detach();
    return true;
}

bool HdrWatch::FinishSwitch(WPARAM wparam, LPARAM lparam)
{
    switching = false;
    bool switched = wparam != 0;
    // When Windows refused, the displays are asked what they are doing instead
    state = switched ? Unpack(lparam) : hdrctl::SystemState();
    // The state just reported may still be the one before the switch: look again shortly
    SettleFor(kSettleReadsAfterSwitch);
    return switched;
}

bool HdrWatch::Refresh()
{
    hdrctl::State now = hdrctl::SystemState();
    bool changed = now != state;
    state = now;
    return changed;
}

bool HdrWatch::OnDisplayChange()
{
    if (Refresh())
        return true;
    SettleFor(kSettleReadsAfterDisplayChange);
    return false;
}

void HdrWatch::SettleFor(unsigned reads)
{
    settle_reads_left = reads;
    SetTimer(wiring.window, wiring.settle_timer, kSettleMs, nullptr);
}

bool HdrWatch::OnTimer(UINT_PTR timer, bool& changed)
{
    changed = false;
    if (timer == wiring.poll_timer) {
        // During a switch the worker's result is the one that counts
        if (!switching)
            changed = Refresh();
        return true;
    }
    if (timer == wiring.settle_timer) {
        changed = Refresh();
        if (settle_reads_left > 0)
            --settle_reads_left;
        // Once it has moved there is nothing left to wait for
        if (changed || settle_reads_left == 0)
            KillTimer(wiring.window, wiring.settle_timer);
        return true;
    }
    return false;
}
