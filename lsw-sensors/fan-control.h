// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Fan control: what is decided, and every write to the chip. No Windows and no hardware in here: the
 * unit tests and the proof (tests/fan-proof.cpp) run exactly this against a simulated chip.
 *
 * The rule everything follows: the mainboard's own control always gets its fans back. A fan is taken
 * only while the board's own automatic control runs it (bit 7 of its control register, ITE's
 * chips: superio.cpp says where the facts are from), and taking it clears that bit and changes the
 * fan's duty, nothing else: the board's curve stays in the chip's other registers, untouched. So giving
 * a fan back is one write, of the value its control register had. That value is stored as a note
 * outside the process before the first write, and the note goes only once every fan is seen back. */
#pragma once

#include "superio.h"

#include <cstdint>
#include <string>
#include <vector>

namespace fans {

/// Who decides
enum class Profile : uint32_t { Board = 0, Quieter = 1, Cooler = 2 };

inline constexpr unsigned max_controlled = 6;
/// No fan is ever set slower than this
inline constexpr int floor_percent = 30;
/// At this temperature the board gets its fans back at once
inline constexpr int limit_degrees = 90;

/// The duty for a temperature, floor_percent..100
int Percent(Profile profile, int degrees);

/// What the next duty is: up at once, down only once it is 3 degrees cooler, and then 5 % at a time
class Glide
{
public:
    void Start(int percent) { now = percent, at = -1; }
    int Next(Profile profile, int degrees);
    int Now() const { return now; }

private:
    int now = 100;
    int at = -1; ///< the temperature the present duty was set for
};

/// What the board's fans were set to before they were taken: enough to give them back from any
/// process, and to tell whether a chip in a later run of Windows is still in the state we left
struct Note
{
    uint16_t chip = 0;
    uint16_t port = 0;
    uint64_t boot = 0;          ///< which run of Windows
    uint32_t count = 0;
    bool watching = false;      ///< another program took over: only our own last values are undone
    struct Fan
    {
        uint8_t index = 0;
        uint8_t control = 0;    ///< the register as it was; bit 7 is always set
        uint8_t duty[2] = {};   ///< ours, the last two written; used only while `watching`
        uint8_t curve[6] = {};  ///< the board's own curve for this fan, to recognize it by
    } fan[max_controlled];

    static constexpr size_t stored_size = 20 + max_controlled * 10 + 4;
    std::vector<uint8_t> Store() const;
    /// False, and nothing in `out`, for anything Store didn't write: size, mark, checksum and every
    /// field are checked (a register number is never read from it, only which of six fans)
    static bool Load(const uint8_t* data, size_t size, Note& out);
};

/// Where the note is kept
struct NoteStore
{
    virtual ~NoteStore() = default;
    virtual bool Save(const Note& note) = 0; ///< on return it survives this process
    virtual bool Load(Note& note) = 0;       ///< false: there is none
    virtual void Clear() = 0;
    virtual uint64_t Boot() = 0;             ///< a number for this run of Windows
};

/// The value a fan's control register has while Lightswitch runs the fan
uint8_t OursOf(const sensors::ItePart& part, uint8_t board_control);

enum class Restored
{
    Yes,        ///< every fan is the board's again (or wasn't ours any more)
    No,         ///< the chip didn't answer, or didn't keep a value: try again
};

/// Gives the note's fans back to the board, holding the bus (or not, when a holder hangs; every value
/// is read back). Reads and writes nothing but the control registers of those fans.
Restored GiveBack(sensors::Lpc& bus, const sensors::SuperIo& chip, const Note& note, uint64_t boot);

/// The whole of it: takes the bus (after `patience` ms without it, goes on regardless), gives back, and
/// clears the note once that worked. True when nothing is left to give back.
bool Recover(sensors::Lpc& bus, const sensors::SuperIo& chip, NoteStore& store, uint32_t patience);

/// A fan that can be taken, or why it can't
struct Offer
{
    uint8_t index = 0;
    bool cpu = false;
    enum class Why : uint8_t { Yes, BoardUnknown, Pump, FullSpeed, OtherProgram, Stands, MaybePump, NoAnswer } why = Why::Yes;
    uint16_t rpm = memsensors::no_rpm;
    uint8_t control = 0, duty = 0;
};

/// The board's CPU fan and named case fans, and which of them can be taken now; holding the bus.
/// Reads only.
std::vector<Offer> Offers(sensors::Lpc& bus, const sensors::SuperIo& chip, const sensors::Readings& now);

/// Times, in milliseconds
struct Timing
{
    uint32_t round = 2000;          ///< the worker's
    uint32_t bus = 50;              ///< how long a round waits for the bus
    uint32_t patience = 3000;       ///< how long giving back does
    uint32_t blind = 6000;          ///< without a reading for this long: back to the board
    uint32_t stuck = 300000;        ///< the same temperature for this long isn't a reading
    uint32_t rest = 60000;          ///< after giving back for a temperature, until the next try
    uint32_t jump = 8000;           ///< a round this long was a sleep
    uint32_t settle = 10000;        ///< after a sleep or a start, until the fans are taken
    uint32_t worker_hangs = 8000, guard_hangs = 8000;
    uint32_t crash_rest = 10000, crash_window = 600000;
    uint32_t alive = 5000;          ///< how often the guard's sign of life is written
    uint32_t dead = 20000;          ///< a sign of life this old: nobody looks after the fans
    uint32_t crashes = 3;           ///< (a number, not a time) workers lost within crash_window before it is left at that
    uint32_t guard_crashes = 5;     ///< (a number too) the same for guards

