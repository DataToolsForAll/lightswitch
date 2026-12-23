// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "SmartLights.hpp"

#include "Drivers.hpp"
#include "Json.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <set>
#include <thread>

namespace net {

//---------------------------------------------------------------------------------------------
// What is stored

static const char kPrefix[] = "net|";

std::string Stored::Owner() const { return kPrefix + std::string(KindId(kind)) + "|" + (kind == Kind::Hue ? bridge : id); }
std::string Stored::Key() const { return kind == Kind::Hue ? Owner() + "|" + id : Owner(); }

static std::string Narrow(const std::wstring& s)
{
    int n = s.empty() ? 0 : WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size_t(std::max(n, 0)), 0);
    if (n > 0)
        WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string WriteStored(const Stored& l)
{
    std::string s = "{\"name\":" + json::Quote(Narrow(l.name)) + ",\"address\":" + json::Quote(AddressText(l.ip));
    if (!l.model.empty())
        s += ",\"model\":" + json::Quote(l.model);
    if (!l.announced.empty())
        s += ",\"announced\":" + json::Quote(l.announced);
    return s + ",\"leds\":" + std::to_string(l.leds) + ",\"rows\":" + std::to_string(l.rows) + ",\"dark\":"
        + (l.dark_with_pc ? "true" : "false") + "}";
}

std::optional<Stored> ReadStored(std::string_view key, std::string_view text, bool loopback)
{
    if (key.substr(0, 4) != kPrefix || key.size() > 200)
        return std::nullopt;
    key.remove_prefix(4);
    size_t bar = key.find('|');
    if (bar == std::string_view::npos)
        return std::nullopt;
    auto kind = KindFromId(key.substr(0, bar));
    if (!kind)
        return std::nullopt;
    key.remove_prefix(bar + 1);
    Stored l;
    l.kind = *kind;
    if (l.kind == Kind::Hue) {
        bar = key.find('|');
        if (bar == std::string_view::npos)
            return std::nullopt;
        l.bridge = CleanId(key.substr(0, bar));
        key.remove_prefix(bar + 1);
        if (l.bridge.empty())
            return std::nullopt;
    }
    l.id = CleanId(key);
    auto v = json::Read(text);
    if (l.id.empty() || !v)
        return std::nullopt;
    auto ip = ReadAddress((*v)["address"].Text(), loopback);
    if (!ip)
        return std::nullopt;
    l.ip = *ip;
    l.name = CleanName((*v)["name"].Text());
    if (l.name.empty())
        l.name = KindName(l.kind);
    l.model = Narrow(CleanName((*v)["model"].Text()));
    l.announced = CleanId((*v)["announced"].Text());
    l.leds = unsigned((*v)["leds"].Int(1, 65535).value_or(1));
    l.rows = unsigned((*v)["rows"].Int(1, 65535).value_or(1));
    l.dark_with_pc = (*v)["dark"].Bool().value_or(false);
    return l;
}

static int64_t Now() { return int64_t(std::time(nullptr)); }

static bool Signaled(HANDLE event) { return event && WaitForSingleObject(event, 0) == WAIT_OBJECT_0; }

/**
 * One thread at a time speaks to a light. The lights can be handed back and taken again within
 * seconds (another user's turn, and back), and one that is slow to answer is then still being given
 * back by the thread from before: what that one sends last would undo what the new one shows. So
 * the new one waits here until the old one, which ends by itself, is through.
 */
class Turn
{
public:
    Turn(std::string owner, HANDLE stop) : owner(std::move(owner))
    {
        All& all = Everybody();
        std::unique_lock lock(all.mutex);
        all.changed.wait(lock, [&] { return !all.taken.count(this->owner) || Signaled(stop); });
        mine = all.taken.insert(this->owner).second;
    }
    ~Turn()
    {
        All& all = Everybody();
        std::lock_guard lock(all.mutex);
        if (mine)
            all.taken.erase(owner);
        all.changed.notify_all();
    }
    Turn(const Turn&) = delete;
    Turn& operator=(const Turn&) = delete;
    /// A thread that waits was told to stop
    static void Wake()
    {
        All& all = Everybody();
        std::lock_guard lock(all.mutex);
        all.changed.notify_all();
    }

private:
    struct All
    {
        std::mutex mutex;
        std::condition_variable changed;
        std::set<std::string> taken;
    };
    /// (never taken down: a light's thread may still run while the program ends)
    static All& Everybody()
    {
        static All& all = *new All;
        return all;
    }
    const std::string owner;
    bool mine = false;
};

//---------------------------------------------------------------------------------------------
// Link: one light, or a Hue bridge with its lamps

class Link : public std::enable_shared_from_this<Link>
{
public:
    enum class Mode
    {
        Nothing, ///< not in use: given back if it was
        Lit,
        Dark,
    };

    Link(std::shared_ptr<Store> store, const Options& options) : store(std::move(store)), options(options) {}
    ~Link()
    {
        CloseHandle(wake);
        CloseHandle(stop);
    }
    Link(const Link&) = delete;
    Link& operator=(const Link&) = delete;

    void Add(const Stored& light)
    {
        std::lock_guard lock(mutex);
        Lamp& lamp = lamps[light.Key()];
        lamp.light = light;
        lamp.gone = false; // (added again while it was still being given back)
    }

    void Pair(const Secret& now, uint32_t ip)
    {
        std::lock_guard lock(mutex);
        secret = now;
        for (auto& [key, lamp] : lamps)
            lamp.light.ip = ip;
        new_secret = retry = true;
        SetEvent(wake);
    }

