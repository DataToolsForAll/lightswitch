// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <utility>

/**
 * A device whose own brightness (0-255) follows Lightswitch's level (0-100), and whose own
 * brightness keys Lightswitch's level follows in turn: what a reading of that brightness means.
 *
 * Pure: no device and no clock of its own, for the unit tests (razer-level-tests.cpp runs it
 * against a made-up keyboard and a made-up Synapse). RazerDock.cpp reads and writes.
 */
namespace brightness_keys {

/// The device's brightness for a level: squared, as the colors are dimmed
inline int Raw(int percent)
{
    if (percent <= 0)
        return 0;
    float b = std::min(percent, 100) / 100.f;
    return std::clamp(int(255.f * b * b + 0.5f), 1, 255);
}
inline int Percent(int raw)
{
    if (raw <= 0)
        return 0;
    return std::clamp(int(100.f * std::sqrt(std::min(raw, 255) / 255.f) + 0.5f), 1, 100);
}

/// Whether the device is at that level. Both ways round: the low levels lie so close together
/// that 10% is written as 3 and 3 reads as 11%, and a key can leave the device between two levels.
inline bool At(int raw, int level)
{
    return raw == Raw(level) || Percent(raw) == level;
}

/// Synapse's own programs, by file name (version 2 to 4): while none of them runs, nothing but the
/// device's own keys changes its brightness. Its Chroma SDK services run without it and set none.
inline bool IsSynapse(const wchar_t* file)
{
    for (const wchar_t* name : { L"RazerAppEngine.exe", L"Razer Synapse 3.exe", L"Razer Synapse Service.exe",
                                 L"Razer Synapse Service Process.exe", L"RzSynapse.exe", L"Razer Central.exe" })
        if (_wcsicmp(file, name) == 0)
            return true;
    return false;
}

/// Whether the Synapse whose programs run (`files`) shows what other programs send through its Chroma
/// SDK. Version 4 (RazerAppEngine.exe) takes the colors, says that all went well and shows nothing.
template<typename Files> bool SynapseShowsColors(const Files& files)
{
    bool synapse = false;
    for (const auto& file : files) {
        if (_wcsicmp(file.c_str(), L"RazerAppEngine.exe") == 0)
            return false;
        synapse |= IsSynapse(file.c_str());
    }
    return synapse;
}

/**
 * How far keys can have moved the brightness between two readings `ms` apart when it stood still
 * before. A step is 5% (about 13) on the keyboards seen. A key held repeats only after a moment,
 * and then moves up to about 40 between two readings (measured on a Pro Type Ergo), so what comes
 * out of standing still is one step, or two quick ones; what follows is a run (see Watch).
 */
inline int KeyReach(int64_t ms)
{
    return ms <= 350 ? 30 : int(std::min<int64_t>(30 + (ms - 350) * 13 / 100, 99));
}

/// ... and in the middle of a run of steps: twice as far as a held key was measured to go. What
/// goes further is Synapse's level landing right after a key press.
inline int RunReach(int64_t ms)
{
    return int(std::min<int64_t>(30 + std::max<int64_t>(ms, 0) * 13 / 40, 255));
}

/// What to do after a reading
struct Action
{
    enum What
    {
        Nothing,
        Adopt, ///< it was turned on the device: `value` (0-100) is Lightswitch's level now
        Set,   ///< set the device to `value` (0-255), and say how that went (Watch::Wrote)
    } what = Nothing;
    int value = 0;
};

/**
 * One device's brightness, reading by reading: tells its brightness keys from everything else that
 * changes it, which is Synapse (setting the device up after a start, an unlock or a wake; switching
 * the lighting off while nobody is at the PC, and on again at the first input) or the device itself
 * (starting anew with its stored brightness). The evidence:
 *
 * - Keys move it in steps, and a run of steps shows between its ends. Synapse goes from one level
 *   to another at once (its idle switch-off was never seen to pass a level in between), and most
 *   often to one level, which is learned.
 * - Synapse switches off only after a minute or more without input, and back on right after one.
 * - A device that kept answering has not lost its setting.
 * - Without Synapse there are only the keys.
 *
 * What is Lightswitch's stays so: a device that Synapse switched off is set to its level again at
 * once. Where the evidence can't tell yet (a dim one, a step or two from 0), it is left dark until
 * a moment after somebody is there: then it is the keys' 0, or it is set to the level again.
 */
class Watch
{
public:
    static constexpr int64_t away_ms = 55000;   ///< without input so long, Synapse may switch off (it offers minutes)
    static constexpr int64_t back_ms = 20000;   ///< so long after the first input, it may switch on again
    static constexpr int64_t confirm_ms = 3000; ///< a doubtful 0 is decided so long after it, or after somebody is back
    static constexpr int64_t doubt_ms = 10000;  ///< ... and one step to 0 while nobody was there: Synapse is back by then
    static constexpr int64_t again_ms = 5000;   ///< a change that was undone and comes again so soon is somebody pressing again
    static constexpr int64_t run_ms = 1500;     ///< steps closer together than this are one run
    static constexpr int64_t gone_ms = 5000;    ///< unread so long, the device was off or out of reach
    static constexpr int64_t left_ms = 900;     ///< ... or so long, when Windows refused a call (one refused call is nothing)
    static constexpr int64_t lost_ms = 15000;   ///< ... and is being set up for so long once it is back
    static constexpr int64_t coarse_ms = 5000;  ///< readings further apart show no steps
    static constexpr int64_t retry_ms = 30000;  ///< a level the device didn't take is tried again after this

