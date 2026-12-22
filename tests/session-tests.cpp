// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* What the program does as sessions, monitors and the desktop come and go: the pure decisions
 * (Lightswitch/HdrWish.hpp, HdrProgramsCore.hpp, SilentMonitors.hpp, lighting/IdlePace.hpp). Nothing on the PC is
 * switched or asked. */

#include "HdrProgramsCore.hpp"
#include "HdrWish.hpp"
#include "SilentMonitors.hpp"
#include "lighting/IdlePace.hpp"

#include <cstdio>
#include <random>
#include <string>

static int failures = 0;

static void Check(bool ok, const std::string& what)
{
    if (!ok) {
        failures++;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

static void HdrWishTests()
{
    using hdr_wish::Wish;
    using hdrctl::State;
    {
        Wish w;
        w.Asked(true);
        Check(!w.Finished(true, true, true) && !w.Waits(), "a switch that worked leaves nothing");
        w.Asked(true);
        Check(!w.Finished(true, false, true) && !w.Waits(), "refused with the desktop there: said at once");
        w.Asked(true);
        Check(w.Finished(true, false, false) && w.Waits(), "refused as the PC was locked meanwhile: waits");
        Check(!w.Look(State::Off, false), "not while it is locked");
        Check(!w.Look(State::Unavailable, true) && w.Waits(), "not before the display is back");
        Check(w.Look(State::Off, true) == true, "then it is done");
        w.Asked(true);
        w.Again();
        Check(!w.Finished(true, false, false) && !w.Waits(), "refused again: not a third time");
    }
    {
        Wish w;
        w.Asked(false);
        Check(w.Finished(true, false, true), "asked while the screen saver showed, over by the answer");
        Check(!w.Look(State::On, true) && !w.Waits(), "switched some other way meanwhile: nothing to do");
        w.Asked(false);
        w.Finished(true, false, false);
        w.Asked(true);
        Check(!w.Waits(), "a new switch by hand replaces the wish");
        w.Finished(false, true, true);
        w.OtherAsked();
        Check(!w.Finished(true, false, false) && !w.Waits(), "a refusal of HDR for programs is not the user's wish");
    }

    using hdr_programs::Core;
    const std::wstring game = L"game.exe", none;
    {
        Core c;
        Check(!c.Look(game, State::Off, false).to, "a program that starts on a locked PC: not tried");
        Check(!c.Look(game, State::Off, false).to, "nor at the next look");
        Check(c.Look(game, State::Off, true).to == true, "HDR goes on after the unlock");
        c.Finished(true, false, true);
        Check(c.Look(none, State::On, true).to == false, "and off at the end");
    }
    {
        Core c;
        Check(c.Look(game, State::Off, true).to == true, "started just before the lock");
        c.Finished(false, true, false);
        Check(!c.Look(game, State::Off, false).to && !c.Owes(), "refused as it was locked");
        Check(c.Look(game, State::Off, true).to == true, "once more after the unlock");
        c.Finished(false, true, true);
        Check(!c.Look(game, State::Off, true).to, "refused with the desktop there: that was it");
    }
    {
        Core c;
        c.Look(game, State::Off, false);
        Check(!c.Look(none, State::Off, true).to && !c.on_owed, "ended while locked: nothing left to do");
        c.Look(game, State::Off, false);
        Check(!c.Look(game, State::On, true).to && !c.on_owed, "on already at the unlock: not this one's");
        Check(!c.Look(game, State::Off, true).to, "and a switch off by hand then stands");
    }
}

/// Looks every `step` ms with the input times a scene gives; the time (from the first silent look)
/// at which each verdict first came, or -1
struct Verdicts
{
    int off = -1, in_use = -1;
};
template <typename Input>
static Verdicts Watch(Input last_input_at, int seconds, int step = 5000)
{
    using brightness::SilentMonitors;
    SilentMonitors m;
    const uint64_t start = 1000000;
    m.Start(start);
    Verdicts v;
    for (int t = 0; t <= seconds * 1000; t += t == 0 ? 3000 : step) {
        int64_t input = last_input_at(t);
        auto says = m.Look(start + t, uint64_t(t - input));
        if (says == SilentMonitors::Says::Off && v.off < 0 && t >= 3000)
            v.off = t;
        if (says == SilentMonitors::Says::InUse) {
            v.in_use = t;
            break;
        }
    }
    return v;
}

static void SilentMonitorTests()
{
    Check(Watch([](int) { return -4000; }, 60).off == 3000, "switched off by the button: dark at the confirming look");
    Check(Watch([](int t) { return std::min(t, 1500); }, 60).off == 3000, "the hand leaving the mouse doesn't hold it up");
    {
        auto v = Watch([](int t) { return t < 20000 ? -60000 : t < 21000 ? 20000 : 20500; }, 120);
        Check(v.off == 3000 && v.in_use < 0, "a bump in the dark is no use of the PC");
    }
    {
        auto v = Watch([](int t) { return t - 300; }, 120, 2000);
        Check(v.off < 0 && v.in_use > 0 && v.in_use <= 15000, "typing all the while: never dark");
    }
    {
        // Somebody reading: a scroll every 7 s
        auto v = Watch([](int t) { return t / 7000 * 7000; }, 120, 2000);
        Check(v.in_use > 0 && v.in_use <= 30000 && (v.off < 0 || v.off <= 7000), "reading: known to be in use within half a minute");
    }
    {
        auto v = Watch([](int t) { return t < 60000 ? -5000 : t - 100; }, 120, 2000);
        Check(v.off == 3000 && v.in_use >= 60000 && v.in_use <= 72000, "dark, then used: on again within seconds, not minutes");
    }
    {
        // A mouse jiggler once a minute, with the monitors off
        auto v = Watch([](int t) { return t / 60000 * 60000; }, 1800, 2000);
        Check(v.in_use < 0, "a nudge a minute (a jiggler) doesn't light the room");
    }
    // Whatever the input does, a PC nobody touches ends up dark within a quarter of a minute
    std::mt19937 random(12);
    for (int run = 0; run < 2000; run++) {
        int last = int(random() % 15000);
        auto v = Watch([&](int t) { return std::min(t, last); }, 60, 2000 + int(random() % 3) * 1000);
        Check(v.in_use >= 0 || (v.off >= 3000 && v.off <= last + 16000), "untouched ends dark");
    }
}

static void IdlePaceTests()
{
    using namespace idle_pace;
    Check(Rest(true, false, 1000000, 0) == kFrameMs, "a moving effect keeps its pace");
    Check(Rest(false, false, 1000000, 990000) == kBriskMs, "just changed: every second");
    Check(Rest(false, true, 1000000, 0) == kBriskMs, "looked at: every second");
    Check(Rest(false, false, 1000000, 0) == kCalmMs, "settled and nobody looks: calm");
    Check(kCalmMs * 2 <= 10000, "a still color is still resent every ten seconds");
    Check(RestUntil(5000, 4000) == kBriskMs && RestUntil(5000, 5010) == kBriskMs, "a try that is due");
    Check(RestUntil(5000, 9000) == 4000 && RestUntil(5000, 65000) == 60000, "asleep until the next try");
}

int SessionTests()
{
    IdlePaceTests();
    HdrWishTests();
    SilentMonitorTests();
    return failures;
}