    void Set(const std::string& key, Mode mode, std::vector<uint32_t> colors)
    {
        std::lock_guard lock(mutex);
        auto it = lamps.find(key);
        if (it == lamps.end() || ending)
            return;
        Lamp& lamp = it->second;
        if (mode == Mode::Dark && !lamp.held)
            mode = Mode::Nothing; // (only what Lightswitch has lit goes dark)
        if (lamp.mode == mode && (mode != Mode::Lit || lamp.colors == colors))
            return;
        lamp.mode = mode;
        if (mode == Mode::Lit)
            lamp.colors = std::move(colors);
        lamp.change++;
        if (mode == Mode::Lit || lamp.held || running)
            StartLocked();
        SetEvent(wake);
    }

    void SetDarkWithPc(const std::string& key, bool on)
    {
        std::lock_guard lock(mutex);
        if (auto it = lamps.find(key); it != lamps.end())
            it->second.light.dark_with_pc = on;
    }

    void Retry()
    {
        std::lock_guard lock(mutex);
        retry = true;
        SetEvent(wake);
    }

    /// The user forgot it: given back, then gone from here
    void Forget(const std::string& key)
    {
        std::lock_guard lock(mutex);
        auto it = lamps.find(key);
        if (it == lamps.end())
            return;
        // (its key is taken along: it is removed from the settings right after this)
        if (it->second.light.kind == Kind::Nanoleaf && !secret)
            secret = store->LoadSecret(it->second.light.Owner());
        it->second.mode = Mode::Nothing;
        it->second.gone = true;
        it->second.change++;
        StartLocked();
        SetEvent(wake);
    }

    void End(bool session)
    {
        std::lock_guard lock(mutex);
        ending = true;
        session_ending = session;
        SetEvent(stop);
        SetEvent(wake);
        Turn::Wake();
    }

    bool WaitUntil(std::chrono::steady_clock::time_point until) const
    {
        std::unique_lock lock(mutex);
        return ended.wait_until(lock, until, [this] { return !running; });
    }

    /// Nothing asked for is still on its way to a light that answers
    bool Settled() const
    {
        std::lock_guard lock(mutex);
        if (!running || !reachable)
            return true;
        return std::all_of(lamps.begin(), lamps.end(), [](const auto& l) {
            const Lamp& lamp = l.second;
            // (the thread may still be asking how it is, to light it: it hasn't heard yet)
            if (lamp.mode != Mode::Lit && lamp.seen != lamp.change)
                return false;
            return lamp.mode == Mode::Nothing ? !lamp.held : lamp.mode == Mode::Dark ? !lamp.held || lamp.dark : true;
        });
    }

    std::optional<LightView> View(const std::string& key) const
    {
        std::lock_guard lock(mutex);
        auto it = lamps.find(key);
        if (it == lamps.end())
            return std::nullopt;
        return LightView { it->second.light, it->second.condition };
    }

private:
    struct Lamp
    {
        Stored light;
        Mode mode = Mode::Nothing;
        std::vector<uint32_t> colors;
        uint64_t change = 0;
        bool gone = false;
        // As the thread left word:
        uint64_t seen = 0; ///< the change it knows of
        Condition condition = Condition::Idle;
        bool held = false, dark = false;
    };
    /// A light taken over (the thread's own)
    struct Hold
    {
        Before before;
        uint64_t shown = 0;       ///< the change it shows
        uint64_t shown_at = 0;
        bool ready = false;       ///< takes colors (not after it was away)
        bool dark = false;
        bool repeated = true;     ///< the last colors were sent twice (a datagram may get lost)
        int refused = 0;          ///< how often it couldn't be given back or switched off
        int64_t kept_at = 0;
    };

    void StartLocked()
    {
        if (running)
            return;
        running = true;
        std::thread([self = shared_from_this(), owner = lamps.begin()->second.light.Owner()] {
            Turn turn(owner, self->stop);
            self->Run();
        }).detach();
    }

    unsigned Seconds(unsigned n) const { return n * options.second; }

    void Log(const std::string& owner_tag, const std::string& what) const
    {
        if (options.log)
            options.log("Smart lights: " + owner_tag + " " + what);
    }

    /// Waits for news (or only for the end), at most `ms`
    void Rest(unsigned ms, bool news) const
    {
        HANDLE both[] = { stop, wake };
        WaitForMultipleObjects(news ? 2 : 1, both, FALSE, ms);
    }

    /// The pause between two commands. (At the end `stop` stays signaled, and the pace still counts:
    /// a bridge refuses what comes faster, and a lamp would keep Lightswitch's color.)
    void Pace(unsigned ms, bool end) const
    {
        if (end)
            Sleep(std::min(ms, 50u));
        else
            Rest(ms, false);
    }

    void SetCondition(const std::string& key, Condition condition)
    {
        std::lock_guard lock(mutex);
        if (auto it = lamps.find(key); it != lamps.end())
            it->second.condition = condition;
    }

    void Keep(const std::string& key, Hold& hold)
    {
        hold.kept_at = Now();
        store->SaveKept(key, { hold.before, hold.dark, hold.kept_at });
    }

    /// Forgotten lights whose part is done, with what was kept of them (mutex held)
    template <class F> void DropGone(F which)
    {
        std::erase_if(lamps, [&](const auto& l) {
            if (!l.second.gone || !which(l))
                return false;
            store->RemoveKept(l.first);
            return true;
        });
    }

    void Mark(const std::string& key, bool held, bool dark, Condition condition)
    {
        std::lock_guard lock(mutex);
        if (auto it = lamps.find(key); it != lamps.end()) {
            it->second.held = held;
            it->second.dark = dark;
            it->second.condition = condition;
        }
    }

