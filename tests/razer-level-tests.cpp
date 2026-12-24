// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The brightness keys of a Razer keyboard against everything else that changes its brightness
 * (Lightswitch/lighting/BrightnessKeys.hpp): single readings, then long made-up days at the PC with
 * a keyboard, its owner and Synapse, all of them invented here. No device, no clock. */

#include "lighting/BrightnessKeys.hpp"
#include "lighting/LookAdoption.hpp"

#include <cstdint>
#include <cstdio>
#include <functional>
#include <random>
#include <string>

using namespace brightness_keys;

static int failures = 0;

static void Check(bool ok, const char* what, const std::string& detail = {})
{
    if (!ok && ++failures <= 25)
        std::printf("FAIL: razer level: %s%s%s\n", what, detail.empty() ? "" : ": ", detail.c_str());
}

namespace {

/// Readings by hand
struct Hand
{
    Watch watch;
    Watch::Now now;
    bool synapse = true;
    explicit Hand(int level, int original = 255)
    {
        now.ms = 1000000;
        now.input = now.ms;
        now.level = level;
        now.original = original;
        At(0, Raw(level));
    }
    Action At(int64_t after, int raw, bool used = true)
    {
        now.ms += after;
        if (used)
            now.input = now.ms;
        return watch.Read(raw, now, [this] { return synapse; });
    }
    /// So long without a change
    Action Quiet(int64_t ms, int raw, bool used)
    {
        Action a;
        for (; ms > 0 && a.what == Action::Nothing; ms -= 250)
            a = At(250, raw, used);
        return a;
    }
};

bool Is(const Action& a, Action::What what, int value = 0)
{
    return a.what == what && (what == Action::Nothing || a.value == value);
}

void Readings()
{
    {
        Hand h(40); // 41 of 255
        Check(Is(h.At(250, 54), Action::Adopt, 46), "a step up");
        h.now.level = 46;
        Check(Is(h.At(250, 54), Action::Nothing), "taken: nothing more");
        Check(Is(h.At(250, 28), Action::Adopt, 33), "two steps down");
        Check(Is(h.At(100, 15), Action::Adopt, 24), "a third, before the level has come back");
        Check(Is(h.At(100, 0), Action::Adopt, 0), "down to 0 in steps, at once");
        h.now.level = 0;
        Check(Is(h.Quiet(600000, 0, false), Action::Nothing), "it stays dark");
        Check(Is(h.At(250, 255, true), Action::Set, 0), "Synapse's level at the first input: dark again");
        h.watch.Wrote(true, 0, 0, 0, h.now.ms);
        Check(Is(h.At(30000, 0), Action::Nothing), "dark still");
        h.At(250, 0);
        Check(Is(h.At(250, 13), Action::Adopt, 23), "a key up lights it");
    }
    {
        Hand h(60); // 92
        Check(Is(h.Quiet(600000, 92, false), Action::Nothing), "nothing while away");
        Check(Is(h.At(250, 0, false), Action::Set, 92), "switched off by Synapse while nobody is there: lit again at once");
        h.watch.Wrote(true, 92, 92, 60, h.now.ms);
        Check(Is(h.Quiet(600000, 92, false), Action::Nothing), "and it stays lit");
        Check(Is(h.At(250, 255, true), Action::Set, 92), "Synapse's own level at the return is not taken");
        h.watch.Wrote(true, 92, 92, 60, h.now.ms);
        Check(Is(h.At(250, 105), Action::Adopt, 64), "but a key right after is");
    }
    {
        Hand h(60);
        h.Quiet(600000, 92, false);
        Check(Is(h.At(250, 0, false), Action::Set, 92), "switched off: lit again");
        h.watch.Wrote(true, 92, 0, 60, h.now.ms);
        Check(Is(h.Quiet(5000, 0, true), Action::Set, 92), "one that ignored it is tried again soon");
        h.watch.Wrote(true, 92, 0, 60, h.now.ms);
        Check(Is(h.Quiet(20000, 0, true), Action::Nothing), "a device that ignores it is not written all the time");
        Check(Is(h.Quiet(20000, 0, true), Action::Set, 92), "but again after a while");
    }
    {
        Hand h(20); // 10: one step from 0, and nobody there
        h.Quiet(630000, 10, false);
        Check(Is(h.At(250, 0, false), Action::Nothing), "a dim one, half a minute off Synapse's time: it may have been a key");
        Hand due(20);
        due.Quiet(599500, 10, false);
        Check(Is(due.At(750, 0, false), Action::Set, 10), "but not right when Synapse's ten minutes are over");
    }
    {
        Hand h(20); // 10: one step from 0
        Check(Is(h.At(250, 0), Action::Nothing), "one step to 0 beside Synapse: a moment");
        Check(Is(h.Quiet(5000, 0, true), Action::Adopt, 0), "then it was the key");
        Hand alone(60);
        alone.synapse = false;
        Check(Is(alone.At(250, 0), Action::Adopt, 0), "without Synapse a jump to 0 is a key too");
        alone.now.level = 0;
        alone.At(250, 0);
        Check(Is(alone.At(250, 255), Action::Adopt, 100), "and one back");
    }
    {
        Hand h(20);
        h.At(250, 0);
        h.now.lit = false;
        h.Quiet(1000, 0, true);
        h.now.lit = true;
        Check(Is(h.Quiet(10000, 0, true), Action::Set, 10), "dark together with the PC's lights: not the key");
        Hand slider(60);
        slider.At(250, 0);
        slider.watch.LevelGiven();
        slider.now.level = 70;
        Check(Is(slider.At(250, 0), Action::Set, 125), "the slider lights it at once");
    }
    {
        Hand h(60);
        h.watch.Unread(h.now.ms + 10, false);
        Check(Is(h.At(7000, 0), Action::Set, 92), "off for a while and back at 0: it lost its setting");
        Hand left(60);
        left.watch.Unread(left.now.ms + 10, true);
        Check(Is(left.At(1000, 255), Action::Set, 92), "gone from USB and back at its own level");
        Hand busy(60);
        busy.watch.Unread(busy.now.ms + 10, false);
        Check(Is(busy.At(500, 79), Action::Adopt, 56), "one answer missed: a key still counts");
    }
    {
        Hand h(40);
        h.now.settling = true;
        Check(Is(h.At(250, 114), Action::Set, 41), "a jump while Synapse sets it up");
        h.watch.Wrote(true, 41, 41, 40, h.now.ms);
        Check(Is(h.At(250, 54), Action::Adopt, 46), "a step then");
        h.now.level = 46;
        h.At(250, 54);
        Check(Is(h.At(250, 0), Action::Set, 54), "to 0 at once then");
        Hand unreached(40);
        unreached.now.settling = true;
        unreached.watch = {};
        unreached.At(250, 200);
        Check(Is(unreached.At(250, 187), Action::Set, 41), "nothing before Lightswitch's level was there");
        Hand own(40, 50);
        own.now.settling = true;
        Check(Is(own.At(250, 50), Action::Set, 41), "a small step that ends at the device's own level");
        own.watch.Wrote(true, 41, 41, 40, own.now.ms);
        Check(Is(own.At(500, 50), Action::Adopt, 44), "pressed again: the key's");
    }
    {
        Hand h(60);
        h.At(250, 105);  // a key, but Lightswitch shows an alert and doesn't take it
        Check(Is(h.Quiet(20000, 105, true), Action::Set, 92), "a level not taken goes back after a while");
        h.watch.Wrote(true, 92, 105, 60, h.now.ms);
        Check(Is(h.At(250, 92), Action::Nothing), "a write that landed late is no key");
        Hand none(-1);
        Check(Is(none.At(250, 40), Action::Nothing), "no level given");
    }
    {
        Hand h(33);
        h.Quiet(300000, 28, false);
        Check(Is(h.At(250, 255), Action::Set, 28), "off and on again between two readings, as somebody comes back");
        Hand set_up(39, 32);
        set_up.now.settling = true;
        set_up.At(250, 32); // Synapse's level, undone
        set_up.watch.Wrote(true, 39, 39, 39, set_up.now.ms);
        set_up.Quiet(600000, 39, true);
        Check(Is(set_up.At(250, 0), Action::Set, 39), "much later it is set up anew, by way of 0");
        set_up.watch.Wrote(true, 39, 39, 39, set_up.now.ms);
        Check(Is(set_up.At(2000, 32), Action::Set, 39), "and Synapse's level again isn't a key pressed again");
        Hand key(33);
        key.Quiet(300000, 28, false);
        Check(Is(key.At(250, 41), Action::Adopt, 40), "a key as somebody comes back");
    }
    {
        // Synapse's level lands right after a key press: no step of that run
        Hand h(40);
        h.now.settling = true;
        Check(Is(h.At(250, 54), Action::Adopt, 46), "a key soon after an unlock");
        h.now.level = 46;
        h.At(100, 54);
        Check(Is(h.At(100, 255), Action::Set, 54), "then Synapse's own level: undone, not taken for the key's next step");
        Hand down(80); // 163
        down.now.settling = true;
        Check(Is(down.At(250, 150), Action::Adopt, 77), "a key down");
        down.now.level = 77;
        down.At(100, 150);
        Check(down.At(100, 0).what == Action::Set, "then set to 0 by Synapse: lit again");
        Hand held(100);
        held.At(250, 242);
        held.now.level = Percent(242);
        Check(Is(held.At(250, 190), Action::Adopt, 86), "a key held is a run still");
        held.now.level = 86;
        Check(Is(held.At(100, 150), Action::Adopt, 77), "also read more often");
    }
    {
        Hand h(20); // 10: one step from 0
        h.synapse = false;
        h.now.settling = true;
        Check(Is(h.At(250, 0), Action::Adopt, 0), "without Synapse a step to 0 counts at once, also right after a start");
        Hand refused(60);
        refused.watch.Unread(refused.now.ms + 10, true);
        Check(Is(refused.At(300, 79), Action::Adopt, 56), "one call refused by Windows loses no key");
    }
    {
        Hand h(0);
        h.watch.LevelGiven();
        h.now.level = 60;
        Check(Is(h.At(250, 13), Action::Set, 92), "a key as the lights come on again doesn't count from 0");
        h.watch.Wrote(true, 92, 92, 60, h.now.ms);
        Check(Is(h.At(250, 105), Action::Adopt, 64), "but the next one does");
        Hand out(0);
        out.At(250, 13); // (not taken: its lights are out)
        out.watch.LevelGiven();
        out.now.level = 20;
        Check(Is(out.At(250, 26), Action::Set, 10), "nor do more of them, begun while they were out");
        Hand undone(20);
        undone.now.settling = true;
        undone.At(250, 0);
        undone.watch.Wrote(true, 10, 10, 20, undone.now.ms);
        undone.watch.LevelGiven();
        undone.now.level = 25;
        undone.watch.Wrote(true, 16, 16, 25, undone.now.ms);
        undone.At(250, 16);
        Check(Is(undone.At(250, 0), Action::Set, 16), "undone before another level was given is no key pressed again");
        Hand rest(43);
        rest.synapse = false;
        rest.Quiet(120000, Raw(43), false);
        Check(Is(rest.At(250, 0, false), Action::Adopt, 0), "without Synapse quick presses to 0 count after a rest too");
        Hand echo(20);
        echo.synapse = false;
        Check(Is(echo.At(250, 0), Action::Adopt, 0), "turned to 0");
        echo.now.level = 0;
        echo.watch.LevelGiven(); // (that level coming back)
        Check(Is(echo.At(250, 13), Action::Adopt, 23), "and up again at once");
        echo.now.level = 23;
        echo.watch.LevelGiven();
        Check(Is(echo.At(100, 26), Action::Adopt, 32), "and the next step");
    }
    Check(IsSynapse(L"razerappengine.exe") && !IsSynapse(L"RzSDKService.exe") && !IsSynapse(L""), "Synapse's programs");
    using Files = std::vector<std::wstring>;
    Check(SynapseShowsColors(Files { L"Razer Synapse 3.exe", L"Razer Central.exe" }), "Synapse 3 shows other programs' colors");
    Check(!SynapseShowsColors(Files { L"Razer Central.exe", L"razerappengine.exe" }) && !SynapseShowsColors(Files {}),
          "Synapse 4 doesn't, nor does none");
    Check(KeyReach(250) == 30 && KeyReach(1050) > 100 - 2 && KeyReach(100000) == 99, "how far keys get");
}

/// A keyboard, its owner, Synapse and Lightswitch
struct World
{
    std::mt19937 rng;
    int64_t t = 10000000;
    // the keyboard
    int raw = 255, stored = 255;
    bool on = true;
    int late_raw = -1;
    int64_t late_at = 0;
    // its owner
    int64_t input;
    bool present = true;
    // Synapse
    bool synapse = true;
    int own = 255;
    int64_t off_after = 0;         ///< switches off after so long without input (0: it doesn't)
    bool off = false, locked = false;
    int64_t restore_at = -1;
    // Lightswitch
    Watch watch;
    int level = 60, shown = 60;    ///< its look's level, and what the driver was given (0 while the lights are out)
    int64_t level_at = 0;
    int64_t settling_until = 0;
    int64_t next_read = 0;
    int64_t black_since = -1;
    bool black = false;            ///< nobody is looking: its lights are out
    int original = -1;
    int trouble = 0;               ///< of 1000 calls so many fail or are slow
    std::string story;