    /// What is known around a reading. Times in milliseconds, one clock, never going back.
    struct Now
    {
        int64_t ms = 0;
        int64_t input = 0;     ///< the last key or mouse input at this PC
        bool settling = false; ///< Synapse may be setting the device up (it was opened, or somebody is back)
        bool lit = true;       ///< something but black is shown on it (not while nobody is looking, say)
        int level = -1;        ///< the level wanted, 0-100 (-1: none given)
        int original = -1;     ///< its brightness before Lightswitch: what Synapse would put back
    };

    /// The device read `raw`. `synapse()` says whether Synapse runs, and is asked only when it matters.
    template <class Synapse> Action Read(int raw, const Now& now, Synapse synapse)
    {
        if (input < 0)
            input = now.input;
        if (now.input - input >= away_ms)
            back_at = now.input;
        input = std::max(input, now.input);
        const bool away = now.ms - input >= away_ms;
        const int64_t dt = read_at < 0 ? 0 : now.ms - read_at;
        read_at = now.ms;

        // Unread for a while, or gone from its port: what it reads now is what it starts with
        const bool gap = unread_since >= 0;
        if (gap && now.ms - unread_since >= (left ? left_ms : gone_ms)) {
            Forget();
            lost_until = now.ms + lost_ms;
        }
        unread_since = -1;
        left = false;
        const bool settling = now.settling || now.ms < lost_until;
        const bool coarse = dt > coarse_ms;
        const bool back = back_at >= 0 && now.ms - back_at < back_ms + (coarse ? dt : 0);
        if (!away && !back)
            dimmed = false;

        if (pending >= 0 && (now.level == pending || Raw(now.level) == Raw(pending) || now.ms - adopted_at > 10000))
            pending = -1;
        if (late >= 0 && (raw == late || now.ms >= late_until)) {
            if (raw == late)
                last = raw; // (the write landed)
            late = -1;
        }
        /* Its lights are on again (a slider, an unlock) and it isn't yet: a key pressed while they
         * were out, or in that moment, counted from 0. (Not the level turned on it coming back.) */
        if (std::exchange(given, false) && level_before == 0 && now.level > 0 && (echo < 0 || Raw(now.level) != Raw(echo)))
            last = -1;
        level_before = now.level;
        if (now.level < 0 || last < 0) {
            if (last != raw)
                dark = Dark::No;
            last = raw; // (its first reading: nothing to compare it with)
            return now.level < 0 ? Action {} : Settle(raw, now, settling, away);
        }
        if (raw == last)
            return Settle(raw, now, settling, away);

        const int from = last, dir = raw > last ? 1 : -1;
        last = raw;
        late = -1;
        changed_at = now.ms;
        const bool in_reach = !coarse && std::abs(raw - from) <= RunReach(dt);
        const bool in_run = in_reach && run_at >= 0 && now.ms - run_at <= run_ms && dir == run_dir;
        const bool step = !coarse && std::abs(raw - from) <= KeyReach(dt);
        if (pending < 0 && At(raw, now.level)) {
            // (where it is wanted: a write that landed late, or Synapse's own level is the same)
            dark = Dark::No;
            return Settle(raw, now, settling, away);
        }
        const bool again = raw == refused && now.ms - refused_at <= again_ms;
        bool key;
        if (raw == 0) {
            if (settling) {
                /* Synapse sets some devices to 0 while it sets them up, whatever level they had:
                 * only a run of steps is the keys', or a step that comes again after it was undone
                 * (without Synapse: any that keys can have made) */
                key = reached && (in_run || (step && again) || (in_reach && !gap && !synapse()));
            } else if (in_run) {
                key = true;
            } else if (coarse) {
                key = false; // (no steps to be seen: turned up again, as a device that lost its setting)
            } else if (away && !gap && (!step || OnTheMinute(now.ms - input, dt)) && synapse()) {
                key = false; // (Synapse's idle switch-off: further than keys go at once, or right when it is due)
            } else if (gap || synapse()) {
                // Left dark until it is clear (see Settle)
                dark = Dark::Doubtful;
                dark_at = now.ms;
                dark_step = step;
                dark_away = away;
                before = from;
                off_at = now.ms;
                dimmed |= away;
                return Settle(raw, now, settling, away);
            } else {
                key = true; // (nobody else is there to do it)
            }
        } else {
            const bool theirs = raw == now.original || raw == other || (dark == Dark::Doubtful && raw == before);
            const bool keys = in_run || (step && (!theirs || again || !synapse()));
            if (settling)
                key = reached && (keys || (in_reach && !gap && !synapse()));
            else if (gap)
                key = keys;
            else if (dark == Dark::Doubtful && raw == before)
                key = false; // (back as it was before it went dark)
            // (`theirs`: somebody came back in the very moment it went dark, and that 0 was never read)
            else if ((away || (back && (dimmed || coarse || theirs)) || from == 0 || (off_at >= 0 && now.ms - off_at < back_ms)) && synapse())
                key = keys;
            else
                key = true;
            dark = Dark::No;
        }
        if (key) {
            if (step || in_run) {
                run_at = now.ms;
                run_dir = dir;
            }
            return Adopted(raw, now.ms);
        }
        refused = raw;
        refused_at = now.ms;
        if (raw > 0)
            other = raw;
        else
            off_at = now.ms;
        dimmed |= away;
        return Settle(raw, now, settling, away);
    }