    /// The router may have given it another address: looked for by the id it announces
    bool LookElsewhere(Driver& driver, const Stored& light)
    {
        if (!options.finder || light.kind == Kind::Govee) // (Govee's driver has asked everywhere)
            return false;
        uint32_t found = 0;
        options.finder->Find(1u << int(light.kind), Seconds(5), stop, [&](const Found& f) {
            bool same = light.kind == Kind::Hue ? f.id == light.bridge
                : light.kind == Kind::Wled      ? f.id == light.id
                : light.announced.empty()       ? !f.name.empty() && f.name == light.name
                                                : f.id == light.announced;
            if (same)
                found = f.ip;
            return !same;
        });
        if (!found || found == driver.Address() || !PrivateAddress(found, options.loopback))
            return false;
        driver.MoveTo(found);
        return true;
    }

    /// Stores what connecting found out (the address, the name, the number of LEDs)
    void Learn(const Driver& driver)
    {
        std::lock_guard lock(mutex);
        for (auto& [key, lamp] : lamps) {
            Stored now = lamp.light;
            driver.Update(now);
            now.ip = driver.Address();
            if (now == lamp.light)
                continue;
            lamp.light = now;
            // (under the lock: one that is being forgotten must not be stored again, see Manager::Forget)
            if (!lamp.gone)
                store->Save(now);
        }
    }

    void Run();