    /// Everything `by` times as fast, for the proof
    Timing Faster(uint32_t by) const;
};

/// Why the board runs its fans
enum class Reason : uint32_t
{
    None = 0,
    Stopped,        ///< asked to
    NothingToTake,  ///< no fan here can be taken
    OtherProgram,   ///< another program set a fan: it has them now
    BoardTookBack,  ///< the chip was reset, by a sleep or the firmware
    NoTemperature,  ///< the CPU's temperature couldn't be read, or stood still too long
    TooHot,
    FanStands,      ///< a fan we ran stopped turning
    ChipRefused,    ///< the chip didn't keep a value
    NoNote,         ///< the board's settings couldn't be saved first
    BusBusy,        ///< another program held the bus too long
    Slept,
    Crashed,        ///< the worker ended without a word, too often
    Hung,
};
const char* ReasonText(Reason reason);

/// The worker's rounds: takes the fans, runs them, and gives them back when anything is amiss
class Driver
{
public:
    enum class State : uint32_t
    {
        Resting,   ///< the board runs the fans; tried again in a while
        Driving,
        Watching,  ///< another program has the fans; only our own values coming back are undone
        Finished,  ///< the board runs the fans, and that's that until the next start or choice
    };

    Driver(sensors::Lpc& bus, const sensors::SuperIo& chip, NoteStore& store, Profile profile, const Timing& timing)
        : bus(bus), chip(chip), store(store), profile(profile), timing(timing)
    {
    }

    State Round(uint64_t now);
    /// Gives everything back and clears the note; false: it has to be tried again
    bool End(Reason why);

    State state = State::Resting;
    Reason reason = Reason::None;
    int degrees = -1;
    Note note;                     ///< what was taken, while count isn't 0
    int percent[max_controlled] = {};
    uint16_t rpm[max_controlled] = {};

private:
    void Take(uint64_t now);
    void Drive(uint64_t now);
    void Watch();
    void Rest(uint64_t now, Reason why);
    void HandOver();
    bool Set(const Note::Fan& fan, int percent);

    sensors::Lpc& bus;
    const sensors::SuperIo& chip;
    NoteStore& store;
    const Profile profile;
    const Timing timing;
    Glide glide[max_controlled];
    int before[max_controlled] = {}; ///< the percentage before the present one
    int standing[max_controlled] = {};
    uint64_t last_round = 0, last_seen = 0, last_change = 0, next_try = 0;
    int rests = 0, undone = 0, ours_seen = 0;
};

} // namespace fans
