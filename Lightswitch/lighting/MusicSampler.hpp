// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* What the Beat and Spectrum effects follow: the sound the PC plays.
 *
 * A thread of its own listens to what goes to the default output (WASAPI loopback, Microsoft's
 * documented way to hear the mix a speaker plays) and makes numbers for the lights of it
 * (MusicMath.hpp). It never opens a microphone, plays nothing, and keeps or sends no sound: the
 * numbers are the only thing that leaves the thread. It runs only while a look uses such an effect
 * and somebody is looking, and sleeps while nothing plays. While no app has a sound stream open
 * the listening itself stops too, so it can't be what keeps the PC awake or a device from sleeping;
 * Windows says when an app begins to play. */

#ifndef LIGHTING_MUSICSAMPLER_HPP_
#define LIGHTING_MUSICSAMPLER_HPP_

#include "MusicMath.hpp"

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace music {

/// Where the sound comes from: Windows, or a made-up one in the unit tests. Used by one thread,
/// but for Quit.
class Source
{
public:
    enum class Opened
    {
        Yes,
        None,   ///< there is no output device
        Refused ///< not now: a program has it for itself, or Windows' audio service is not up
    };
    enum class Woke
    {
        Time,    ///< nothing happened
        Sound,   ///< there is sound to read
        Players, ///< an app began or ended to play
        Device,  ///< another default output, or this one changed
        Quit
    };
    virtual ~Source() = default;
    /// Listens to the default output
    virtual Opened Open(Format& format) = 0;
    virtual void Close() = 0;
    /// Still the default output, and still working
    virtual bool Good() = 0;
    /// Sleeps until something happens, `ms` at most (forever_ms: no limit); for sound only if `sound`
    virtual Woke Wait(unsigned ms, bool sound) = 0;
    /// What has come since the last time, as left/right pairs; false when the device is gone
    virtual bool Read(std::vector<float>& pairs) = 0;
    /// Whether any other program has a sound stream running (true when that can't be known)
    virtual bool Playing() = 0;
    /// Stops listening until Go (the device stays open)
    virtual void Hold() = 0;
    virtual bool Go() = 0;
    /// Any thread: every Wait returns Quit from now on
    virtual void Quit() = 0;
    /// Any thread: a line for the log
    virtual void Log(const std::string& line) = 0;

    static constexpr unsigned forever_ms = 0xFFFFFFFF;
};
std::unique_ptr<Source> SystemSound();

class Sampler
{
public:
    using Maker = std::function<std::unique_ptr<Source>()>;
    /// `changed` is called on the sampler's thread when the lights begin to move, when they have
    /// come to rest, and when Failed changes; never after Run(false)
    /// `give_up_ms`: so long without any sound to follow is Failed
    explicit Sampler(std::function<void()> changed = {}, Maker maker = SystemSound, unsigned give_up_ms = 3000);
    ~Sampler();
    Sampler(const Sampler&) = delete;
    Sampler& operator=(const Sampler&) = delete;

    /// (one thread; not while holding a lock that `changed` takes)
    void Run(bool on);
    bool Running() const;
    /// Any thread: the listening ends soon, without waiting for it, and `changed` isn't called any
    /// more. For when the thread that runs this hangs elsewhere and won't come to Run(false).
    void Quit();
    /// Any thread: what the lights show now; nullptr while not running
    std::shared_ptr<const Levels> Latest() const;
    /// There has been no sound to follow for some seconds: no output device, or none that lets anybody listen
    bool Failed() const;

private:
    struct State;
    static void Loop(State& state);
    static void Tell(State& state);
    std::function<void()> changed;
    Maker maker;
    unsigned give_up_ms;
    mutable std::mutex mutex; // guards `state` itself
    std::shared_ptr<State> state;
    std::thread thread;
};

} // namespace music

#endif // LIGHTING_MUSICSAMPLER_HPP_
