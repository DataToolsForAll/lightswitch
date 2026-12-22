// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "fan-control.h"

#include <algorithm>
#include <cstring>

namespace fans {

using sensors::Hold;
using sensors::IteControl;
using sensors::ite_curve;
using sensors::ite_duty;
using sensors::Lpc;
using sensors::Readings;
using sensors::SuperIo;

namespace {

constexpr uint8_t automatic = 0x80; ///< a control register's bit 7: the board's own control runs the fan
constexpr int max_rests = 5;        ///< tries after a temperature problem, for one start of the worker

uint8_t DutyOf(int percent) { return uint8_t((std::clamp(percent, floor_percent, 100) * 255 + 50) / 100); }

/* The only two registers of a fan that are ever written: its control and its duty, by the fan's
 * number, so no other register can be reached from here. */
bool Out(Lpc& bus, const SuperIo& chip, unsigned reg, uint8_t value)
{
    return bus.PortOut(chip.port + 5u, reg) && bus.PortOut(chip.port + 6u, value);
}
bool SetControl(Lpc& bus, const SuperIo& chip, unsigned fan, uint8_t value)
{
    return chip.ite && fan < chip.ite->controls && fan < max_controlled && Out(bus, chip, IteControl(*chip.ite, fan), value);
}
bool SetDuty(Lpc& bus, const SuperIo& chip, unsigned fan, uint8_t value)
{
    return chip.ite && fan < chip.ite->controls && fan < max_controlled && Out(bus, chip, ite_duty[fan], value);
}

bool In(Lpc& bus, const SuperIo& chip, unsigned reg, uint8_t& value)
{
    unsigned v = 0;
    if (!chip.ControllerIn(bus, reg, v))
        return false;
    value = uint8_t(v);
    return true;
}

/// The registers of a fan's own curve, from its first: the fourth is its duty, which changes
constexpr uint8_t curve_at[6] = { 0, 1, 2, 4, 5, 6 };

bool SameCurve(Lpc& bus, const SuperIo& chip, const Note::Fan& fan)
{
    for (unsigned i = 0; i < std::size(fan.curve); i++) {
        uint8_t v = 0;
        if (!In(bus, chip, ite_curve[fan.index] + curve_at[i], v) || v != fan.curve[i])
            return false;
    }
    return true;
}

uint32_t Crc(const uint8_t* data, size_t size)
{
    uint32_t crc = ~0u;
    for (size_t i = 0; i < size; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++)
            crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320 : 0);
    }
    return ~crc;
}

constexpr uint32_t note_mark = 0x31544E46; // "FNT1"

} // namespace

// ---- The curves ----

int Percent(Profile profile, int degrees)
{
    struct Point
    {
        int degrees, percent;
    };
    static constexpr Point quieter[] = { { 50, 30 }, { 60, 35 }, { 70, 50 }, { 80, 75 }, { 85, 100 } };
    static constexpr Point cooler[] = { { 40, 45 }, { 50, 55 }, { 60, 70 }, { 70, 85 }, { 78, 100 } };
    if (profile == Profile::Board)
        return 100;
    const Point* p = profile == Profile::Quieter ? quieter : cooler;
    if (degrees <= p[0].degrees)
        return p[0].percent;
    for (int i = 1; i < 5; i++)
        if (degrees < p[i].degrees)
            return p[i - 1].percent + (p[i].percent - p[i - 1].percent) * (degrees - p[i - 1].degrees) / (p[i].degrees - p[i - 1].degrees);
    return 100;
}

int Glide::Next(Profile profile, int degrees)
{
    const int want = Percent(profile, degrees);
    if (want >= now) {
        now = want;
        at = degrees;
    } else if (at < 0 || degrees <= at - 3) {
        now = std::max(want, now - 5);
        if (now == want)
            at = degrees;
    }
    return now;
}

// ---- The note ----