    const std::shared_ptr<Store> store;
    const Options options;
    const HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    mutable std::mutex mutex;
    mutable std::condition_variable ended;
    std::map<std::string, Lamp> lamps;
    std::optional<Secret> secret; ///< read when it is needed first
    bool new_secret = false, retry = false;
    bool running = false, ending = false, session_ending = false;
    bool reachable = true; ///< it answered the last time
};

void Link::Run()
{
    SetThreadDescription(GetCurrentThread(), L"Lightswitch smart light");
    std::unique_ptr<Driver> driver;
    std::map<std::string, Hold> holds;
    std::map<std::string, uint64_t> skip; // lamps the bridge doesn't have (now): when to ask again
    std::string tag;
    bool connected = false, hurried = false, last_chance = true, said_away = false;
    unsigned failures = 0; // since something was last shown
    uint64_t next_try = 0, next_check = 0;
    std::string last; // the lamp served last: the others come first

    // It didn't answer, or not as it should: tried again later, less and less often
    auto trouble = [&](Condition c) {
        static constexpr unsigned pauses[] = { 1, 2, 5, 10, 30, 60, 120, 300 };
        // (one that doesn't know the key won't learn it: asked now and then, in case)
        unsigned pause = c == Condition::NotPaired || c == Condition::WrongKey ? 300
                                                                               : pauses[std::min<size_t>(failures, std::size(pauses) - 1)];
        connected = false;
        failures++;
        next_try = GetTickCount64() + Seconds(pause);
        // (a single miss is not worth a word: Wi-Fi has those)
        bool shown = failures >= 2 || c != Condition::NotReachable;
        if (shown && !said_away) {
            said_away = true;
            Log(tag, c == Condition::NotPaired ? "doesn't know Lightswitch (any more): it has to be paired again"
                    : c == Condition::WrongKey ? "answers with another certificate than when it was paired: nothing is sent to it"
                    : c == Condition::PortTaken ? "can't be asked: another program has UDP port 4002"
                                                : "doesn't answer; tried again, less and less often");
        }
        std::lock_guard lock(mutex);
        reachable = false;
        for (auto& [key, lamp] : lamps)
            if (lamp.mode == Mode::Lit)
                lamp.condition = shown ? c : Condition::Connecting;
    };

    for (;;) {
        // ---- What is wanted now
        std::map<std::string, Lamp> want;
        bool end = false, work = false;
        {
            std::lock_guard lock(mutex);
            end = ending;
            if (end)
                for (auto& [key, lamp] : lamps)
                    lamp.mode = session_ending && lamp.light.dark_with_pc && lamp.mode != Mode::Nothing ? Mode::Dark : Mode::Nothing;
            // (a forgotten one goes once it is given back, a Nanoleaf also once it has forgotten its key)
            DropGone([&](const auto& l) { return !holds.count(l.first) && !(l.second.light.kind == Kind::Nanoleaf && secret && !end); });
            for (auto& [key, lamp] : lamps)
                lamp.seen = lamp.change;
            want = lamps;
            for (const auto& [key, lamp] : want) {
                auto hold = holds.find(key);
                work |= lamp.gone || lamp.mode == Mode::Lit
                    || (hold != holds.end() && !(hold->second.dark && lamp.mode == Mode::Dark));
            }
            // (with a light left dark this thread stays, asleep: it knows how the light was)
            if (!work && (end || holds.empty())) {
                for (auto& [key, lamp] : lamps)
                    lamp.condition = Condition::Idle;
                if (lamps.empty() && secret) {
                    SecureZeroMemory(secret->key.data(), secret->key.size());
                    secret.reset();
                }
                running = false;
                ended.notify_all();
                return;
            }
            if (std::exchange(retry, false)) {
                next_try = 0;
                failures = std::min(failures, 1u);
                skip.clear();
            }
            if (std::exchange(new_secret, false)) {
                driver.reset();
                connected = false;
            }
        }
        if (!work) {
            Rest(INFINITE, true);
            continue;
        }
        const Stored& first = want.begin()->second.light;
        if (tag.empty())
            tag = Narrow(KindName(first.kind)) + " " + Tag(first.Owner());
        if (end && !hurried && driver) {
            driver->Hurry();
            hurried = true;
        }

        // ---- The connection
        uint64_t now = GetTickCount64();
        if (!connected) {
            bool only_to_give_back = std::none_of(want.begin(), want.end(), [](const auto& w) { return w.second.mode == Mode::Lit; });
            // (at the end one more try, when it was there until just now)
            bool give_up = end ? failures > 1 || !std::exchange(last_chance, false) : only_to_give_back && failures >= 4;
            if (give_up) {
                /* It doesn't answer: how it was stays noted (Kept), for the next time it is taken over */
                if (!holds.empty())
                    Log(tag, "didn't answer, so it couldn't be given back");
                holds.clear();
                std::lock_guard lock(mutex);
                DropGone([](const auto&) { return true; });
                for (auto& [key, lamp] : lamps)
                    lamp.held = lamp.dark = false;
                continue;
            }
            if (now < next_try && !end) {
                Rest(unsigned(next_try - now), true);
                continue;
            }
            if (!driver) {
                std::optional<Secret> key;
                if (first.kind == Kind::Hue || first.kind == Kind::Nanoleaf) {
                    std::lock_guard lock(mutex);
                    if (!secret)
                        secret = store->LoadSecret(first.Owner());
                    key = secret;
                }
                driver = Driver::Make(first, key, options, stop);
                if (driver && end) {
                    driver->Hurry();
                    hurried = true;
                }
            }
            Condition c = driver ? driver->Connect() : Condition::NotPaired;
            // (refused: another light may have the address now, and this one is somewhere else)
            bool astray = c == Condition::NotReachable ? failures >= 2 : driver && (c == Condition::NotPaired || c == Condition::WrongKey);
            if (astray && failures % 2 == 0 && !end && LookElsewhere(*driver, first)) {
                c = driver->Connect();
                if (c == Condition::Lit)
                    Log(tag, "was found at another address");
            }
            if (Signaled(stop) && !end)
                continue; // (cut off: that says nothing about the light)
            if (c != Condition::Lit) {
                trouble(c);
                continue;
            }
            connected = true;
            next_check = GetTickCount64() + Seconds(3);
            for (auto& [key, hold] : holds)
                hold.ready = false;
            {
                std::lock_guard lock(mutex);
                reachable = true;
            }
            Learn(*driver);
            continue; // (what is wanted may have changed meanwhile)
        }

        // ---- Lights to give back or to switch off come first
        bool acted = false;
        for (const auto& [key, lamp] : want) {
            auto it = holds.find(key);
            if (it == holds.end() || lamp.mode == Mode::Lit)
                continue;
            Hold& hold = it->second;
            bool dark = lamp.mode == Mode::Dark && !lamp.gone;
            if (dark && hold.dark)
                continue;
            acted = true;
            bool done = dark ? driver->Dark(lamp.light) : driver->GiveBack(lamp.light, hold.before);
            if (!done && Signaled(stop) && !end)
                break; // (cut off by the end: once more, without that)
            if (!done && ++hold.refused < 3) {
                trouble(Condition::NotReachable);
                break;
            }
            if (!done)
                Log(tag, dark ? "couldn't be switched off" : "couldn't be given back");
            if (dark) {
                hold.dark = true;
                hold.ready = false;
                hold.refused = 0;
                Keep(key, hold);
                Mark(key, true, true, Condition::Dark);
                if (done)
                    Log(tag, "off with the PC");
            } else {
                if (done) {
                    store->RemoveKept(key);
                    Log(tag, "given back as it was");
                }
                holds.erase(it);
                Mark(key, false, false, Condition::Idle);
            }
            Pace(driver->Gap(), end);
            break;
        }
        if (acted)
            continue;
        bool forgot = false;
        for (const auto& [key, lamp] : want)
            if (lamp.gone && !holds.count(key)) {
                driver->Forget();
                std::lock_guard lock(mutex);
                DropGone([&](const auto& l) { return l.first == key; });
                forgot = true;
            }
        if (forgot)
            continue;

        // ---- Then one light that has something new to show, the one served last coming last
        size_t lit = size_t(std::count_if(want.begin(), want.end(), [](const auto& w) { return w.second.mode == Mode::Lit; }));
        now = GetTickCount64();
        uint64_t due = next_check;
        auto next_for = [&](const std::string& key, const Lamp& lamp) -> uint64_t {
            if (lamp.mode != Mode::Lit)
                return UINT64_MAX;
            if (auto s = skip.find(key); s != skip.end())
                return s->second;
            auto it = holds.find(key);
            if (it == holds.end() || !it->second.ready || it->second.shown != lamp.change)
                return 0;
            uint64_t at = UINT64_MAX;
            if (!it->second.repeated)
                at = it->second.shown_at + std::max(300u, driver->Gap() * 2);
            if (driver->Refresh())
                at = std::min<uint64_t>(at, it->second.shown_at + Seconds(driver->Refresh()));
            return at;
        };
        std::string turn;
        for (bool later : { true, false })
            for (const auto& [key, lamp] : want) {
                uint64_t at = next_for(key, lamp);
                due = std::min(due, at);
                if (at <= now && (key > last) == later && turn.empty())
                    turn = key;
            }
        if (!turn.empty()) {
            last = turn;
            skip.erase(turn);
            const Lamp& lamp = want.at(turn);
            // What came of asking it: back to the top when it wasn't good
            auto good = [&](Outcome o) {
                if (o == Outcome::Done)
                    return true;
                if (o == Outcome::Again) {
                    Rest(Seconds(1), false);
                } else if (o == Outcome::Missing) {
                    skip[turn] = GetTickCount64() + Seconds(60);
                    SetCondition(turn, Condition::NotReachable);
                } else if (!Signaled(stop)) {
                    trouble(Condition::NotReachable);
                }
                return false;
            };
            auto it = holds.find(turn);
            if (it == holds.end()) {
                Before before;
                if (!good(driver->Look(lamp.light, before)))
                    continue;
                Hold hold;
                hold.before = ChooseBefore(before, store->LoadKept(turn), Now());
                it = holds.emplace(turn, hold).first;
                Keep(turn, it->second);
                Mark(turn, true, false, Condition::Connecting);
                Log(tag, "taken over (" + std::to_string(lamp.light.leds) + (lamp.light.leds == 1 ? " place)" : " places in a row)"));
            }
            Hold& hold = it->second;
            bool fresh = !hold.ready;
            if (fresh && !good(driver->Take(lamp.light)))
                continue;
            bool repeat = !fresh && hold.shown == lamp.change;
            if (!good(driver->Show(lamp.light, lamp.colors, fresh || repeat, lit)))
                continue;
            if (std::exchange(said_away, false))
                Log(tag, "answers again");
            failures = 0;
            hold.ready = true;
            hold.repeated = repeat || driver->Confirmed();
            hold.shown = lamp.change;
            hold.shown_at = GetTickCount64();
            if (hold.dark || fresh) {
                hold.dark = false;
                Keep(turn, hold);
                Mark(turn, true, false, Condition::Lit);
            }
            Rest(driver->Gap(), false);
            continue;
        }

        // ---- Now and then: is it still there?
        if (now >= next_check) {
            next_check = now + Seconds(30);
            Condition c = lit ? driver->Check() : Condition::Lit;
            if (Signaled(stop))
                continue;
            if (c != Condition::Lit && c != Condition::NotListening) {
                trouble(c);
                continue;
            }
            for (const auto& [key, lamp] : want) {
                auto hold = holds.find(key);
                if (lamp.mode != Mode::Lit || hold == holds.end() || skip.count(key))
                    continue;
                SetCondition(key, c);
                // (still true, also for a color that hasn't changed for days: see ChooseBefore)
                if (Now() - hold->second.kept_at > options.keep_again)
                    Keep(key, hold->second);
            }
            continue;
        }
        Rest(unsigned(std::min<uint64_t>(due - now, 3600000)), true);
    }
}

//---------------------------------------------------------------------------------------------
// Manager

std::shared_ptr<Manager> Manager::Make(std::shared_ptr<Store> store, Options options)
{
    auto manager = std::shared_ptr<Manager>(new Manager(std::move(store), std::move(options)));
    std::lock_guard lock(manager->mutex);
    for (const auto& light : manager->store->Load())
        if (manager->lights.size() < kMostLights)
            manager->AddLocked(light);
    return manager;
}

Manager::Manager(std::shared_ptr<Store> store, Options options) : store(std::move(store)), options(std::move(options)) {}

Manager::~Manager()
{
    if (job_stop)
        CloseHandle(job_stop);
}

void Manager::AddLocked(const Stored& light)
{
    lights.push_back(light);
    auto& link = links[light.Owner()];
    if (!link)
        link = std::make_shared<Link>(store, options);
    link->Add(light);
    link_of[light.Key()] = link;
}

std::shared_ptr<Link> Manager::LinkOf(const std::string& key) const
{
    std::lock_guard lock(mutex);
    if (stopped || options.look_only)
        return nullptr;
    auto it = link_of.find(key);
    return it == link_of.end() ? nullptr : it->second;
}

/// With the address and the name its thread has found out
Stored Manager::CurrentLocked(const Stored& light) const
{
    auto it = links.find(light.Owner());
    auto view = it == links.end() ? std::nullopt : it->second->View(light.Key());
    return view ? view->light : light;
}

std::vector<LightView> Manager::Lights() const
{
    std::lock_guard lock(mutex);
    std::vector<LightView> out;
    for (const auto& l : lights) {
        auto it = links.find(l.Owner());
        auto view = it == links.end() ? std::nullopt : it->second->View(l.Key());
        out.push_back(view ? *view : LightView { l, Condition::Idle });
    }
    return out;
}

void Manager::SetColors(const std::string& key, std::vector<uint32_t> colors)
{
    if (auto link = LinkOf(key))
        link->Set(key, Link::Mode::Lit, std::move(colors));
}

void Manager::Dark(const std::string& key)
{
    if (auto link = LinkOf(key))
        link->Set(key, Link::Mode::Dark, {});
}

void Manager::HandBack(const std::string& key)
{
    if (auto link = LinkOf(key))
        link->Set(key, Link::Mode::Nothing, {});
}

void Manager::Retry()
{
    std::lock_guard lock(mutex);
    for (auto& [owner, link] : links)
        link->Retry();
}

void Manager::SessionEnding()
{
    std::lock_guard lock(mutex);
    session_ending = true;
}

bool Manager::Settled() const
{
    std::lock_guard lock(mutex);
    return std::all_of(links.begin(), links.end(), [](const auto& l) { return l.second->Settled(); });
}

void Manager::Stop()
{
    std::lock_guard lock(mutex);
    stopped = true;
    DropUnusedLocked();
    jobs.clear();
    if (job_stop)
        SetEvent(job_stop);
    for (auto& [owner, link] : links)
        link->End(session_ending);
}

bool Manager::Wait(unsigned ms) const
{
    std::vector<std::shared_ptr<Link>> all;
    {
        std::lock_guard lock(mutex);
        for (const auto& [owner, link] : links)
            all.push_back(link);
    }
    auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    bool done = true;
    for (const auto& link : all)
        done &= link->WaitUntil(until);
    // (a search that was still going on has been told to end, too)
    std::unique_lock lock(mutex);
    return job_ended.wait_until(lock, until, [this] { return !job_running || !stopped; }) && done;
}

void Manager::Forget(const std::string& key)
{
    std::lock_guard lock(mutex);
    auto it = std::find_if(lights.begin(), lights.end(), [&](const Stored& l) { return l.Key() == key; });
    if (it == lights.end() || stopped)
        return;
    std::string owner = it->Owner();
    lights.erase(it);
    link_of.erase(key);
    if (auto link = links.find(owner); link != links.end())
        link->second->Forget(key);
    // (after that: its thread stores nothing about it any more)
    store->Remove(key);
    store->RemoveKept(key);
    if (std::none_of(lights.begin(), lights.end(), [&](const Stored& l) { return l.Owner() == owner; })) {
        store->RemoveSecret(owner);
        // (its other lamps, found but not added, would need that key)
        std::erase_if(candidates, [&](const Candidate& c) { return !c.pair && c.light.kind == Kind::Hue && c.light.Owner() == owner; });
    }
}

void Manager::SetDarkWithPc(const std::string& key, bool on)
{
    std::lock_guard lock(mutex);
    for (auto& l : lights)
        if (l.Key() == key) {
            auto link = links.find(l.Owner());
            if (link != links.end())
                link->second->SetDarkWithPc(key, on);
            l = CurrentLocked(l);
            l.dark_with_pc = on;
            store->Save(l);
        }
}

std::vector<Candidate> Manager::Candidates() const
{
    std::lock_guard lock(mutex);
    return candidates;
}

Progress Manager::GetProgress() const
{
    std::lock_guard lock(mutex);
    return progress;
}

//---------------------------------------------------------------------------------------------
// Searching, pairing and adding: one job at a time, on a thread that ends with the last

void Manager::Post(Progress::State state, const std::string& about, std::function<void()> job)
{
    std::lock_guard lock(mutex);
    if (stopped || options.look_only)
        return;
    progress = { state, about, false };
    if (state == Progress::State::Searching)
        candidates.clear();
    if (!job_stop)
        job_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetEvent(job_stop); // (what runs now is over: the user asked for something else)
    jobs.clear();
    jobs.push_back(std::move(job));
    if (job_running)
        return;
    job_running = true;
    std::thread([self = shared_from_this()] { self->RunJobs(); }).detach();
}

void Manager::RunJobs()
{
    for (;;) {
        std::function<void()> job;
        {
            std::lock_guard lock(mutex);
            if (jobs.empty() || stopped) {
                job_running = false;
                job_ended.notify_all();
                return;
            }
            job = std::move(jobs.front());
            jobs.pop_front();
            ResetEvent(job_stop);
        }
        job();
    }
}

bool Manager::Cut() const { return Signaled(job_stop); }

void Manager::SetProgress(Progress::State state, const std::string& about)
{
    std::lock_guard lock(mutex);
    if (Signaled(job_stop))
        return; // (the next job's word counts)
    progress.state = state;
    progress.about = about;
}

void Manager::Offer(Candidate c)
{
    std::lock_guard lock(mutex);
    std::string key = c.pair ? c.light.Owner() : c.light.Key();
    if (std::any_of(lights.begin(), lights.end(), [&](const Stored& l) { return l.Key() == c.light.Key(); }))
        return;
    for (auto& known : candidates)
        if ((known.pair ? known.light.Owner() : known.light.Key()) == key) {
            known = std::move(c);
            return;
        }
    if (candidates.size() < 256)
        candidates.push_back(std::move(c));
}

void Manager::Search()
{
    Post(Progress::State::Searching, {}, [this] { SearchJob(); });
}

void Manager::StopSearch()
{
    std::lock_guard lock(mutex);
    jobs.clear();
    if (job_stop)
        SetEvent(job_stop);
    if (progress.state == Progress::State::Searching)
        progress.state = Progress::State::Searched;
    else if (progress.state == Progress::State::PressHue || progress.state == Progress::State::HoldNanoleaf
             || progress.state == Progress::State::AskingAddress)
        progress.state = Progress::State::Nothing;
}

void Manager::DropUnusedLocked()
{
    for (const auto& owner : unused)
        if (std::none_of(lights.begin(), lights.end(), [&](const Stored& l) { return l.Owner() == owner; }))
            store->RemoveSecret(owner);
    unused.clear();
}

void Manager::Leave()
{
    StopSearch();
    std::lock_guard lock(mutex);
    DropUnusedLocked();
    candidates.clear();
    progress = {};
}

bool Manager::AskWled(uint32_t ip, Stored& light)
{
    Http http(job_stop);
    Response r = http.Send(WledQuestion(ip, options));
    auto info = r.Ok() ? wled::ReadInfo(r.body) : std::nullopt;
    if (!info)
        return false;
    light = {};
    light.kind = Kind::Wled;
    light.id = info->id;
    light.ip = ip;
    light.name = info->name.empty() ? KindName(Kind::Wled) : info->name;
    light.leds = info->width ? info->width : info->leds;
    light.rows = info->width ? info->height : 1;
    return true;
}

bool Manager::AskHue(uint32_t ip, Stored& bridge)
{
    Http http(job_stop);
    Response r = http.Send(HueQuestion(ip, options));
    auto read = r.Ok() ? hue::ReadBridge(r.body) : std::nullopt;
    if (!read)
        return false;
    bridge = {};
    bridge.kind = Kind::Hue;
    bridge.bridge = read->id;
    bridge.ip = ip;
    bridge.name = read->name.empty() ? KindName(Kind::Hue) : read->name;
    return true;
}

bool Manager::OfferLamps(const std::string& bridge, uint32_t ip, const Secret& secret)
{
    Http http(job_stop);
    Response r = http.Send(HueLampsQuestion(ip, options, secret));
    auto read = r.Ok() ? hue::ReadLights(r.body) : std::nullopt;
    if (!read)
        return false;
    for (const auto& l : *read) {
        Candidate c;
        c.light.kind = Kind::Hue;
        c.light.bridge = bridge;
        c.light.id = l.id;
        c.light.ip = ip;
        c.light.name = l.name.empty() ? KindName(Kind::Hue) : l.name;
        c.light.leds = std::max(1u, l.points);
        Offer(std::move(c));
    }
    return true;
}

/// A bridge that is paired already shows its lamps; another one is offered for pairing
void Manager::OfferBridge(uint32_t ip, const Stored& bridge)
{
    auto secret = store->LoadSecret(bridge.Owner());
    if (secret && OfferLamps(bridge.bridge, ip, *secret))
        return;
    if (!Cut())
        Offer({ bridge, true });
}

void Manager::SearchJob()
{
    if (options.log)
        options.log("Smart lights: searching the home network");
    // Bridges paired already are asked for their lamps first, wherever they are known to be
    std::map<std::string, Stored> bridges;
    {
        std::lock_guard lock(mutex);
        for (const auto& l : lights)
            if (l.kind == Kind::Hue)
                bridges[l.bridge] = CurrentLocked(l);
    }
    std::set<std::string> asked;
    for (const auto& [id, l] : bridges)
        if (auto secret = store->LoadSecret(l.Owner()); secret && OfferLamps(id, l.ip, *secret))
            asked.insert(id);

    // Govee's question goes out at the same time, from a thread of its own
    bool port = true;
    std::thread govee([&] {
        port = ScanGovee(0, options.govee, options.second * 9, job_stop, [&](const Found& f) {
            Candidate c;
            c.light.kind = Kind::Govee;
            c.light.id = f.id;
            c.light.ip = f.ip;
            c.light.name = f.name;
            c.light.model = f.model;
            Offer(std::move(c));
            return true;
        });
    });
    std::vector<Found> found;
    if (options.finder && !Cut())
        options.finder->Find(1u << int(Kind::Wled) | 1u << int(Kind::Hue) | 1u << int(Kind::Nanoleaf), options.second * 10, job_stop,
                             [&](const Found& f) {
                                 // (asked at once, one after the other: the search goes on meanwhile)
                                 Stored light;
                                 if (!PrivateAddress(f.ip, options.loopback))
                                     return true;
                                 if (f.kind == Kind::Wled && AskWled(f.ip, light)) {
                                     Offer({ light, false });
                                 } else if (f.kind == Kind::Hue && !asked.count(f.id) && AskHue(f.ip, light)) {
                                     OfferBridge(f.ip, light);
                                 } else if (f.kind == Kind::Nanoleaf) {
                                     Candidate c;
                                     c.pair = true;
                                     c.light.kind = Kind::Nanoleaf;
                                     c.light.id = f.id.empty() ? AddressText(f.ip) : f.id;
                                     c.light.announced = f.id;
                                     c.light.ip = f.ip;
                                     c.light.name = f.name.empty() ? KindName(Kind::Nanoleaf) : f.name;
                                     bool added;
                                     {
                                         std::lock_guard lock(mutex);
                                         added = std::any_of(lights.begin(), lights.end(), [&](const Stored& l) {
                                             return l.kind == Kind::Nanoleaf && (CurrentLocked(l).ip == f.ip || (!f.id.empty() && l.announced == f.id));
                                         });
                                     }
                                     if (!added)
                                         Offer(std::move(c));
                                 }
                                 return !Cut();
                             });
    govee.join();
    size_t n;
    {
        std::lock_guard lock(mutex);
        progress.port_taken = !port;
        n = candidates.size();
    }
    if (options.log && !Cut())
        options.log("Smart lights: the search is over, " + std::to_string(n) + " found that " + (n == 1 ? "isn't" : "aren't")
                    + " added yet" + (port ? "" : " (Govee not looked for: another program has UDP port 4002)"));
    SetProgress(Progress::State::Searched);
}

void Manager::AddByAddress(uint32_t ip)
{
    if (PrivateAddress(ip, options.loopback))
        Post(Progress::State::AskingAddress, {}, [this, ip] { AddressJob(ip); });
}

void Manager::AddressJob(uint32_t ip)
{
    // Only questions that change nothing: what is it?
    Stored light;
    if (AskWled(ip, light)) {
        Offer({ light, false });
    } else if (!Cut() && AskHue(ip, light)) {
        OfferBridge(ip, light);
    } else if (!Cut()) {
        Http http(job_stop);
        // (without a token a controller refuses, but it answers on its own port)
        Response r = http.Send(NanoleafQuestion(ip, options, "0"));
        if (r.problem == Response::Problem::None && (r.status == 401 || r.status == 403)) {
            light = {};
            light.kind = Kind::Nanoleaf;
            light.id = AddressText(ip);
            light.ip = ip;
            light.name = KindName(Kind::Nanoleaf);
            Offer({ light, true });
        } else {
            bool found = false;
            bool port = ScanGovee(ip, options.govee, options.second * 3, job_stop, [&](const Found& f) {
                light = {};
                light.kind = Kind::Govee;
                light.id = f.id;
                light.ip = f.ip;
                light.name = f.name;
                light.model = f.model;
                Offer({ light, false });
                found = true;
                return false;
            });
            if (!found) {
                {
                    std::lock_guard lock(mutex);
                    progress.port_taken = !port;
                }
                SetProgress(Progress::State::NoLightThere);
                return;
            }
        }
    }
    SetProgress(Progress::State::Searched, light.kind == Kind::Hue ? light.Owner() : light.Key());
}

void Manager::Pair(const std::string& candidate)
{
    std::optional<Candidate> chosen;
    {
        std::lock_guard lock(mutex);
        for (const auto& c : candidates)
            if (c.pair && c.light.Owner() == candidate)
                chosen = c;
        // (or one that is added and lost its key)
        for (const auto& l : lights)
            if (!chosen && l.Owner() == candidate && (l.kind == Kind::Hue || l.kind == Kind::Nanoleaf))
                chosen = Candidate { CurrentLocked(l), true };
    }
    if (chosen)
        Post(chosen->light.kind == Kind::Hue ? Progress::State::PressHue : Progress::State::HoldNanoleaf, candidate,
             [this, c = *chosen] { PairJob(c); });
}

void Manager::PairJob(Candidate c)
{
    const bool bridge = c.light.kind == Kind::Hue;
    const std::string asked_for = c.light.Owner();
    Http http(job_stop);
    Secret secret;
    if (bridge) {
        // Is it still the bridge that was found? And its public key, to be held to from now on
        Response r = http.Send(HueQuestion(c.light.ip, options));
        auto read = r.Ok() ? hue::ReadBridge(r.body) : std::nullopt;
        if (!read || read->id != c.light.bridge)
            return SetProgress(Progress::State::PairingFailed, asked_for);
        secret.pin = r.pin;
    }
    // Asked once a second for a minute, while the user presses the button
    uint64_t end = GetTickCount64() + options.second * 60ull;
    int bad = 0;
    while (secret.key.empty()) {
        if (GetTickCount64() >= end)
            return SetProgress(Progress::State::PairingTimedOut, asked_for);
        Request q = bridge ? HueQuestion(c.light.ip, options) : NanoleafQuestion(c.light.ip, options, "new");
        q.method = L"POST";
        if (bridge) {
            q.path = "/api";
            q.pin = secret.pin;
            q.body = hue::PairingRequest();
        } else {
            q.path = "/api/v1/new";
        }
        Response r = http.Send(q);
        if (Cut())
            return;
        if (r.problem == Response::Problem::WrongKey)
            return SetProgress(Progress::State::PairingFailed, asked_for);
        bool waiting = false;
        if (bridge && r.Ok()) {
            if (auto p = hue::ReadPairing(r.body)) {
                secret.key = p->key;
                waiting = p->press_button;
            }
        } else if (!bridge && r.problem == Response::Problem::None) {
            waiting = r.status == 401 || r.status == 403;
            if (r.Ok())
                secret.key = nanoleaf::ReadToken(r.body);
        }
        if (!secret.key.empty())
            break;
        // (an answer that makes no sense, or none: a few times, then it is given up)
        if (!waiting && ++bad >= 10)
            return SetProgress(Progress::State::PairingFailed, asked_for);
        if (WaitForSingleObject(job_stop, options.second) == WAIT_OBJECT_0)
            return;
    }
    if (!bridge) {
        // Which one it is (its serial number), and what it shows
        Response r = http.Send(NanoleafQuestion(c.light.ip, options, secret.key));
        auto info = r.Ok() ? nanoleaf::ReadInfo(r.body) : std::nullopt;
        if (!info)
            return SetProgress(Progress::State::PairingFailed, asked_for);
        c.light.id = info->id;
        c.light.model = info->model;
        c.light.leds = unsigned(info->panels.size());
        if (!info->name.empty())
            c.light.name = info->name;
    }
    const std::string owner = c.light.Owner();
    if (!store->SaveSecret(owner, secret))
        return SetProgress(Progress::State::PairingFailed, asked_for);
    if (options.log)
        options.log("Smart lights: " + Narrow(KindName(c.light.kind)) + " " + Tag(owner) + " is paired");
    {
        std::lock_guard lock(mutex);
        // (the program ends: nobody would add anything, or drop the key later)
        if (stopped) {
            if (std::none_of(lights.begin(), lights.end(), [&](const Stored& l) { return l.Owner() == owner; }))
                store->RemoveSecret(owner);
            return;
        }
        std::erase_if(candidates, [&](const Candidate& k) { return k.pair && k.light.Owner() == asked_for; });
        unused.push_back(owner);
        if (auto link = links.find(owner); link != links.end())
            link->second->Pair(secret, c.light.ip);
        for (auto& l : lights)
            if (l.Owner() == owner) {
                l.ip = c.light.ip;
                store->Save(l);
            }
    }
    if (bridge) {
        OfferLamps(c.light.bridge, c.light.ip, secret);
    } else {
        // (a controller is one light: paired is added)
        Offer({ c.light, false });
        Add(c.light.Key());
    }
    SetProgress(Progress::State::Paired, bridge ? owner : c.light.Key());
}

void Manager::Add(const std::string& candidate)
{
    std::lock_guard lock(mutex);
    if (stopped || options.look_only)
        return;
    auto it = std::find_if(candidates.begin(), candidates.end(),
                           [&](const Candidate& c) { return !c.pair && c.light.Key() == candidate; });
    if (it == candidates.end())
        return;
    if (lights.size() >= kMostLights) {
        progress = { Progress::State::TooMany, candidate, progress.port_taken };
        return;
    }
    Stored light = it->light;
    candidates.erase(it);
    AddLocked(light);
    store->Save(light);
    if (options.log)
        options.log("Smart lights: " + Narrow(KindName(light.kind)) + " " + Tag(light.Owner()) + " added; off in Lightswitch until switched on");
    if (progress.state != Progress::State::Searching)
        progress = { Progress::State::Added, candidate, progress.port_taken };
}

} // namespace net
