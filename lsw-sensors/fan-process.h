// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Who runs the fans, and who gives them back when that one is gone. Four layers, each enough by
 * itself while the one before it is dead or hangs:
 *
 *   1. the worker, a process of its own, sets the fans (Driver, fan-control.h) and gives them back
 *      when it ends, when anything is amiss, and when its guard dies or hangs;
 *   2. the guard, the service's process, started the worker and holds a handle to it: when the worker
 *      ends for any reason, or shows no sign of life, the guard ends it for good and gives the fans back;
 *   3. Windows' service manager starts the guard again at once when it dies, and the first thing a
 *      guard does is to give back what a note says was taken;
 *   4. the sensor helper's reader, a scheduled task's process, looks every 5 seconds for a note nobody
 *      looks after any more (Lookout). It also undoes our own values that another fan program puts back
 *      later, having taken them for the board's.
 *
 * Nothing here names the real chip, registry or service: Host does. The helper's is in fan-service.cpp, and
 * the proof (tests/fan-proof.cpp) runs these same processes with a simulated chip. */
#pragma once

#include "fan-control.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <memory>
#include <string>

namespace fans {

/// What the worker says in the section it shares with its guard
struct Shared
{
    volatile LONG64 guard_beat, worker_beat; ///< GetTickCount64
    volatile LONG known;                     ///< the guard has remembered the worker: it may begin
    volatile LONG state, reason, degrees, count;
    struct
    {
        volatile LONG index, percent, rpm;
    } fan[max_controlled];
};

struct Host
{
    virtual ~Host() = default;
    virtual std::unique_ptr<sensors::Lpc> OpenBus() = 0;
    virtual std::wstring Maker() = 0;
    virtual std::wstring Product() = 0;
    virtual NoteStore& Notes() = 0;
    /// What the user chose; Board while fan control is locked
    virtual Profile Wanted() = 0;
    /// The right to set the fans, one process at a time: a mutex only administrators can hold, or
    /// null when that can't be had
    virtual HANDLE OpenHand() = 0;
    /// The program and command line that run RunWorker
    virtual std::wstring WorkerProgram() = 0;
    virtual std::wstring WorkerArguments() = 0;
    /// The worker, so that a later guard can end one its own guard left behind
    virtual void RememberWorker(DWORD pid, uint64_t created) = 0;
    virtual bool LastWorker(DWORD& pid, uint64_t& created) = 0;
    /// The guard's sign of life
    virtual void SignOfLife(uint64_t tick) = 0;
    virtual uint64_t LastSignOfLife() = 0;
    /// Counts this start of the guard; how many there were within `window` ms
    virtual uint32_t CountStart(uint64_t tick, uint32_t window) = 0;
    /// The present state, for whoever looks (null: no worker), and the last events in words
    virtual void Tell(const Shared* now, Reason reason) = 0;
    virtual void Event(const std::wstring& text) = 0;
    /// Another program has the fans: not tried again at the next start, until the user chooses again
    virtual void OtherProgramHasThem() = 0;

    Timing timing;
};

/// Finds the chip on a bus just opened (or finds it again); false: not there, or the bus is busy.
/// `regardless`: a program that holds the bus for longer than `patience` hangs, and isn't waited for.
bool FindChip(Host& host, sensors::Lpc& bus, sensors::SuperIo& chip, bool regardless = false);

struct GuardEvents
{
    HANDLE stop;    ///< set: give everything back and return
    HANDLE sleep;   ///< set while the PC goes to sleep, until it is awake
    HANDLE at_rest; ///< set by the guard while no fan is taken
};
/// The guard: gives back what was left, then starts a worker and looks after it. Returns when it is told to
/// stop, or when there is nothing (more) to run.
void RunGuard(Host& host, const GuardEvents& events);

/// The worker. Its standard handles are the section, the guard's process and the stop event.
int RunWorker(Host& host);

/// Layer 4, in the reader
class Lookout
{
public:
    /// Every round, with the chip the reader has; null while it has none (then one is opened for this, if a
    /// note asks for it)
    void Round(Host& host, sensors::Lpc* bus, const sensors::SuperIo* chip);

private:
    Seen seen;
    bool given_back = false; ///< while another process hangs with the right to set the fans: done, only watched
};

/// Gives back what a note says was taken, with a bus of its own, for up to `tries` seconds
bool GiveBackLeftovers(Host& host, int tries, HANDLE stop = nullptr);

} // namespace fans