std::vector<uint8_t> Note::Store() const
{
    std::vector<uint8_t> out;
    auto put = [&](uint64_t v, int bytes) {
        for (int i = 0; i < bytes; i++)
            out.push_back(uint8_t(v >> 8 * i));
    };
    put(note_mark, 4);
    put(chip, 2);
    put(port, 2);
    put(boot, 8);
    put(count, 2);
    put(watching, 2);
    for (const Fan& f : fan) {
        put(f.index, 1);
        put(f.control, 1);
        put(f.duty[0], 1);
        put(f.duty[1], 1);
        for (uint8_t c : f.curve)
            put(c, 1);
    }
    put(Crc(out.data(), out.size()), 4);
    return out;
}

bool Note::Load(const uint8_t* data, size_t size, Note& out)
{
    if (!data || size != stored_size)
        return false;
    auto get = [&](size_t at, int bytes) {
        uint64_t v = 0;
        for (int i = 0; i < bytes; i++)
            v |= uint64_t(data[at + i]) << 8 * i;
        return v;
    };
    if (get(0, 4) != note_mark || get(size - 4, 4) != Crc(data, size - 4))
        return false;
    Note n;
    n.chip = uint16_t(get(4, 2));
    n.port = uint16_t(get(6, 2));
    n.boot = get(8, 8);
    n.count = uint32_t(get(16, 2));
    n.watching = get(18, 2) != 0;
    if (!n.count || n.count > max_controlled)
        return false;
    unsigned seen = 0;
    for (unsigned i = 0; i < max_controlled; i++) {
        const uint8_t* f = data + 20 + i * 10;
        n.fan[i].index = f[0];
        n.fan[i].control = f[1];
        n.fan[i].duty[0] = f[2];
        n.fan[i].duty[1] = f[3];
        memcpy(n.fan[i].curve, f + 4, 6);
        if (i >= n.count)
            continue;
        if (f[0] >= max_controlled || (seen & 1u << f[0]) || !(f[1] & automatic))
            return false;
        seen |= 1u << f[0];
    }
    out = n;
    return true;
}

// ---- Giving back ----

uint8_t OursOf(const sensors::ItePart& part, uint8_t board_control)
{
    // (the IT8689E wants all of the other bits set: LibreHardwareMonitor's IT87XX.SetControl)
    return part.id == 0x8689 ? uint8_t(0x7F) : uint8_t(board_control & ~automatic);
}

Restored GiveBack(Lpc& bus, const SuperIo& chip, const Note& note, uint64_t boot)
{
    if (!chip.ite)
        return Restored::No; // not found (yet)
    if (chip.id != note.chip)
        return Restored::Yes; // another chip than the one the note is about
    bool all = true;
    for (unsigned i = 0; i < note.count; i++) {
        const Note::Fan& f = note.fan[i];
        const unsigned reg = IteControl(*chip.ite, f.index);
        bool back = false;
        for (int attempt = 0; attempt < 3 && !back; attempt++) {
            uint8_t control = 0;
            if (!In(bus, chip, reg, control))
                continue;
            if (control & automatic) { // the board's own control runs it
                back = true;
                break;
            }
            /* Not automatic. In the run of Windows the note is from, that is our doing. In a later one the
             * firmware set the chip up anew, and a fan it runs at a fixed speed is its choice: only
             * exactly the state we would have left is undone. So too after another program took over. */
            uint8_t duty = 0;
            const bool ours = control == OursOf(*chip.ite, f.control)
                && (note.watching ? In(bus, chip, ite_duty[f.index], duty) && (duty == f.duty[0] || duty == f.duty[1]) : SameCurve(bus, chip, f));
            if ((note.watching || note.boot != boot) && !ours) {
                back = true;
                break;
            }
            uint8_t now = 0;
            back = SetControl(bus, chip, f.index, f.control) && In(bus, chip, reg, now) && now == f.control;
        }
        all = all && back;
    }
    return all ? Restored::Yes : Restored::No;
}

bool Recover(Lpc& bus, const SuperIo& chip, NoteStore& store, uint32_t patience)
{
    Note note;
    if (!store.Load(note))
        return true;
    Restored done;
    {
        // A program that holds the bus this long hangs: the fans come first, and every value is read back
        Hold held(bus, patience);
        done = GiveBack(bus, chip, note, store.Boot());
    }
    if (done == Restored::Yes)
        store.Clear();
    return done == Restored::Yes;
}