    explicit World(uint32_t seed) : rng(seed), input(t) { }
    int Random(int from, int to) { return std::uniform_int_distribution<int>(from, to)(rng); }

    void Lightswitch()
    {
        if (const int now_level = black ? 0 : level; now_level != shown && t >= level_at) {
            shown = now_level;
            watch.LevelGiven();
        }
        if (t < next_read)
            return;
        const bool slow = Random(0, 999) < trouble;
        if (slow && Random(0, 2)) {
            next_read = t + Random(300, 900);
            return;
        }
        if (!on || slow) {
            watch.Unread(t, false);
            next_read = t + (watch.Gone(t) ? 2000 : 250);
            return;
        }
        if (original < 0)
            original = raw;
        Watch::Now n;
        n.ms = t;
        n.input = input;
        n.settling = t < settling_until;
        if (!black)
            black_since = -1;
        else if (black_since < 0)
            black_since = t;
        n.lit = black_since < 0 || t - black_since < 1000;
        n.level = shown;
        n.original = original;
        Action a = watch.Read(raw, n, [this] { return synapse; });
        if (a.what == Action::Adopt) {
            // (taken as Lighting.cpp takes it, and back a frame later)
            if (lighting::adoption::TakesDeviceLevel(black, false, false)) {
                if (Raw(a.value) != Raw(level))
                    level = a.value;
                shown = level; // (no LevelGiven: it is the level turned on the device)
            }
        } else if (a.what == Action::Set) {
            const int how = Random(0, 999);
            bool ok = how >= trouble;
            if (ok && how < 2 * trouble) {
                late_raw = a.value; // taken, and shown a moment later
                late_at = t + 300;
            } else if (ok) {
                raw = a.value;
            }
            watch.Wrote(ok, a.value, raw, shown, t);
        }
        next_read = t + (watch.Moving(t) ? 100 : 250) + Random(5, 40);
    }

