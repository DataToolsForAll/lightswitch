// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include "Lang.hpp"

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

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
        return !unreadable ? T(L"No microphone") : mute ? T(L"Couldn't mute the microphone") : T(L"Couldn't unmute the microphone");
    if (!mute)
        return done > 0 ? T(L"Microphone on") : T(L"Couldn't unmute the microphone"); // lang: no longer muted
    if (done == inputs && unreadable == 0)
        return T(L"Microphone muted");
    if (inputs + unreadable == 1)
        return T(L"Couldn't mute the microphone");
    return TN(L"%1 microphone is still on|%1 microphones are still on", static_cast<long long>(inputs - done + unreadable));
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

/// A microphone in use, as the hotkey sees it
struct Mic
{
    std::wstring id;
    bool muted = false;
    bool is_default = false; ///< the default one, or the one for calls
    bool readable = true;    ///< Windows gives its mute (one just connected may take a moment)
};

/**
 * What the hotkey has muted. Two things apart:
 *  - `own`: the microphones it muted that nobody has switched on since. It unmutes those again,
 *    so one muted by hand before stays muted. One that is away meanwhile is still among them.
 *  - `active`: its mute holds, also for a microphone that connects (a headset switched on during
 *    a call). It ends when any microphone that was muted is switched on in some other way.
 */
struct Held
{
    static constexpr int most_tries = 6; ///< waits for one that connects and can't be muted at first

    bool active = false;
    std::set<std::wstring> own;
    std::map<std::wstring, bool> known;  ///< in use at the last look, and whether muted then
    struct Wait
    {
        int waits = 0;
        bool asked = false; ///< its mute was set: muted later on, it took that
    };
    std::map<std::wstring, Wait> pending; ///< on while it holds, or not readable: still to be muted
    std::set<std::wstring> stubborn;      ///< given up while it held: these stay on

    /// The hotkey was pressed: the microphones as they were `before`, and those that `took` it
    void Pressed(bool mute, const std::vector<Mic>& before, const std::set<std::wstring>& took)
    {
        for (const Mic& m : before) {
            bool changed = took.count(m.id) != 0;
            known[m.id] = changed ? mute : m.muted;
            if (mute && changed && !m.muted)
                own.insert(m.id);
        }
        if (!mute)
            for (const auto& id : took)
                own.erase(id);
        // (nothing took it: all stays as it was)
        if (!took.empty())
            active = mute;
        pending.clear();
        stubborn.clear();
        // (one it couldn't mute is tried again for a moment, as one that connects)
        for (const Mic& m : before)
            if (!m.readable)
                known.erase(m.id);
            else if (mute && active && !m.muted && !took.count(m.id))
                pending[m.id].asked = true;
    }

    /// Whether a press mutes: unless all are muted, apart from those it could not mute
    bool Mutes(const std::vector<Mic>& mics) const
    {
        bool any_muted = false;
        for (const Mic& m : mics) {
            if (!m.readable)
                continue;
            if (!m.muted && !(active && stubborn.count(m.id)))
                return true;
            any_muted |= m.muted;
        }
        return !any_muted;
    }

    /// Which to unmute: what the hotkey muted, and always the default ones (else "Microphone on"
    /// would be said with the one that is used still muted); every one where it muted none
    std::vector<std::wstring> ToUnmute(const std::vector<Mic>& mics) const
    {
        std::vector<std::wstring> chosen, all;
        bool any = false;
        for (const Mic& m : mics) {
            any |= own.count(m.id) != 0;
            if (!m.readable)
                continue;
            all.push_back(m.id);
            if (own.count(m.id) || m.is_default)
                chosen.push_back(m.id);
        }
        return any ? chosen : all;
    }

    struct Answer
    {
        std::vector<std::wstring> mute; ///< to be muted now (each then told with Tried)
        size_t given_up = 0;            ///< that many stay on: to be said
    };

    /// Something changed, or (`waited`) a moment has passed while one is waited for. `left`: those
    /// that went since the last look; one of them that is there again has connected anew.
    Answer Look(const std::vector<Mic>& mics, bool waited, const std::set<std::wstring>& left = {})
    {
        Answer answer;
        for (const auto& id : left) {
            known.erase(id);
            pending.erase(id);
            stubborn.erase(id);
        }
        std::map<std::wstring, bool> now;
        std::vector<const Mic*> arrived;
        for (const Mic& m : mics) {
            auto before = known.find(m.id);
            bool waits = pending.count(m.id) != 0;
            if (!m.readable) {
                if (before != known.end() && !waits)
                    now[m.id] = before->second;
                else
                    arrived.push_back(&m);
                continue;
            }
            if (!m.muted && before != known.end() && !waits) {
                own.erase(m.id);
                if (before->second)
                    active = false; // (muted at the last look, and on now: somebody wants to speak)
            }
            if (!m.muted && (before == known.end() || waits))
                arrived.push_back(&m);
            else {
                now[m.id] = m.muted;
                if (waits && m.muted && pending[m.id].asked)
                    own.insert(m.id); // (it took the mute after all)
                if (m.muted)
                    stubborn.erase(m.id);
            }
        }
        known = std::move(now);
        std::erase_if(pending, [&](const auto& item) {
            for (const Mic* m : arrived)
                if (m->id == item.first)
                    return false;
            return true; // (gone, or muted by now)
        });
        for (const Mic* m : arrived) {
            known[m->id] = false;
            if (!active) {
                if (m->readable)
                    own.erase(m->id); // (it is on)
                continue;
            }
            Wait& wait = pending[m->id];
            wait.waits += waited ? 1 : 0;
            if (wait.waits > most_tries) {
                pending.erase(m->id);
                stubborn.insert(m->id);
                if (m->readable)
                    own.erase(m->id);
                answer.given_up++;
                continue;
            }
            if (m->readable) {
                wait.asked = true;
                answer.mute.push_back(m->id);
            }
        }
        if (!active) {
            pending.clear();
            stubborn.clear();
            answer = {};
        }
        return answer;
    }

    /// Whether one that Look gave is muted now, by what Windows says after
    void Tried(const std::wstring& id, bool ok)
    {
        if (!ok)
            return;
        pending.erase(id);
        known[id] = true;
        own.insert(id);
    }
};

} // namespace mic_mute