// ---- Which fans ----

std::vector<Offer> Offers(Lpc& bus, const SuperIo& chip, const Readings& now)
{
    std::vector<Offer> out;
    if (!chip.ite || !chip.ite->duty_regs)
        return out;
    const auto& board = chip.board;
    uint8_t main_control = 0;
    const bool modes = !chip.ite->on_off || In(bus, chip, sensors::ite_main_control, main_control);
    for (uint8_t i = 0; i < chip.ite->controls && i < max_controlled; i++) {
        Offer o;
        o.index = i;
        o.cpu = i == board.cpu_fan;
        o.rpm = now.rpm[i];
        if (!o.cpu && i != board.pump && !(board.case_fans & 1 << i))
            continue; // the table doesn't say what it is
        using Why = Offer::Why;
        if (!board.known || board.controls_unpaired || board.cpu_temp == memsensors::no_index)
            o.why = Why::BoardUnknown;
        else if (i == board.pump)
            o.why = Why::Pump;
        else if (!modes || !In(bus, chip, IteControl(*chip.ite, i), o.control) || !In(bus, chip, ite_duty[i], o.duty))
            o.why = Why::NoAnswer;
        else if (chip.ite->on_off && i < 3 && !(main_control & 1 << i))
            o.why = Why::FullSpeed;
        else if (!(o.control & automatic))
            o.why = Why::OtherProgram;
        else if (o.rpm == memsensors::no_rpm || !o.rpm)
            o.why = Why::Stands;
        else if (o.rpm > 3500 || (o.rpm > 2200 && o.duty <= 128))
            o.why = Why::MaybePump; // this fast at half its duty: a pump on a fan header, or close to one
        out.push_back(o);
    }
    return out;
}

// ---- The rounds ----

Timing Timing::Faster(uint32_t by) const
{
    Timing t = *this;
    for (uint32_t* v : { &t.round, &t.bus, &t.patience, &t.blind, &t.stuck, &t.rest, &t.jump, &t.settle, &t.worker_hangs, &t.guard_hangs,
                         &t.crash_rest, &t.crash_window, &t.alive, &t.dead })
        *v = std::max(1u, *v / by);
    return t;
}

const char* ReasonText(Reason reason)
{
    switch (reason) {
    case Reason::None: return "";
    case Reason::Stopped: return "stopped as asked";
    case Reason::NothingToTake: return "no fan here can be taken";
    case Reason::OtherProgram: return "another program set a fan";
    case Reason::BoardTookBack: return "the board took a fan back";
    case Reason::NoTemperature: return "the CPU's temperature couldn't be read";
    case Reason::TooHot: return "the CPU reached 90 degrees";
    case Reason::FanStands: return "a fan stopped turning";
    case Reason::ChipRefused: return "the chip didn't keep a value";
    case Reason::NoNote: return "the board's settings couldn't be saved first";
    case Reason::BusBusy: return "another program held the bus too long";
    case Reason::Slept: return "the PC slept";
    case Reason::Crashed: return "the part that sets the fans ended without a word";
    case Reason::Hung: return "the part that sets the fans hung";
    }
    return "";
}

bool Driver::End(Reason why)
{
    reason = why;
    if (!note.count)
        return true;
    // From memory, whatever became of the stored one
    {
        Hold held(bus, timing.patience);
        if (GiveBack(bus, chip, note, note.boot) != Restored::Yes)
            return false;
    }
    store.Clear();
    note = Note();
    return true;
}

void Driver::Rest(uint64_t now, Reason why)
{
    const bool back = End(why);
    next_try = now + timing.rest;
    // Not given back: finished here, and the guard goes on trying
    state = !back || ++rests > max_rests ? State::Finished : State::Resting;
}

bool Driver::Set(const Note::Fan& fan, int to)
{
    uint8_t now = 0;
    return SetDuty(bus, chip, fan.index, DutyOf(to)) && In(bus, chip, ite_duty[fan.index], now) && now == DutyOf(to);
}

