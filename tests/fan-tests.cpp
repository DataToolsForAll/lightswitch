// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The fan control's decisions against a simulated chip (sim-chip.hpp), in one process. A death at any
 * point is an exception thrown out of the chip's bus: what a killed process leaves is exactly
 * what was done before it. The real processes and real kills are in fan-proof.cpp. */
#include "../lsw-sensors/fan-control.h"
#include "sim-chip.hpp"

#include <cstdio>
#include <memory>

using namespace fans;

namespace {

int failures = 0;

void Check(bool ok, const char* what)
{
    if (!ok) {
        std::printf("FAILED  fans: %s\n", what);
        failures++;
    }
}

struct Killed
{
};

struct World;

struct TestBus : sim::Bus
{
    explicit TestBus(World& w);
    bool Take(uint32_t) override;
    void Give() override { }
    void Before() override;
    World& world;
};

struct World : NoteStore
{
    sim::Chip chip;
    std::vector<uint8_t> stored;
    uint64_t boot = 7;
    bool save_fails = false;
    bool busy = false;
    long until_death = -1; ///< calls left until the process dies, -1: it lives
    long until_reset = -1; ///< calls left until the firmware sets the chip up anew: a sleep, in the middle of a round
    long calls = 0;

    /// The kind of chip every new world gets (sim-chip.hpp); all tests run with both
    static inline bool duty_is_start = false;
    World() { sim::Reset(chip, duty_is_start); }
    void Step()
    {
        calls++;
        if (until_death >= 0 && until_death-- == 0)
            throw Killed();
        if (until_reset >= 0 && until_reset-- == 0)
            sim::PowerOn(chip);
    }
    bool Save(const Note& note) override
    {
        Step();
        if (save_fails)
            return false;
        stored = note.Store();
        Step();
        return true;
    }
    bool Load(Note& note) override { return Note::Load(stored.data(), stored.size(), note); }
    void Clear() override
    {
        Step();
        stored.clear();
        Step();
    }
    uint64_t Boot() override { return boot; }
    bool Settled() { return !Stored().AnyOurs(); }
    Note Stored()
    {
        Note n;
        Load(n);
        return n;
    }
};

TestBus::TestBus(World& w) : Bus(w.chip), world(w) { }
bool TestBus::Take(uint32_t) { return !world.busy; }
void TestBus::Before() { world.Step(); }

/// One process's view: its bus, the chip it found, and the rounds
struct Process
{
    World& world;
    TestBus bus;
    sensors::SuperIo chip;
    std::unique_ptr<Driver> driver;
    Timing timing;

