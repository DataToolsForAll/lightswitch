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

#include "WinSdk.h"

#include "Audio.hpp"
#include "lighting/Lighting.hpp"

#include <functional>
#include <string>
#include <vector>

namespace scene_times {

struct Rule
{
    int minute = 0;     ///< of the day, local time: 0 (00:00) to 1439 (23:59)
    std::wstring scene;  ///< a preset's name, which may have been deleted since; empty: lighting as it is
    std::wstring output; ///< the audio device to make the default output (its id); empty: as it is
    std::wstring input;  ///< the same for the microphone
};

/// The audio devices a rule can pick: id and name, by direction
struct AudioDevices
{
    std::vector<std::pair<std::wstring, std::wstring>> outputs, inputs;
};

/// The rules, sorted by time, at most one for each time
std::vector<Rule> Load();
void Save(const std::vector<Rule>& rules);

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

private:
    Wiring wiring;
    std::vector<Rule> rules;

    void UpdateTimer();
};

/// The "Scenes by time" window, owned by `owner`. Every change is stored at once and then
/// reported through `changed`. Returns when the window is closed.
void Show(HWND owner, const lighting::Engine& engine, const AudioDevices& devices, const std::function<void()>& changed);

} // namespace scene_times

#endif // SCENETIMES_HPP_