Driver::State Driver::Round(uint64_t now)
{
    const bool jumped = last_round && now - last_round >= timing.jump;
    last_round = now;
    switch (state) {
    case State::Resting:
        if (now >= next_try)
            Take(now);
        break;
    case State::Driving:
        // A sleep nobody announced: the chip may be anything now
        if (jumped)
            state = State::Finished, End(Reason::Slept);
        else
            Drive(now);
        break;
    case State::Watching: Watch(); break;
    case State::Finished: break;
    }
    return state;
}

void Driver::Take(uint64_t now)
{
    // What there is, and what it is set to
    Note plan;
    int start[max_controlled] = {};
    {
        Hold held(bus, timing.bus);
        if (!held)
            return; // the next round tries again
        Readings r;
        if (!chip.Read(bus, r) || r.cpu_temp == memsensors::no_index || r.temp[r.cpu_temp] == memsensors::no_temp)
            degrees = -1;
        else
            degrees = r.temp[r.cpu_temp];
        std::vector<Offer> offers = Offers(bus, chip, r);
        for (const Offer& o : offers) {
            if (o.why != Offer::Why::Yes || plan.count >= max_controlled)
                continue;
            Note::Fan& f = plan.fan[plan.count];
            f.index = o.index;
            f.control = o.control;
            bool ok = true;
            for (unsigned i = 0; i < std::size(f.curve); i++)
                ok = ok && In(bus, chip, ite_curve[o.index] + curve_at[i], f.curve[i]);
            if (!ok)
                continue;
            start[plan.count++] = (o.duty * 100 + 127) / 255;
        }
    }
    if (!plan.count) {
        state = State::Finished;
        reason = Reason::NothingToTake;
        return;
    }
    if (degrees < 0 || degrees > limit_degrees - 10) {
        if (++rests > max_rests)
            state = State::Finished;
        reason = degrees < 0 ? Reason::NoTemperature : Reason::TooHot;
        next_try = now + timing.rest;
        return;
    }
    plan.chip = chip.id;
    plan.port = chip.port;
    plan.boot = store.Boot();
    // The note first, while nothing is held: writing it may take a while
    if (!store.Save(plan)) {
        state = State::Finished;
        reason = Reason::NoNote;
        return;
    }
    note = plan;
    bool ok = true;
    {
        Hold held(bus, timing.bus);
        if (!held) {
            store.Clear(); // nothing was written yet
            note = Note();
            return;
        }
        for (unsigned i = 0; i < note.count && ok; i++) {
            const Note::Fan& f = note.fan[i];
            const unsigned reg = IteControl(*chip.ite, f.index);
            const uint8_t ours = OursOf(*chip.ite, f.control);
            uint8_t control = 0;
            // (still as it was when the note was written)
            ok = In(bus, chip, reg, control) && control == f.control;
            glide[i].Start(std::max(start[i], floor_percent));
            percent[i] = before[i] = glide[i].Next(profile, degrees);
            standing[i] = 0;
            // Manual before the duty: the chip doesn't take a duty while its own control runs the fan
            ok = ok && SetControl(bus, chip, f.index, ours) && Set(f, percent[i]) && In(bus, chip, reg, control) && control == ours;
        }
    }
    if (!ok) {
        state = State::Finished;
        End(Reason::ChipRefused);
        return;
    }
    state = State::Driving;
    reason = Reason::None;
    last_seen = last_change = now;
}