    /// The device couldn't be read. `gone`: Windows refused the call (it left USB)
    void Unread(int64_t ms, bool gone)
    {
        if (unread_since < 0)
            unread_since = ms;
        left |= gone;
    }
    /// Unread for so long that it is taken to be off or out of reach
    bool Gone(int64_t ms) const { return unread_since >= 0 && ms - unread_since >= gone_ms; }

    /// Action::Set was carried out: whether the device took it, and what it read after that (-1: nothing)
    void Wrote(bool ok, int want, int reads, int level, int64_t ms)
    {
        const bool was_refused = last == refused;
        if (reads >= 0)
            last = reads;
        if (was_refused && last != refused)
            refused_at = ms; // (undone only now: from here on it may be pressed again)
        if (ok && reads == want)
            return;
        /* Not written again before then unless the level changes: a device that only reports its
         * stored brightness, or ignores a write while it sleeps, was otherwise written with every
         * check. (The first one is tried again soon.) A reading of `want` a moment later is this
         * write landing late, not a key press. */
        if (ok) {
            late = want;
            late_until = ms + 2000;
        }
        write_level = level;
        write_after = ms + (missed++ ? retry_ms : confirm_ms);
    }

    /// A new level was given (a slider, a scene, an alert): it goes to the device whatever was
    /// turned there before, and a dark one is lit again
    void LevelGiven()
    {
        given = true;
        echo = std::exchange(pending, -1);
        refused = -1; // (what is written now undoes nothing)
        dark = Dark::No;
        dark_set_at = dark_set_before = -1;
    }

