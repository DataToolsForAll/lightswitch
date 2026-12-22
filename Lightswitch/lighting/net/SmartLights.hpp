// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The smart lights the user added: WLED, Philips Hue, Nanoleaf and Govee, in the home network.
 *
 * Nothing happens until the user searches or adds a light: no thread, no socket, no name asked
 * for. From then on only the lights that were added are spoken to, and only while they are
 * switched on in Lightswitch.
 *
 * The lighting engine and the windows only leave word here (what a light is to show, that it is
 * given back) and never wait for the network. Each light (a Hue bridge with all its lamps) has
 * a thread of its own while it is in use, so one that doesn't answer holds up no other. That
 * thread reads the light's state before it changes anything, keeps to the pace the light can
 * take, tries less and less often when it doesn't answer, looks for it under its id when it
 * may have got another address, and puts the state back when it is done. */
#ifndef LIGHTING_NET_SMARTLIGHTS_HPP_
#define LIGHTING_NET_SMARTLIGHTS_HPP_

#include "Discovery.hpp"
#include "Protocols.hpp"
#include "Secret.hpp"

#include "WinSdk.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace net {

/// A light the user added, as it is stored
struct Stored
{
    Kind kind = Kind::Wled;
    std::string id;         ///< WLED: MAC, Nanoleaf: serial number, Govee: device id, Hue: the lamp's id
    std::string bridge;     ///< Hue: the bridge's id
    std::string announced;  ///< Nanoleaf: the id it announces itself with (another than its serial number)
    std::wstring name;
    std::string model;
    uint32_t ip = 0;
    unsigned leds = 1;      ///< places with a color of their own (a matrix: its columns)
    unsigned rows = 1;
    bool dark_with_pc = false;

    std::string Key() const;   ///< "net|hue|<bridge>|<lamp>": the light's key everywhere in Lightswitch
    std::string Owner() const; ///< "net|hue|<bridge>": what is paired and spoken to
    bool operator==(const Stored&) const = default;
};
inline constexpr size_t kMostLights = 64;
std::string WriteStored(const Stored& light);
/// Nothing when it isn't a light this version knows, or its address isn't one at home
std::optional<Stored> ReadStored(std::string_view key, std::string_view text, bool loopback = false);

/// Where the lights, their keys and their states before are kept (the registry; in the tests, memory)
class Store
{
public:
    virtual ~Store() = default;
    virtual std::vector<Stored> Load() = 0;
    virtual void Save(const Stored& light) = 0;
    virtual void Remove(const std::string& key) = 0;
    virtual std::optional<Secret> LoadSecret(const std::string& owner) = 0;
    virtual bool SaveSecret(const std::string& owner, const Secret& secret) = 0;
    virtual void RemoveSecret(const std::string& owner) = 0;
    virtual std::optional<Kept> LoadKept(const std::string& key) = 0;
    virtual void SaveKept(const std::string& key, const Kept& kept) = 0;
    virtual void RemoveKept(const std::string& key) = 0;
};

enum class Condition
{
    Idle,         ///< not in use
    Connecting,
    Lit,          ///< shows Lightswitch's colors
    Dark,         ///< off with the PC
    NotReachable, ///< tried again, less and less often
    NotPaired,    ///< it doesn't know the key (any more), or there is none here
    WrongKey,     ///< another bridge answers than the one paired
    NotListening, ///< WLED: "Receive UDP realtime" is off in it
    PortTaken,    ///< Govee: another program has the port its answers come to
};

/// Ports and paces; the tests put simulated lights on 127.0.0.1 and make time run faster
struct Options
{
    bool look_only = false; ///< (self-test) only lists what is stored: nothing is ever sent
    bool loopback = false;
    bool hue_tls = true;
    uint16_t wled_port = 80, hue_port = 443, nanoleaf_port = 16021, nanoleaf_udp = 60222;
    GoveePorts govee;
    unsigned second = 1000; ///< how many milliseconds a second of waiting is
    unsigned answer_ms = 3000;
    int keep_again = 6 * 3600; ///< after so many seconds what is kept of a lit light is noted anew (ChooseBefore)
    std::shared_ptr<Finder> finder;
    std::function<void(const std::string&)> log;
};