    explicit Process(World& w, Profile profile = Profile::Quieter) : world(w), bus(w)
    {
        chip.Detect(bus, sim::maker, sim::product, true);
        driver = std::make_unique<Driver>(bus, chip, world, profile, timing);
    }
    Driver::State Rounds(int n, uint64_t& now, double speed = 1)
    {
        for (int i = 0; i < n; i++) {
            now += timing.round;
            sim::Pass(world.chip, timing.round / 1000.0 * speed);
            driver->Round(now);
        }
        return driver->state;
    }
};

/// A process that comes after a death: gives back what the note says
bool Heal(World& w)
{
    TestBus bus(w);
    sensors::SuperIo chip;
    chip.Detect(bus, sim::maker, sim::product, true);
    return Recover(bus, chip, w, 1);
}

void CurveTests()
{
    bool ok = true;
    for (Profile p : { Profile::Quieter, Profile::Cooler })
        for (int t = -20; t < 130; t++)
            ok &= Percent(p, t) >= floor_percent && Percent(p, t) <= 100 && Percent(p, t + 1) >= Percent(p, t) && (t < 85 || Percent(p, t) == 100);
    Check(ok, "the curves only rise, from the floor to full");
    Check(Percent(Profile::Quieter, 65) == 42 && Percent(Profile::Cooler, 65) == 77, "between two points");
    Glide g;
    g.Start(30);
    Check(g.Next(Profile::Quieter, 70) == 50 && g.Next(Profile::Quieter, 80) == 75, "up at once");
    Check(g.Next(Profile::Quieter, 79) == 75 && g.Next(Profile::Quieter, 78) == 75, "not down for a degree or two");
    Check(g.Next(Profile::Quieter, 70) == 70 && g.Next(Profile::Quieter, 70) == 65, "down in steps");
}

void NoteTests()
{
    Note n;
    n.chip = 0x8696;
    n.port = 0xA40;
    n.boot = 0x1122334455667788;
    n.count = 2;
    n.fan[0] = { 0, true, 0x82, 90, {}, { 1, 2, 3, 4, 5, 6 } };
    n.fan[1] = { 3, false, 0x80, 92, {}, { 6, 5, 4, 3, 2, 1 } };
    n.fan[1].Use(30);
    n.fan[1].Use(77);
    n.fan[1].Use(100);
    std::vector<uint8_t> s = n.Store();
    Note back;
    Check(s.size() == Note::stored_size && Note::Load(s.data(), s.size(), back) && back.Store() == s, "a note reads back as it was");
    Check(back.AnyOurs() && back.fan[1].Used(255) && back.fan[1].Used(77) && back.fan[1].Used(196) && !back.fan[1].Used(80) && !back.fan[0].Used(77), "with the speeds a fan was given");
    bool refused = true;
    for (size_t i = 0; i < s.size(); i++)
        for (int bit = 0; bit < 8; bit++) {
            auto bad = s;
            bad[i] ^= uint8_t(1 << bit);
            refused &= !Note::Load(bad.data(), bad.size(), back);
        }
    Check(refused, "one bit wrong anywhere: no note");
    Check(!Note::Load(s.data(), s.size() - 1, back) && !Note::Load(nullptr, 0, back), "nor one cut short");
    auto refuses = [&](auto&& change) {
        Note m = n;
        change(m);
        auto b = m.Store();
        return !Note::Load(b.data(), b.size(), back);
    };
    Check(refuses([](Note& m) { m.count = 0; }) && refuses([](Note& m) { m.count = 7; }), "a count that can't be");
    Check(refuses([](Note& m) { m.fan[1].index = 6; }) && refuses([](Note& m) { m.fan[1].index = 0; }), "a fan that can't be, or twice");
    Check(refuses([](Note& m) { m.fan[1].control = 0x02; }), "a fan the board didn't run");
}

void DriveTests()
{
    World w;
    Process p(w);
    uint64_t now = 1000000;
    {
        sensors::Readings r;
        p.chip.Read(p.bus, r);
        sim::Pass(w.chip, 1);
        p.chip.Read(p.bus, r);
        auto offers = Offers(p.bus, p.chip, r);
        int yes = 0, pump = 0;
        for (const Offer& o : offers) {
            yes += o.why == Offer::Why::Yes;
            pump += o.index == 4 && o.why == Offer::Why::Pump;
        }
        Check(offers.size() == 5 && yes == 4 && pump == 1, "the CPU fan and three case fans are offered, the pump isn't");
    }
    Check(p.Rounds(1, now) == Driver::State::Driving && p.driver->note.count == 4, "taken");
    Check(!sim::IsOriginal(w.chip) && w.Stored().count == 4 && w.Stored().AnyOurs(), "with the note kept");
    bool ok = true;
    for (int i = 0; i < 3000; i++) {
        ok &= p.Rounds(1, now) == Driver::State::Driving;
        for (int f = 0; f < 4; f++)
            ok &= w.chip.reg[sim::duty[f]] >= 77 && !sim::Automatic(w.chip, f);
    }
    Check(ok && w.chip.hottest < limit_degrees, "an hour and a half of changing load");
    Check(sim::Automatic(w.chip, 4) && w.chip.reg[sim::control[5]] == 0, "the pump and the fixed fan are left alone");
    Check(p.driver->End(Reason::Stopped) && sim::IsOriginal(w.chip) && w.Settled(), "given back when told to stop");
    Check(!w.chip.wrong, "no other register written, nothing slower than the floor");

    // Cooler than quieter, under the same load
    World a, b;
    Process quiet(a), cool(b, Profile::Cooler);
    uint64_t t1 = 1000000, t2 = 1000000;
    quiet.Rounds(400, t1);
    cool.Rounds(400, t2);
    Check(b.chip.celsius < a.chip.celsius && b.chip.hottest < a.chip.hottest, "Cooler is cooler");
}

void AmissTests()
{
    auto driving = [](World& w, uint64_t& now, auto&& then) {
        Process p(w);
        p.Rounds(20, now);
        const bool taken = p.driver->state == Driver::State::Driving;
        then(p);
        return taken;
    };
    uint64_t now = 1000000;
    {
        World w;
        Check(driving(w, now, [&](Process& p) {
                  w.chip.celsius = 97;
                  p.driver->Round(now += 2000);
                  Check(p.driver->state == Driver::State::Resting && p.driver->reason == Reason::TooHot && sim::IsOriginal(w.chip), "too hot: back at once");
                  p.Rounds(28, now);
                  Check(sim::IsOriginal(w.chip), "and left for a minute");
                  p.Rounds(10, now);
                  Check(p.driver->state == Driver::State::Driving, "then tried again");
              }),
              "driving before the heat");
    }
    {
        World w;
        driving(w, now, [&](Process& p) {
            w.chip.no_temperature = 1;
            p.Rounds(1, now);
            Check(p.driver->state == Driver::State::Driving, "one missing temperature is waited out");
            p.Rounds(3, now);
            Check(p.driver->state == Driver::State::Resting && p.driver->reason == Reason::NoTemperature && sim::IsOriginal(w.chip), "no temperature: back");
            p.Rounds(400, now);
            Check(p.driver->state == Driver::State::Finished && sim::IsOriginal(w.chip) && w.Settled(), "not tried for ever");
        });
    }
    {
        World w;
        driving(w, now, [&](Process& p) {
            w.chip.stuck_temperature = 1;
            p.Rounds(100, now);
            Check(p.driver->state == Driver::State::Driving, "a steady temperature is one");
            p.Rounds(60, now);
            Check(p.driver->reason == Reason::NoTemperature && sim::IsOriginal(w.chip), "one that never moves isn't");
        });
    }
    {
        // Hot for an hour under the board's own control, as a game does it: that isn't something being wrong
        World w;
        driving(w, now, [&](Process& p) {
            for (int i = 0; i < 1800; i++) {
                w.chip.celsius = 93;
                p.driver->Round(now += 2000);
            }
            Check(p.driver->state == Driver::State::Resting && p.driver->reason == Reason::TooHot && sim::IsOriginal(w.chip), "an hour of heat is waited out");
            w.chip.celsius = 45;
            p.Rounds(400, now);
            Check(p.driver->state == Driver::State::Driving, "and the fans are run again after it");
        });
    }
    {
        // A temperature that stands still while the PC idles, night after night
        World w;
        driving(w, now, [&](Process& p) {
            for (int hour = 0; hour < 3; hour++) {
                w.chip.stuck_temperature = 1;
                p.Rounds(1800, now);
                Check(p.driver->state == Driver::State::Resting && p.driver->reason == Reason::NoTemperature && sim::IsOriginal(w.chip), "a temperature that stands still for an hour: the board's");
                w.chip.stuck_temperature = 0;
                w.chip.celsius = 45;
                p.Rounds(60, now);
                Check(p.driver->state == Driver::State::Driving, "ours again once it moves");
            }
        });
    }
    {
        // Something short every hour isn't the same thing six times in a row
        World w;
        driving(w, now, [&](Process& p) {
            for (int hour = 0; hour < 12; hour++) {
                w.chip.no_temperature = 1;
                p.Rounds(5, now);
                w.chip.no_temperature = 0;
                p.Rounds(1800, now);
            }
            Check(p.driver->state == Driver::State::Driving, "a short trouble every hour doesn't end it");
        });
    }
    {
        World w;
        driving(w, now, [&](Process& p) {
            w.chip.standing = 2;
            p.Rounds(3, now);
            Check(p.driver->state == Driver::State::Finished && p.driver->reason == Reason::FanStands && sim::IsOriginal(w.chip), "a fan that stops: back, and left at that");
        });
    }
    {
        World w;
        driving(w, now, [&](Process& p) {
            w.busy = true;
            p.Rounds(2, now);
            Check(p.driver->state == Driver::State::Driving, "a busy bus is waited out");
            p.Rounds(3, now);
            Check(p.driver->reason == Reason::BusBusy && sim::IsOriginal(w.chip), "one that stays busy isn't: back, bus or no bus");
        });
    }
    {
        World w;
        driving(w, now, [&](Process& p) {
            p.driver->Round(now += 3600000);
            Check(p.driver->state == Driver::State::Finished && p.driver->reason == Reason::Slept && sim::IsOriginal(w.chip), "a sleep nobody announced");
        });
        driving(w, now, [&](Process& p) {
            sim::PowerOn(w.chip); // the firmware set the chip up anew
            p.Rounds(1, now);
            Check(p.driver->state == Driver::State::Resting && p.driver->reason == Reason::BoardTookBack && sim::IsOriginal(w.chip), "a chip that was reset");
        });
    }
    {
        World w;
        w.save_fails = true;
        Process p(w);
        p.Rounds(5, now);
        Check(p.driver->state == Driver::State::Finished && p.driver->reason == Reason::NoNote && sim::IsOriginal(w.chip), "no note, no fans");
    }
    {
        World w;
        for (int i = 0; i < 4; i++)
            w.chip.reg[sim::control[i]] &= 0x7F; // FanControl or the like runs them already
        const sim::Chip before = w.chip;
        Process p(w);
        {
            sensors::Readings r;
            sim::Pass(w.chip, 1);
            p.chip.Read(p.bus, r);
            Check(!AnyFor(Offers(p.bus, p.chip, r)), "none to take while another program has them all");
            w.chip.reg[sim::control[2]] |= 0x80;
            Check(AnyFor(Offers(p.bus, p.chip, r)), "one is enough");
            w.chip.reg[sim::control[2]] &= 0x7F;
        }
        p.Rounds(5, now);
        bool same = true;
        for (int i = 0; i < 4; i++)
            same &= w.chip.reg[sim::control[i]] == before.reg[sim::control[i]] && w.chip.reg[sim::duty[i]] == before.reg[sim::duty[i]];
        Check(p.driver->state == Driver::State::Finished && p.driver->reason == Reason::NothingToTake && same && w.stored.empty(),
              "fans another program runs are left alone");
    }
}

/// The PC sleeps in the middle of a round that sets the fans faster, and the firmware sets the chip up anew
void SleepTests()
{
    int points = 0, blind = 0;
    bool back = true, goes_on = true, again = true;
    for (bool takes : { false, true })
        for (long at = 0;; at++) {
            World w;
            Process p(w);
            uint64_t now = 1000000;
            p.Rounds(5, now);
            w.chip.takes_always = takes;
            w.chip.celsius = 72;
            const long before = w.calls;
            w.until_reset = at;
            p.driver->Round(now += 2000);
            if (w.until_reset >= 0)
                break; // the round has no more calls
            points += w.calls > before;
            blind += w.chip.wrong != 0;
            p.driver->Round(now += 2000);
            back &= sim::IsOriginal(w.chip) && w.Settled();
            goes_on &= p.driver->state == Driver::State::Resting && p.driver->reason == Reason::BoardTookBack;
            w.chip.takes_always = 0;
            w.chip.celsius = 45;
            p.Rounds(40, now);
            again &= p.driver->state == Driver::State::Driving;
        }
    Check(points > 100, "sleeps at any call of a round");
    Check(back, "the fans are the board's after each, its curve as it was");
    Check(goes_on && again, "and are taken again later");
    // (between its last look and the write that follows there is always a moment)
    Check(blind <= 4 * 3, "a fan the board runs is all but never written to");
    if (blind > 4 * 3)
        std::printf("        at %d of %d calls\n", blind, points);
}

void RivalTests()
{
    uint64_t now = 1000000;
    // It starts while the fans are ours: what it finds, and will put back when it ends, is ours. When it first
    // sets one, ours may have changed many times since.
    for (int then = 0; then < 3; then++) {
        World w;
        Process p(w);
        p.Rounds(20, now);
        const uint8_t found_control = w.chip.reg[sim::control[1]], found_duty = w.chip.reg[sim::duty[1]];
        w.chip.celsius += 15;
        p.Rounds(10, now);
        Check(w.chip.reg[sim::duty[1]] != found_duty, "ours have changed since");
        auto rival = [&] {
            w.chip.reg[sim::control[1]] = 0x00;
            w.chip.reg[sim::duty[1]] = 200;
        };
        rival();
        if (then == 0) {
            p.Rounds(1, now);
            Check(p.driver->state == Driver::State::Finished && p.driver->reason == Reason::OtherProgram, "another program: left at that");
        } else if (then == 1) {
            Heal(w); // we died before we saw it
        } else {
            p.driver->End(Reason::Stopped); // or were switched off
        }
        Check(sim::IsOriginal(w.chip) && w.Settled(), "everything back first");
        // The reader's looks from now on
        TestBus bus(w);
        sensors::SuperIo chip;
        chip.Detect(bus, sim::maker, sim::product, true);
        Seen seen;
        bool undone = false;
        for (int i = 0; i < 20; i++) {
            rival();
            undone |= UndoLeft(bus, chip, w.Stored(), seen, 3);
        }
        Check(!undone && w.chip.reg[sim::duty[1]] == 200, "it keeps its fan");
        w.chip.reg[sim::control[1]] = found_control;
        w.chip.reg[sim::duty[1]] = found_duty;
        Check(!UndoLeft(bus, chip, w.Stored(), seen, 3) && !UndoLeft(bus, chip, w.Stored(), seen, 3) && !sim::IsOriginal(w.chip), "two looks to be sure");
        Check(UndoLeft(bus, chip, w.Stored(), seen, 3) && sim::IsOriginal(w.chip), "what it put back was ours: undone");
        int times = 1;
        for (int i = 0; i < 60; i++) {
            w.chip.reg[sim::control[1]] = found_control;
            w.chip.reg[sim::duty[1]] = found_duty;
            times += UndoLeft(bus, chip, w.Stored(), seen, 3);
        }
        Check(times == 3, "but not for ever: then it is meant");
        // Its own speed happens to be one of ours, and what it puts back in the end is another
        const uint8_t own = found_duty == 128 ? 77 : 128;
        Note any = w.Stored();
        memset(any.fan[1].used, 0xFF, sizeof(any.fan[1].used));
        for (int i = 0; i < 60; i++) {
            w.chip.reg[sim::control[1]] = found_control;
            w.chip.reg[sim::duty[1]] = own;
            UndoLeft(bus, chip, any, seen, 3);
        }
        Check(!sim::Automatic(w.chip, 1), "left to it");
        w.chip.reg[sim::duty[1]] = found_duty;
        for (int i = 0; i < 3; i++)
            UndoLeft(bus, chip, any, seen, 3);
        Check(sim::IsOriginal(w.chip), "undone all the same when it ends");
        Check(!w.chip.wrong, "no other register written");
    }
    // Run again meanwhile, without the fan it has: the note still knows that one, and the rounds undo it too
    World w;
    uint8_t found_control, found_duty;
    {
        Process p(w);
        p.Rounds(20, now);
        found_control = w.chip.reg[sim::control[1]];
        found_duty = w.chip.reg[sim::duty[1]];
        p.driver->End(Reason::Stopped);
    }
    w.chip.reg[sim::control[1]] = 0x00;
    w.chip.reg[sim::duty[1]] = 200;
    Process p(w);
    p.Rounds(5, now);
    Check(p.driver->state == Driver::State::Driving && p.driver->mine == 3 && w.Stored().count == 4 && w.chip.reg[sim::duty[1]] == 200, "three taken, the fourth remembered");
    w.chip.reg[sim::control[1]] = found_control;
    w.chip.reg[sim::duty[1]] = found_duty;
    p.Rounds(3, now);
    Check(sim::Automatic(w.chip, 1) && p.driver->state == Driver::State::Driving, "undone while the others run");
    Check(p.driver->End(Reason::Stopped) && sim::IsOriginal(w.chip) && !w.chip.wrong, "and all back");
}

void BootTests()
{
    uint64_t now = 1000000;
    auto left = [&](World& w) {
        Process p(w);
        p.Rounds(20, now);
        w.boot++; // and now Windows has started again
    };
    World same;
    left(same);
    Check(Heal(same) && sim::IsOriginal(same.chip), "a warm start that left the chip alone: undone");
    World fresh;
    left(fresh);
    sim::PowerOn(fresh.chip);
    Check(Heal(fresh) && sim::IsOriginal(fresh.chip) && fresh.stored.empty(), "a chip the firmware set up anew");
    World changed;
    left(changed);
    sim::PowerOn(changed.chip);
    changed.chip.reg[sim::control[0]] = 0x00; // set to a fixed speed in the firmware since
    changed.chip.reg[sim::duty[0]] = 140;
    const uint8_t fixed = changed.chip.reg[sim::duty[0]];
    Check(Heal(changed) && changed.chip.reg[sim::control[0]] == 0x00 && changed.chip.reg[sim::duty[0]] == fixed && changed.stored.empty(), "the firmware's new choice stands");
}

/// Dies at every single call to the chip or the note, then at every call of whoever comes after it
void DeathTests()
{
    long points = 0, twice = 0, left_ours = 0;
    bool all_back = true, all_back_twice = true, nothing_wrong = true;
    for (long at = 0;; at++) {
        World w;
        sim::Pass(w.chip, 1);
        bool died = false;
        try {
            w.until_death = at;
            Process p(w);
            uint64_t now = 1000000;
            p.Rounds(1, now);
            w.chip.celsius += 9; // so that every fan gets a new duty
            p.Rounds(2, now);
            w.chip.celsius -= 9;
            p.Rounds(1, now);
            p.driver->End(Reason::Stopped);
        } catch (const Killed&) {
            died = true;
        }
        w.until_death = -1;
        if (!died) {
            Check(sim::IsOriginal(w.chip) && w.Settled(), "without a death too");
            break;
        }
        points++;
        const World snapshot = w;
        const long before = w.calls;
        left_ours += !sim::IsOriginal(w.chip);
        all_back &= Heal(w) && sim::IsOriginal(w.chip) && w.Settled();
        nothing_wrong &= !w.chip.wrong;
        if (sim::IsOriginal(snapshot.chip) && at % 16)
            continue;
        const long calls = w.calls - before;
        for (long second = 0; second < calls; second++) {
            World v = snapshot;
            v.until_death = second;
            try {
                Heal(v);
            } catch (const Killed&) {
            }
            v.until_death = -1;
            twice++;
            all_back_twice &= Heal(v) && sim::IsOriginal(v.chip) && v.Settled();
            nothing_wrong &= !v.chip.wrong;
        }
    }
    Check(points > 400 && left_ours > 100, "deaths while the fans were ours");
    Check(all_back, "a death at any call: everything back");
    Check(twice > 5000 && all_back_twice, "and a second one at any call of the repair");
    Check(nothing_wrong, "and never another register");
}

} // namespace

int FanTests()
{
    CurveTests();
    NoteTests();
    for (bool kind : { false, true }) {
        World::duty_is_start = kind;
        DriveTests();
        AmissTests();
        SleepTests();
        RivalTests();
        BootTests();
        DeathTests();
    }
    return failures;
}