void Driver::Drive(uint64_t now)
{
    Reason amiss = Reason::None;
    {
        Hold held(bus, timing.bus);
        if (!held) {
            if (now - last_seen >= timing.blind)
                amiss = Reason::BusBusy;
        } else {
            // Before anything is written: is everything as it was left?
            for (unsigned i = 0; i < note.count && amiss == Reason::None; i++) {
                const Note::Fan& f = note.fan[i];
                uint8_t control = 0, duty = 0;
                bool same = false, read = false;
                for (int attempt = 0; attempt < 2 && !same; attempt++) {
                    read = In(bus, chip, IteControl(*chip.ite, f.index), control) && In(bus, chip, ite_duty[f.index], duty);
                    same = read && control == OursOf(*chip.ite, f.control) && duty == DutyOf(percent[i]);
                }
                if (!read)
                    amiss = Reason::ChipRefused;
                else if (!same)
                    amiss = control & automatic ? Reason::BoardTookBack : Reason::OtherProgram;
            }
            Readings r;
            if (amiss == Reason::None && chip.Read(bus, r)) {
                const int t = r.cpu_temp < r.temps ? r.temp[r.cpu_temp] : memsensors::no_temp;
                if (t != memsensors::no_temp) {
                    last_seen = now;
                    if (t != degrees)
                        last_change = now;
                    degrees = t;
                }
                if (degrees >= limit_degrees)
                    amiss = Reason::TooHot;
                else if (now - last_seen >= timing.blind || now - last_change >= timing.stuck)
                    amiss = Reason::NoTemperature;
                for (unsigned i = 0; i < note.count && amiss == Reason::None; i++) {
                    const uint8_t index = note.fan[i].index;
                    rpm[i] = r.rpm[index];
                    standing[i] = r.rpm[index] == 0 || r.rpm[index] == memsensors::no_rpm ? standing[i] + 1 : 0;
                    if (standing[i] >= 2) {
                        amiss = Reason::FanStands;
                        break;
                    }
                    const int want = glide[i].Next(profile, degrees);
                    if (want == percent[i])
                        continue;
                    before[i] = percent[i];
                    percent[i] = want;
                    if (!Set(note.fan[i], want))
                        amiss = Reason::ChipRefused;
                }
            }
        }
    }
    switch (amiss) {
    case Reason::None: return;
    case Reason::TooHot:
    case Reason::NoTemperature:
    case Reason::BusBusy:
    case Reason::BoardTookBack: Rest(now, amiss); return;
    case Reason::OtherProgram: HandOver(); return;
    default:
        state = State::Finished;
        End(amiss);
        return;
    }
}

/* Another program set a fan. All of them go back to the board first, the changed one too: a program
 * that runs the fans sets them again in a moment, and one that only meddled leaves no fan stuck. What it
 * found when it started may have been our values, and it may put them back when it ends: the
 * note stays, marked, and only exactly our values are undone from then on. */
void Driver::HandOver()
{
    reason = Reason::OtherProgram;
    {
        Hold held(bus, timing.patience);
        if (GiveBack(bus, chip, note, note.boot) != Restored::Yes) {
            state = State::Finished; // the note stays as it is; the guard goes on trying
            return;
        }
    }
    Note ours = note;
    for (unsigned i = 0; i < ours.count; i++) {
        ours.fan[i].duty[0] = DutyOf(percent[i]);
        ours.fan[i].duty[1] = DutyOf(before[i]);
    }
    ours.watching = true;
    if (!store.Save(ours)) {
        state = State::Finished;
        End(Reason::OtherProgram);
        return;
    }
    note = ours;
    state = State::Watching;
}

/// Our own values, left behind by another program that ended: undone, a few times at most
void Driver::Watch()
{
    bool ours = false;
    {
        Hold held(bus, timing.bus);
        if (!held)
            return;
        for (unsigned i = 0; i < note.count; i++) {
            uint8_t control = 0, duty = 0;
            ours = ours
                || (In(bus, chip, IteControl(*chip.ite, note.fan[i].index), control) && In(bus, chip, ite_duty[note.fan[i].index], duty)
                    && control == OursOf(*chip.ite, note.fan[i].control) && (duty == note.fan[i].duty[0] || duty == note.fan[i].duty[1]));
        }
        // (three rounds in a row: a value it only passes through is its own business)
        ours_seen = ours ? ours_seen + 1 : 0;
        if (ours_seen < 3)
            return;
        ours_seen = 0;
        GiveBack(bus, chip, note, store.Boot());
    }
    if (++undone >= 3)
        End(Reason::OtherProgram), state = State::Finished;
}

} // namespace fans