    void Tick()
    {
        t += 10;
        if (late_raw >= 0 && t >= late_at)
            raw = std::exchange(late_raw, -1);
        if (present && Random(0, 99) < 5)
            input = t;
        if (synapse && on) {
            if (off_after && !off && t - input >= off_after) {
                off = true;
                raw = 0;
            } else if (off && !locked && restore_at < 0 && t - input < 1000) {
                restore_at = t + Random(0, 2000);
            }
            if (restore_at >= 0 && t >= restore_at) {
                restore_at = -1;
                off = false;
                raw = own;
            }
        }
        Lightswitch();
    }
    void Pass(int64_t ms)
    {
        for (int64_t end = t + ms; t < end;)
            Tick();
    }

    void Key(int dir) { raw = std::clamp(raw + dir * 13, 0, 255); }
    std::string Where() const
    {
        return story + " -> raw " + std::to_string(raw) + ", level " + std::to_string(level) + ", Synapse's " + std::to_string(own);
    }
    /// ... at the level Lightswitch had (the device may be a little off it: see At)
    void AtLevel(int expect, const char* what)
    {
        Pass(15000);
        for (int i = 0; i < 5 && !(level == expect && At(raw, level)); i++)
            Pass(10000);
        Check(level == expect && At(raw, level), what, "expected " + std::to_string(expect) + "%, " + Where());
    }
    /// Quiet for a while, then the device and Lightswitch must be at one level: `expect` (raw)
    void Agree(int expect, const char* what)
    {
        Pass(15000);
        // (a write that failed or landed late may need one more try)
        for (int i = 0; i < 5 && !(raw == expect && At(raw, level)); i++)
            Pass(10000);
        Check(raw == expect && At(raw, level), what, "expected " + std::to_string(expect) + ", " + Where());
    }

