// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "SessionWatch.hpp"

#include "AppIds.h"
#include "lighting/Log.hpp"

#include <utility>

#include <sddl.h>
#include <wtsapi32.h>

namespace sessions {

namespace {

/// While the other copy still has the devices, and after a message: Windows tells of a switch in
/// several, and a session's state can lag behind them
constexpr UINT kLookAgainMs = 500;
constexpr unsigned kLooks = 6;
/// While this session isn't the one in use: whether somebody else has signed in meanwhile, should
/// Windows have told of it before the session's state said so, or not have told at all
constexpr UINT kSlowLookMs = 15000;

/**
 * The PC-wide lock. Everybody who is signed in may wait for it, and no more than that. A program
 * that holds it for good delays this one by Core::kPatienceMs, nothing else.
 */
HANDLE OpenLock()
{
    PSECURITY_DESCRIPTOR sd = nullptr;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, FALSE };
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;0x100000;;;AU)(A;;GA;;;OW)", SDDL_REVISION_1, &sd, nullptr))
        sa.lpSecurityDescriptor = sd;
    HANDLE h = CreateMutexExW(sd ? &sa : nullptr, app_ids::devices_mutex, 0, SYNCHRONIZE);
    if (!h)
        hdrlog::Write("Sessions: no PC-wide lock (error %lu); two copies are only told apart by who uses the PC", GetLastError());
    if (sd)
        LocalFree(sd);
    return h;
}

} // namespace

Watch::Watch(Wiring wiring_)
    : wiring(std::move(wiring_))
{
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &own))
        own = WTSGetActiveConsoleSessionId();
    lock = OpenLock();
    // Every session's changes, as another's sign-in is what ends this one's turn; at least this
    // session's own where Windows refuses that
    all_told = WTSRegisterSessionNotification(wiring.window, NOTIFY_FOR_ALL_SESSIONS) != FALSE;
    if (!all_told)
        WTSRegisterSessionNotification(wiring.window, NOTIFY_FOR_THIS_SESSION);
    // (started in a session nobody uses yet, before the sign-in is through: it counts as in use
    // unless somebody else's is)
    Core::Do now = core.Step(May(), GetTickCount64(), [this] { return TryLock(); });
    decided = true;
    if (now == Core::Do::Take)
        return;
    hdrlog::Write("Sessions: %s; nothing is driven until then",
                  now == Core::Do::Wait ? "another copy still has the devices" : "somebody else uses the PC");
    looks = kLooks;
    SetTimer(wiring.window, wiring.timer, kLookAgainMs, nullptr);
}

Watch::~Watch()
{
    KillTimer(wiring.window, wiring.timer);
    WTSUnRegisterSessionNotification(wiring.window);
    if (locked_here)
        ReleaseMutex(lock);
    if (lock)
        CloseHandle(lock);
}

bool Watch::TryLock()
{
    if (!lock || locked_here)
        return true;
    DWORD r = WaitForSingleObject(lock, 0);
    locked_here = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED; // (abandoned: that copy was ended)
    return locked_here;
}

bool Watch::May() const
{
    WTS_SESSION_INFOW* info = nullptr;
    DWORD count = 0;
    // (not to be had: this copy is the only one it knows of)
    if (!WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &info, &count))
        return true;
    std::vector<Session> list;
    for (DWORD i = 0; i < count; i++)
        list.push_back({ info[i].SessionId, info[i].State == WTSActive });
    WTSFreeMemory(info);
    return MayDrive(list, own, WTSGetActiveConsoleSessionId(), core.Drives() || !decided);
}

/// This session is the one connected to the PC's screen or to Remote Desktop
bool Watch::InUse() const
{
    WTS_CONNECTSTATE_CLASS* state = nullptr;
    DWORD bytes = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSConnectState,
                                     reinterpret_cast<LPWSTR*>(&state), &bytes))
        return true;
    bool active = !state || *state == WTSActive;
    WTSFreeMemory(state);
    return active;
}

bool Watch::Locked()
{
    WTSINFOEXW* info = nullptr;
    DWORD bytes = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSSessionInfoEx,
                                     reinterpret_cast<LPWSTR*>(&info), &bytes))
        return false;
    bool locked = info && bytes >= sizeof(*info) && info->Level == 1
        && info->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
    WTSFreeMemory(info);
    return locked;
}

void Watch::Look()
{
    if (busy) // (a message handled while the devices are handed back or taken)
        return;
    busy = true;
    Core::Do now = core.Step(May(), GetTickCount64(), [this] { return TryLock(); });
    switch (now) {
    case Core::Do::Nothing:
        // (taken without the lock before: it may be free by now)
        if (core.Drives())
            TryLock();
        break;
    case Core::Do::LetGo:
        hdrlog::Write("Sessions: somebody else uses the PC now; letting go of the devices");
        wiring.let_go();
        if (std::exchange(locked_here, false))
            ReleaseMutex(lock);
        hdrlog::Write("Sessions: let go");
        break;
    case Core::Do::Take:
        hdrlog::Write("Sessions: this copy's turn again%s",
                      core.WithoutLock() ? " (the other one hasn't let go in time; not waiting longer)" : "");
        wiring.take();
        break;
    case Core::Do::Wait:
        looks = kLooks;
        break;
    }
    busy = false;
    if (looks > 0)
        looks--;
    if (looks > 0)
        SetTimer(wiring.window, wiring.timer, kLookAgainMs, nullptr);
    else if ((core.Drives() || !all_told) && !InUse())
        SetTimer(wiring.window, wiring.timer, kSlowLookMs, nullptr);
    else
        KillTimer(wiring.window, wiring.timer);
}

bool Watch::OnMessage(WPARAM what, LPARAM session)
{
    looks = kLooks;
    Look();
    return DWORD(session) == own && (what == WTS_SESSION_LOCK || what == WTS_SESSION_UNLOCK);
}

void Watch::OnTimer()
{
    Look();
}

} // namespace sessions
