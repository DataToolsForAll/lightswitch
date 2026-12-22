// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Timing.hpp"

#include "WinSdk.h"
#include "Log.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace timing {

/// A 1 ms wait that takes no longer than this is fine-grained (the high-resolution timer)
constexpr unsigned kFineUs = 1600;
static std::atomic<unsigned> granularity_us { 0 };
static std::atomic<bool> fine_waits { false };
static LARGE_INTEGER qpc_frequency;

static double NowUs()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart * 1e6 / qpc_frequency.QuadPart;
}

/// A thread's timer, closed when the thread ends (a device's thread ends when it is unplugged)
struct ThreadTimerHandle
{
    HANDLE h;
    ~ThreadTimerHandle()
    {
        if (h)
            CloseHandle(h);
    }
};

/// One timer per thread: high resolution where Windows has it (10 1803 and later)
static HANDLE ThreadTimer()
{
    static thread_local ThreadTimerHandle timer { [] {
        HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        return t ? t : CreateWaitableTimerW(nullptr, TRUE, nullptr);
    }() };
    return timer.h;
}

static void TimerWaitUs(double us)
{
    HANDLE timer = ThreadTimer();
    LARGE_INTEGER due;
    due.QuadPart = -static_cast<LONGLONG>(us * 10); // 100 ns units, relative
    if (timer && due.QuadPart < 0 && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
        WaitForSingleObject(timer, INFINITE);
    else
        Sleep(static_cast<DWORD>(us / 1000));
}

static std::mutex hold_mutex;
static bool hold_ready = false; ///< Init() ran (not a tool, not the self-test)
static bool held = false;

/// (hold_mutex held)
static void SetHeld(bool on)
{
    held = on;
    // A 1 ms timer for this process (winmm is loaded by hand: nothing else here needs it)
    static HMODULE winmm = LoadLibraryExW(L"winmm.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); // never from the exe's folder
    if (winmm) {
        if (auto period = reinterpret_cast<UINT(WINAPI*)(UINT)>(
                reinterpret_cast<void*>(GetProcAddress(winmm, on ? "timeBeginPeriod" : "timeEndPeriod"))))
            period(1);
    }
    /* Windows 11 ignores timer requests of programs without a visible window, and may run
     * them at reduced speed: opt out of both, and leave both to Windows again once given back
     * (struct and class from processthreadsapi.h, spelled out so older SDK headers do). Windows
     * 10 has no timer-resolution bit and refuses the whole request for it: there the speed
     * opt-out is asked for alone. */
    struct
    {
        ULONG Version, ControlMask, StateMask;
    } throttling = { 1, on ? 0x1 /* execution speed */ | 0x4 /* ignore timer resolution */ : 0u, 0 };
    if (auto set = reinterpret_cast<BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD)>(
            reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation")))) {
        if (!set(GetCurrentProcess(), 4 /* ProcessPowerThrottling */, &throttling, sizeof(throttling)) && on) {
            throttling.ControlMask = 0x1;
            set(GetCurrentProcess(), 4, &throttling, sizeof(throttling));
        }
    }
}

/// What a 1 ms wait costs here: the median of a few
static unsigned MeasuredUs()
{
    double samples[9];
    for (double& s : samples) {
        double t0 = NowUs();
        TimerWaitUs(1000);
        s = NowUs() - t0;
    }
    std::sort(std::begin(samples), std::end(samples));
    return static_cast<unsigned>(std::clamp(samples[4], 500.0, 50000.0));
}

void Init()
{
    QueryPerformanceFrequency(&qpc_frequency);
    unsigned us = MeasuredUs();
    fine_waits = us <= kFineUs;
    {
        std::lock_guard lock(hold_mutex);
        hold_ready = true;
        SetHeld(true);
    }
    if (!fine_waits)
        us = MeasuredUs();
    granularity_us = us;
    hdrlog::Write("Timing: a 1 ms wait takes %.1f ms on this PC%s", granularity_us / 1000.0,
                  granularity_us > 2500 ? "; short pauses are spun out instead, so device updates aren't held up by it" : "");
}

bool FineWaits()
{
    return fine_waits;
}

unsigned GranularityUs()
{
    return granularity_us;
}

void Hold(bool on)
{
    std::lock_guard lock(hold_mutex);
    if (!hold_ready || held == on)
        return;
    SetHeld(on);
    hdrlog::Write("Timing: the 1 ms timer is %s", on ? "held (lights that move)" : "given back (nothing moves)");
}

void Pause(unsigned ms)
{
    if (ms == 0)
        return;
    unsigned g = granularity_us;
    if (g == 0) { // Init() not called (a tool, the self-test)
        Sleep(ms);
        return;
    }
    if (ms > 5) { // not pacing any more: a tick late doesn't matter, a long spin would
        TimerWaitUs(ms * 1000.0);
        return;
    }
    /* Where a timer wait is fine-grained (a 1 ms wait takes at most 1.6 ms: the high-resolution
     * timer), wait on it: a pause is a minimum gap, and a little over it costs nothing, while
     * spinning out the rest kept a core busy for as long as a Razer effect animated */
    if (g <= ms * kFineUs) {
        TimerWaitUs(ms * 1000.0);
        return;
    }
    double deadline = NowUs() + ms * 1000.0;
    // The timer can overshoot by one granule: let it take what is left beyond that
    double coarse = ms * 1000.0 - g * 1.25;
    if (coarse >= 500)
        TimerWaitUs(coarse);
    // The rest, to the deadline: give the core to whoever wants it, else spin
    while (NowUs() < deadline) {
        if (!SwitchToThread())
            YieldProcessor();
    }
}

} // namespace timing