    /// Its owner presses a brightness key a few times. One who sees the last press undone presses
    /// again (that may be needed once, when Synapse is about: see `theirs` in Watch::Read)
    void Press(int dir, int times, const char* what)
    {
        story += dir > 0 ? " +" : " -";
        story += std::to_string(times);
        int expect = raw;
        for (int i = 0; i < times; i++) {
            Key(dir);
            expect = std::clamp(expect + dir * 13, 0, 255);
            if (Random(0, 3) == 0)
                input = t; // (Windows does not hear of every brightness key)
            Pass(Random(80, 450));
        }
        for (int again = 0; again < 2; again++) {
            for (int64_t wait = 0; wait < 3500 && raw == expect; wait += 10)
                Tick();
            if (raw == expect)
                break;
            int64_t wait = 0;
            for (; wait < 700; wait += 10)
                Tick();
            story += "!";
            Check(synapse || trouble, "without Synapse no press has to be made twice", Where());
            int steps = (std::abs(expect - raw) + 12) / 13;
            for (int i = 0; i < steps; i++) {
                Key(dir);
                Pass(Random(80, 250));
            }
            expect = raw;
        }
        /* (one step to 0 with nobody about is dark at once, but only taken for the keys' once
         * somebody is there and Synapse hasn't lit it again) */
        if (raw == 0 && expect == 0 && !present)
            return;
        Agree(expect, what);
    }
    /// ... or holds it
    void Hold(int dir, const char* what)
    {
        story += dir > 0 ? " hold+" : " hold-";
        const int to = dir > 0 ? 255 : 0;
        Key(dir);
        Pass(Random(250, 500));
        while (raw != to) {
            Key(dir);
            Pass(Random(3, 12) * 10);
        }
        for (int again = 0; again < 2 && raw == to; again++) {
            for (int64_t wait = 0; wait < 3500 && raw == to; wait += 10)
                Tick();
            if (raw != to) {
                Pass(700);
                story += "!";
                while (raw != to) { // (undone near its end: see Press)
                    Key(dir);
                    Pass(100);
                }
            }
        }
        Agree(to, what);
    }
    void Away(int64_t ms)
    {
        story += " away" + std::to_string(ms / 1000);
        present = false;
        Pass(ms);
    }
    void Back()
    {
        story += " back";
        present = true;
        input = t;
    }
};

void Days(bool with_synapse, uint32_t seeds)
{
    for (uint32_t seed = 1; seed <= seeds; seed++) {
        World w(seed * 7919 + with_synapse);
        w.synapse = with_synapse;
        w.own = w.Random(0, 2) ? 255 : w.Random(5, 255);
        w.raw = w.stored = w.own;
        w.level = w.shown = w.Random(1, 100);
        w.trouble = w.Random(0, 2) ? 0 : 20;
        w.off_after = with_synapse && w.Random(0, 3) ? w.Random(1, 10) * 60000LL : 0;
        w.settling_until = w.t + 180000;
        w.story = "seed " + std::to_string(seed) + ":";
        w.AtLevel(w.level, "opened: set to the level");
        for (int step = 0; step < 14; step++) {
            const int before = w.level;
            switch (w.Random(0, 9)) {
            case 0:
            case 1:
                w.Press(w.Random(0, 1) ? 1 : -1, w.Random(1, 6), "keys are followed");
                break;
            case 2:
                w.Hold(w.Random(0, 1) ? 1 : -1, "a key held is followed to the end");
                break;
            case 3: { // the slider, also from 0
                w.level = w.Random(0, 100);
                w.level_at = w.t + 40;
                w.story += " slider" + std::to_string(w.level);
                w.AtLevel(w.level, "the slider sets it");
                break;
            }
            case 4:
            case 5: { // away, and whatever Synapse does then
                const int raw_before = w.raw;
                const int64_t quiet = w.off_after;
                w.Away(w.Random(1, 900) * 1000LL);
                Check(w.level == before, "nothing is taken while nobody is there", w.Where());
                if (!w.off)
                    Check(w.raw == raw_before, "nor changed", w.Where());
                w.Back();
                w.off_after = 0; // (it may still be waiting to light it again)
                w.Pass(20000);
                w.AtLevel(before, "Synapse's level at the return is not taken");
                w.off_after = quiet;
                break;
            }
            case 6: { // its keys, with nobody at the mouse or the other keys
                w.off_after = 0;
                w.Away(120000);
                w.Press(w.Random(0, 1) ? 1 : -1, w.Random(1, 4), "keys are followed after a rest");
                w.Back();
                w.Agree(w.raw, "and stay");
                w.off_after = with_synapse ? 300000 : 0;
                break;
            }
            case 7: { // power lost: it starts with its stored brightness, or dark
                w.story += " off/on";
                w.on = false;
                w.Pass(w.Random(6, 90) * 1000LL);
                w.raw = w.Random(0, 1) ? w.stored : 0;
                w.on = true;
                w.AtLevel(before, "a setting that was lost is repaired, and the level kept");
                break;
            }
            case 8: { // locked, unlocked: Synapse sets it up again
                w.story += " lock";
                w.input = w.t;
                w.Pass(w.Random(0, 2000));
                if (with_synapse && w.Random(0, 1)) {
                    w.raw = 0;
                    w.off = true;
                }
                w.locked = true;
                w.black = true;
                w.present = false;
                w.Pass(w.Random(3, 400) * 1000LL);
                if (w.Random(0, 1)) { // somebody tries its keys, dark as it is
                    w.story += " dark+";
                    for (int i = w.Random(1, 4); i > 0; i--) {
                        w.Key(1);
                        w.Pass(w.Random(80, 400));
                    }
                    // (one whose own level is 0 is turned up by them as soon as the lights are back)
                    w.Pass(before == 0 || w.Random(0, 1) ? 12000 : 300);
                }
                Check(w.level == before, "its keys save nothing while the lights are out", w.Where());
                w.off = w.locked = false;
                w.restore_at = -1;
                w.black = false;
                w.present = true;
                w.input = w.t;
                w.settling_until = w.t + 180000;
                w.Pass(w.Random(2000, 100000));
                if (with_synapse) {
                    if (w.Random(0, 1)) {
                        w.raw = 0;
                        w.Pass(w.Random(10, 2000));
                    }
                    w.raw = w.own;
                }
                w.AtLevel(before, "set up by Synapse after an unlock: at the level again");
                w.Press(w.Random(0, 1) ? 1 : -1, w.Random(1, 3), "keys are followed right after an unlock");
                /* Synapse's level landing within the same second as a press (a level so near that a
                 * held key could have gone there can't be told from it) */
                if (with_synapse && !w.trouble && w.t < w.settling_until - 30000 && w.raw + 13 <= 255 && std::abs(w.own - w.raw - 13) > 130) {
                    w.Key(1);
                    w.Pass(w.Random(300, 900));
                    const int pressed = w.level;
                    w.story += " +/Synapse";
                    w.raw = w.own;
                    w.AtLevel(pressed, "Synapse's level right after a press is not taken");
                }
                break;
            }
            case 9: { // turned dark by its keys, for the night
                w.Hold(-1, "dark by its keys");
                const int64_t end = w.t + w.Random(1, 20) * 60000LL;
                w.present = w.Random(0, 1);
                while (w.t < end) {
                    w.Pass(10000);
                    Check(w.level == 0 && w.raw == 0, "it stays dark", w.Where());
                }
                w.Back();
                w.Agree(0, "also when somebody is back");
                w.Press(1, w.Random(1, 3), "a key up lights it again");
                break;
            }
            }
            if (failures > 40)
                return;
        }
    }
}

} // namespace

int RazerLevelTests()
{
    Readings();
    /* (tried with 17,000 of them, which take two minutes. One fails, and has to: two minutes after
     * the last input, three presses between two readings took a dim keyboard from 39 to 0, which
     * looks just like Synapse's idle switch-off. It is lit again when somebody is back.) */
    Days(true, 60);
    Days(false, 25);
    return failures;
}
