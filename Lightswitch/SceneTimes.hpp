// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Scenes by time: times of day kept by the user, each with a scene (a lighting preset) that
// comes on then, "07:00 Day" and "22:30 Night" say, and a sound device and microphone to make
// the defaults then, either or both (a rule may have only those). The rule in force is the one whose time was
// reached last; its scene is applied once, when it comes into force, and never again for the
// same day, so what the user changes by hand in between stays as it is. A rule whose scene has
// been deleted still ends the one before it when its time comes, but changes nothing.

#ifndef SCENETIMES_HPP_
#define SCENETIMES_HPP_

#include "lighting/SceneNames.hpp"

#include "WinSdk.h"

#include "Audio.hpp"
#include "lighting/Lighting.hpp"

#include <algorithm>
#include <cwchar>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace scene_times {

/// What brings a rule's scene on: its time of day, or something that happens
enum class Trigger
{
    Time,
    ProgramStarts,  ///< `what`: the program's file name ("game.exe"), any case
    ProgramCloses,
    Locked,         ///< the PC is locked
    Unlocked,
    DeviceConnects, ///< `what`: an audio device's id; it becomes usable (plugged in, switched on, enabled)
};

struct Rule
{
    Trigger trigger = Trigger::Time;
    std::wstring what;  ///< what the trigger watches (see Trigger)
    int minute = 0;     ///< of the day, local time: 0 (00:00) to 1439 (23:59) (Trigger::Time)
    std::wstring scene;  ///< a preset's name, which may have been deleted since; empty: lighting as it is
    std::wstring output; ///< the audio device to make the default output (its id); empty: as it is
    std::wstring input;  ///< the same for the microphone
};

/// The audio devices a rule can pick: id and name, by direction
struct AudioDevices
{
    std::vector<std::pair<std::wstring, std::wstring>> outputs, inputs;
};

/// The rules: those by time sorted by time, at most one for each time, then those on events (at
/// most one for each event)
std::vector<Rule> Load();
void Save(const std::vector<Rule>& rules);

/// The rules follow a scene that was given another name; true when any used it
inline bool RenameIn(std::vector<Rule>& rules, const std::wstring& from, const std::wstring& to)
{
    bool changed = false;
    for (Rule& r : rules)
        if (!r.scene.empty() && scene_names::Same(r.scene, from) && r.scene != to) {
            r.scene = to;
            changed = true;
        }
    return changed;
}
/// The same for the stored rules (then Scheduler::RulesChanged is to be called)
bool RenameScene(const std::wstring& from, const std::wstring& to);

/// Whether the occurrence applied last ("2026-11-27 07:00 Day") is still ahead of `now` by up to
/// three hours: the clock went back (summer time ended), and what came on must not come on again
inline bool StillAhead(const std::wstring& applied, const SYSTEMTIME& now)
{
    unsigned year = 0, month = 0, day = 0, hour = 0, minute = 0;
    if (swscanf(applied.c_str(), L"%4u-%2u-%2u %2u:%2u", &year, &month, &day, &hour, &minute) != 5)
        return false;
    SYSTEMTIME then = {};
    then.wYear = WORD(year);
    then.wMonth = WORD(month);
    then.wDay = WORD(day);
    then.wHour = WORD(hour);
    then.wMinute = WORD(minute);
    FILETIME a, b;
    if (!SystemTimeToFileTime(&then, &a) || !SystemTimeToFileTime(&now, &b))
        return false;
    ULONGLONG at = ULARGE_INTEGER { { a.dwLowDateTime, a.dwHighDateTime } }.QuadPart;
    ULONGLONG is = ULARGE_INTEGER { { b.dwLowDateTime, b.dwHighDateTime } }.QuadPart;
    return at > is && at - is <= 3ull * 60 * 60 * 10000000;
}

/**
 * Looks once a minute, while there are rules, whether another rule has come into force, and
 * applies its scene when it has. Which day's occurrence of which rule was applied last is kept
 * in the registry, so a restart doesn't apply the same one again and a PC woken from sleep
 * catches up with the one it slept through.
 */
class Scheduler
{
public:
    /// The window that owns the timer
    struct Wiring
    {
        HWND window = nullptr;
        UINT_PTR timer = 0;
        UINT_PTR program_timer = 0; ///< while rules watch programs: a look at what runs every two seconds
    };

    /// Reads the rules and, when there are any, starts the timer
    explicit Scheduler(const Wiring& wiring);
    ~Scheduler();
    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;

    /**
     * The rules were edited: reads them again and takes the rule in force now as applied
     * already, so editing the list never changes the lighting by itself
     */
    void RulesChanged();

    /// A time to look (the timer, the start, a wake from sleep); true when a scene was applied
    /// (`audio`: where the rule's devices are made the defaults; may be null)
    bool Check(lighting::Engine& engine, audio::Service* audio);

    /// Something happened: the rules on it are applied. True when anything was applied.
    bool Happened(Trigger trigger, const std::wstring& what, lighting::Engine& engine, audio::Service* audio);
    /// The program timer: programs that started or closed since the last look set off their rules
    bool LookAtPrograms(lighting::Engine& engine, audio::Service* audio);

private:
    Wiring wiring;
    std::vector<Rule> rules;  ///< by time
    std::vector<Rule> events; ///< on events
    std::set<std::wstring> running; ///< the programs the rules watch, running at the last look
    bool looked = false;            ///< ... there was a look since the rules last changed

    void UpdateTimer();
    bool Apply(const Rule& rule, const std::wstring& name, lighting::Engine& engine, audio::Service* audio);
};

/// The rule's trigger in words ("07:00", "When game.exe starts"), with `device` naming an audio device
std::wstring WhenText(const Rule& rule, const std::function<std::wstring(const std::wstring&)>& device);

/// The "Scenes by time" window, owned by `owner`. Every change is stored at once and then
/// reported through `changed`. Returns when the window is closed. `lights`: this PC has, or has had,
/// lighting; without it the window says that scenes need some.
void Show(HWND owner, const lighting::Engine& engine, const AudioDevices& devices, const std::function<void()>& changed, bool lights = true);

} // namespace scene_times

#endif // SCENETIMES_HPP_