struct LightView
{
    Stored light;
    Condition condition = Condition::Idle;
};

/// Something a search found that can be added
struct Candidate
{
    Stored light;
    bool pair = false; ///< has to be paired first (a Hue bridge, a Nanoleaf controller)
};

/// What the search, the pairing or "Add by address" is doing, or came to
struct Progress
{
    enum class State
    {
        Nothing,
        Searching,
        Searched,       ///< over
        PressHue,       ///< waiting for the bridge's button
        HoldNanoleaf,   ///< waiting for the controller's button
        Paired,
        PairingTimedOut,
        PairingFailed,
        AskingAddress,
        NoLightThere,   ///< nothing it knows answers at the address
        Added,
        TooMany,
    };
    State state = State::Nothing;
    std::string about;       ///< the key of the light it is about
    bool port_taken = false; ///< Govee lights couldn't be looked for
};

class Link;

class Manager : public std::enable_shared_from_this<Manager>
{
public:
    /// Reads what is stored; nothing else happens
    static std::shared_ptr<Manager> Make(std::shared_ptr<Store> store, Options options);
    ~Manager();

    // ---- For the lighting engine. None of these waits.
    std::vector<LightView> Lights() const;
    /// What a light is to show, from its first place to its last (any number of colors)
    void SetColors(const std::string& key, std::vector<uint32_t> colors);
    /// Off until colors come again; only for a light Lightswitch has lit
    void Dark(const std::string& key);
    /// As it was before Lightswitch took it over; nothing for one it hasn't
    void HandBack(const std::string& key);
    /// The PC woke up, or the user wants another try: ask the silent ones again now
    void Retry();
    /// The session ends: lights set to go dark with the PC do so when Stop comes, instead of going back
    void SessionEnding();
    /// Everything asked for has reached the lights that answer
    bool Settled() const;
    /// Gives every light back and ends. Nothing is accepted afterwards.
    void Stop();
    /// Waits for that, at most this long. The threads of lights that don't answer end by themselves.
    bool Wait(unsigned ms) const;

    // ---- For the Smart lights window. None of these waits either.
    void Search();
    void StopSearch();
    void AddByAddress(uint32_t ip);
    void Pair(const std::string& candidate);
    void Add(const std::string& candidate);
    /// Gives it back and forgets it, with its key when it was the last that needs it
    void Forget(const std::string& key);
    void SetDarkWithPc(const std::string& key, bool on);
    /// The window closes: the search ends, and a bridge that was paired without adding one of its
    /// lamps is forgotten again, key and all
    void Leave();
    std::vector<Candidate> Candidates() const;
    Progress GetProgress() const;

private:
    Manager(std::shared_ptr<Store> store, Options options);
    std::shared_ptr<Link> LinkOf(const std::string& key) const;
    void AddLocked(const Stored& light);
    Stored CurrentLocked(const Stored& light) const;
    void Post(Progress::State state, const std::string& about, std::function<void()> job);
    void RunJobs();
    void Offer(Candidate candidate);
    void DropUnusedLocked();
    void SetProgress(Progress::State state, const std::string& about = {});
    bool Cut() const;
    void SearchJob();
    void AddressJob(uint32_t ip);
    void PairJob(Candidate candidate);
    bool OfferLamps(const std::string& bridge, uint32_t ip, const Secret& secret);
    bool AskWled(uint32_t ip, Stored& light);
    bool AskHue(uint32_t ip, Stored& bridge);
    void OfferBridge(uint32_t ip, const Stored& bridge);

    const std::shared_ptr<Store> store;
    const Options options;
    mutable std::mutex mutex;
    std::vector<Stored> lights;
    std::map<std::string, std::shared_ptr<Link>> links; ///< by owner
    std::map<std::string, std::shared_ptr<Link>> link_of; ///< by the key of each light that is in the list
    bool stopped = false, session_ending = false;
    std::vector<Candidate> candidates;
    Progress progress;
    std::deque<std::function<void()>> jobs;
    bool job_running = false;
    mutable std::condition_variable job_ended;
    std::vector<std::string> unused; ///< owners paired in this run of which nothing was added yet
    HANDLE job_stop = nullptr;
};

} // namespace net

#endif // LIGHTING_NET_SMARTLIGHTS_HPP_