    /// Being turned right now: read it more often, so the steps show
    bool Moving(int64_t ms) const { return changed_at >= 0 && ms - changed_at <= run_ms; }
    /// Dark, and not clear yet by whom
    bool InDoubt() const { return dark == Dark::Doubtful; }
    /// Its brightness as last read or set (-1: not yet)
    int Last() const { return last; }

private:
    enum class Dark
    {
        No,
        Doubtful,
    };

    /// Synapse switches off so many whole minutes after the last input, and looks every five seconds
    static bool OnTheMinute(int64_t idle, int64_t since_read) { return idle % 60000 <= 5500 + since_read; }

    void Forget()
    {
        last = late = pending = -1;
        run_at = changed_at = -1;
        reached = false;
        dark = Dark::No;
        dark_set_at = dark_set_before = -1;
        write_after = missed = 0;
    }

    Action Adopted(int raw, int64_t ms)
    {
        dark = Dark::No;
        pending = Percent(raw);
        adopted_at = ms;
        reached = true; // (its level is Lightswitch's now)
        return { Action::Adopt, pending };
    }

    /// Nothing was turned on the device: whether it is to be set to the level wanted
    Action Settle(int raw, const Now& now, bool settling, bool away)
    {
        if (pending >= 0)
            return {};
        if (dark == Dark::Doubtful) {
            if (settling || now.level == 0) {
                dark = Dark::No;
            } else if (!now.lit) {
                dark_step = false; // (the lights went out with it: a lock, the displays off)
                return {};
            } else {
                if (away || now.ms - std::max(dark_at, back_at) < (dark_step && dark_away ? doubt_ms : confirm_ms))
                    return {};
                dark = Dark::No;
                if (dark_step)
                    return Adopted(0, now.ms);
            }
        }
        if (At(raw, now.level)) {
            reached = true;
            write_after = missed = 0;
            if (dark_set_at >= 0 && now.ms - dark_set_at >= confirm_ms)
                dark_set_at = dark_set_before = -1; // (it stayed lit)
            return {};
        }
        if (now.level == write_level && now.ms < write_after)
            return {};
        if (raw == 0) {
            /* Not again and again against a program that keeps it dark: twice at once, so that
             * somebody who turned it to 0 sees that undone and presses again, then once in a while */
            if (dark_set_before >= 0 && now.ms - dark_set_before < retry_ms)
                return {};
            dark_set_before = std::exchange(dark_set_at, now.ms);
        }
        return { Action::Set, Raw(now.level) };
    }

    int last = -1;                 // as last read or set
    int64_t read_at = -1;
    int64_t unread_since = -1;     // it couldn't be read since then
    bool left = false;             // ... and Windows refused a call
    int64_t lost_until = 0;
    int64_t input = -1;            // the last input known
    int64_t back_at = -1;          // the first input after away_ms without
    bool dimmed = false;           // something changed it while nobody was there
    bool reached = false;          // it has been at Lightswitch's level since it was opened
    int64_t changed_at = -1;
    int64_t run_at = -1;           // the last step of keys, and its direction
    int run_dir = 0;
    int pending = -1;              // a level turned on the device, not yet come back as the one wanted
    int64_t adopted_at = 0;
    bool given = false;            // a level was given since the last reading
    int echo = -1;                 // ... and what was pending then: that level may be this one coming back
    int level_before = -1;         // the level wanted at the last reading
    int other = -1;                // the level another program last put on it
    int refused = -1;              // the last change not taken for a key press
    int64_t refused_at = 0;
    Dark dark = Dark::No;
    int64_t dark_at = 0;
    bool dark_step = false;        // it went dark by what may have been a step
    bool dark_away = false;        // ... while nobody was there
    int before = -1;               // its brightness before that
    int64_t off_at = -1;           // when it last went dark, not surely by its keys
    int64_t dark_set_at = -1;      // when it was last lit again
    int64_t dark_set_before = -1;  // ... and the time before that
    int late = -1;                 // a write not read back at once
    int64_t late_until = 0;
    int write_level = -1;
    int64_t write_after = 0;
    int missed = 0;                // writes in a row that it didn't read back
};

} // namespace brightness_keys
