// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include <cstdint>
#include <vector>

/**
 * Two people signed in to one PC may both run Lightswitch, and there is one set of lights,
 * monitors and sound devices. Only the copy of whoever uses the PC now drives them; the other
 * lets go and takes them back when its user returns. Pure, for the unit tests; SessionWatch
 * asks Windows.
 */
namespace sessions {

/// A Windows session, as far as it matters here
struct Session
{
    uint32_t id = 0;
    bool active = false; ///< somebody is signed in and uses it (at the PC or through Remote Desktop)
};

/// Whether this copy's session is one that drives the devices.
/// - The session is in use: yes, also through Remote Desktop, unless somebody else uses the one
///   at the PC itself (only Windows Server lets both run at once).
/// - Somebody else's is in use: no.
/// - Nobody's is (the sign-in screen, or a moment between the two): as it was. Handing back just
///   for the sign-in screen would light up what was dark for the lock.
inline bool MayDrive(const std::vector<Session>& list, uint32_t own, uint32_t console, bool drives)
{
    bool own_active = false, other_active = false, other_at_pc = false;
    for (const Session& s : list) {
        if (!s.active)
            continue;
        if (s.id == own) {
            own_active = true;
        } else {
            other_active = true;
            other_at_pc |= s.id == console;
        }
    }
    if (own_active)
        return own == console || !other_at_pc;
    return drives && !other_active;
}

/**
 * Who drives, step by step. The copies hand over through a lock the whole PC shares: the one
 * that lets go opens it once its devices are handed back, and the one that takes over waits for
 * it, a limited time only (a copy that hangs, or some other program holding the lock's name,
 * must not leave this one dark).
 */
class Core
{
public:
    enum class Do
    {
        Nothing,
        LetGo, ///< hand the devices back, then open the lock
        Take,  ///< the lock is taken (or was waited for long enough): drive the devices
        Wait,  ///< the lock is still held elsewhere: step again soon
    };

    /// The longest wait for the other copy. Handing back takes it a few seconds at most.
    static constexpr uint64_t kPatienceMs = 10000;

    bool Drives() const { return drives; }
    /// The last Take was without the lock
    bool WithoutLock() const { return without_lock; }

    /// `may`: MayDrive's answer; `try_lock`: takes the lock without waiting, true when it is this
    /// copy's now
    template <typename TryLock>
    Do Step(bool may, uint64_t now, TryLock try_lock)
    {
        if (!may) {
            waiting = false;
            if (!drives)
                return Do::Nothing;
            drives = false;
            return Do::LetGo;
        }
        if (drives)
            return Do::Nothing;
        without_lock = false;
        if (!try_lock()) {
            if (!waiting) {
                waiting = true;
                since = now;
            }
            if (now - since < kPatienceMs)
                return Do::Wait;
            without_lock = true;
        }
        waiting = false;
        drives = true;
        return Do::Take;
    }

private:
    bool drives = false, waiting = false, without_lock = false;
    uint64_t since = 0;
};

} // namespace sessions
