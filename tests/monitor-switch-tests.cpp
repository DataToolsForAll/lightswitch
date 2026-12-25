// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The monitors off and on while a virtual display is used (MonitorSwitch.hpp), against a Windows of
 * this test's own: no display is asked or changed. */

#include "MonitorSwitch.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <utility>

namespace {

using namespace monitor_switch;

int failed = 0;
void Check(bool ok, const char* what)
{
    if (!ok) {
        failed++;
        std::printf("FAIL: monitors off and on: %s\n", what);
    }
}

constexpr UINT32 kLeft = 1, kRight = 2, kTablet = 10, kPhone = 11;

/// Windows with two monitors on one graphics card and virtual displays on a software one
class PretendWindows final : public System
{
public:
    std::map<UINT32, POINTL> on;   ///< the desktop: which displays, where
    std::vector<UINT32> connected;
    std::map<UINT32, POINTL> remembered; ///< what Windows itself would set
    LONG refuse = 0;               ///< what every change is answered with
    bool drops_virtual = false;    ///< the virtual display's driver gives up when it is the only one
    bool stubborn = false;         ///< a monitor stays on whatever is asked
    bool saved = false;            ///< someone told Windows to store a desktop
    int applied = 0;

    static bool Virtual(UINT32 id) { return id >= 10; }
    bool Has(UINT32 id) const { return std::find(connected.begin(), connected.end(), id) != connected.end(); }

    bool Read(Desktop& now) override
    {
        now = {};
        for (auto& [id, at] : on) {
            DISPLAYCONFIG_MODE_INFO target {}, source {};
            target.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_TARGET;
            target.id = id;
            source.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
            source.sourceMode.width = 100;
            source.sourceMode.position = at;
            DISPLAYCONFIG_PATH_INFO path {};
            path.flags = DISPLAYCONFIG_PATH_ACTIVE;
            path.targetInfo.id = id;
            path.targetInfo.modeInfoIdx = UINT32(now.modes.size());
            path.sourceInfo.modeInfoIdx = UINT32(now.modes.size() + 1);
            now.modes.push_back(target);
            now.modes.push_back(source);
            now.paths.push_back(path);
        }
        return true;
    }
    bool List(std::vector<Display>& displays) override
    {
        displays.clear();
        for (UINT32 id : connected)
            displays.push_back({ { 0, 0, id }, on.contains(id), true, Virtual(id) });
        return true;
    }
    LONG Set(const Desktop* to, UINT32 flags) override
    {
        saved |= (flags & SDC_SAVE_TO_DATABASE) != 0;
        if (refuse)
            return refuse;
        std::map<UINT32, POINTL> next;
        if (to) {
            for (const auto& path : to->paths) {
                if (!Has(path.targetInfo.id) || path.sourceInfo.modeInfoIdx >= to->modes.size())
                    return ERROR_INVALID_PARAMETER;
                next[path.targetInfo.id] = to->modes[path.sourceInfo.modeInfoIdx].sourceMode.position;
            }
            // (as the real one: some display has to be the main one)
            if (std::none_of(next.begin(), next.end(), [](const auto& d) { return d.second.x == 0 && d.second.y == 0; }))
                return ERROR_INVALID_PARAMETER;
        } else if (flags & SDC_TOPOLOGY_EXTEND && !(flags & SDC_TOPOLOGY_CLONE)) {
            LONG x = 0;
            for (UINT32 id : connected)
                next[id] = { std::exchange(x, x + 100), 0 };
        } else {
            for (auto& [id, at] : remembered)
                if (Has(id))
                    next[id] = at;
        }
        if (next.empty())
            return ERROR_GEN_FAILURE;
        if (flags & SDC_VALIDATE)
            return ERROR_SUCCESS;
        applied++;
        if (stubborn && on.contains(kLeft))
            next.try_emplace(kLeft, on[kLeft]);
        on = next;
        if (drops_virtual && std::none_of(on.begin(), on.end(), [](const auto& d) { return !Virtual(d.first); }))
            on.clear();
        return ERROR_SUCCESS;
    }
    bool IsVirtual(const DISPLAYCONFIG_PATH_INFO& path) override { return Virtual(path.targetInfo.id); }

    int Monitors() const { return int(std::count_if(on.begin(), on.end(), [](const auto& d) { return !Virtual(d.first); })); }
    void Unplug(UINT32 id)
    {
        std::erase(connected, id);
        on.erase(id);
    }
};

PretendWindows Desk()
{
    PretendWindows w;
    w.connected = { kLeft, kRight, kTablet };
    w.on = { { kLeft, { 0, 0 } }, { kRight, { 100, 0 } }, { kTablet, { 200, 50 } } };
    w.remembered = { { kLeft, { 0, 0 } }, { kRight, { 100, 0 } } };
    return w;
}

Offer Offered(PretendWindows& w)
{
    std::vector<Display> displays;
    w.List(displays);
    return OfferFrom(displays);
}

void OfferTests()
{
    PretendWindows w = Desk();
    Check(Offered(w) == Offer::Off, "monitors and a virtual display: they can go off");
    w.Unplug(kTablet);
    Check(Offered(w) == Offer::Nothing, "without a virtual display they can't");
    Desktop before;
    const auto was = w.on.size();
    Check(!SwitchOff(w, before).done && w.on.size() == was && w.applied == 0 && before.paths.empty(), "nor when asked to all the same: nothing is touched");
    w = Desk();
    w.on.erase(kLeft);
    w.on.erase(kRight);
    w.on[kTablet] = { 0, 0 };
    Check(Offered(w) == Offer::On, "only the virtual display is on (whoever did that): they can go on");
    w.Unplug(kLeft);
    w.Unplug(kRight);
    Check(Offered(w) == Offer::Nothing, "a PC without monitors has nothing to switch");
}

void RoundTests()
{
    PretendWindows w = Desk();
    Desktop before;
    Outcome off = SwitchOff(w, before);
    Check(off.done && w.Monitors() == 0 && w.on.size() == 1, "off: only the virtual display is left");
    Check(w.on[kTablet].x == 0 && w.on[kTablet].y == 0, "as the main one");
    Outcome on = SwitchOn(w, before);
    Check(on.done && w.on.size() == 3 && w.on[kRight].x == 100 && w.on[kTablet].x == 200 && w.on[kTablet].y == 50, "on: every display where it was");
    Check(!w.saved, "Windows is never told to store it");

    // Two virtual displays keep their places to one another
    w = Desk();
    w.connected.push_back(kPhone);
    w.on[kPhone] = { 300, 50 };
    Check(SwitchOff(w, before).done && w.on[kTablet].x == 0 && w.on[kPhone].x == 100 && w.on[kPhone].y == 0, "two virtual displays: the nearer one becomes the main one");

    // The virtual display went meanwhile
    w = Desk();
    SwitchOff(w, before);
    w.Unplug(kTablet);
    on = SwitchOn(w, before);
    Check(on.done && w.Monitors() == 2 && w.on[kRight].x == 100, "on without the virtual display: as Windows remembers them");
    // ... and Windows remembers a desktop without monitors
    w = Desk();
    SwitchOff(w, before);
    w.remembered = { { kTablet, { 0, 0 } } };
    on = SwitchOn(w, {});
    Check(on.done && w.Monitors() == 2, "nothing known and nothing remembered: side by side");
    // One monitor was unplugged
    w = Desk();
    SwitchOff(w, before);
    w.Unplug(kRight);
    Check(SwitchOn(w, before).done && w.Monitors() == 1, "with one monitor gone the other comes on");
    // None can
    w.Unplug(kLeft);
    w.on = { { kTablet, { 0, 0 } } };
    on = SwitchOn(w, before);
    Check(!on.done && w.on.size() == 1, "no monitor there: said so, and the virtual display stays");
}

void TroubleTests()
{
    Desktop before;
    PretendWindows w = Desk();
    w.refuse = ERROR_ACCESS_DENIED; // (the lock screen shows)
    Outcome off = SwitchOff(w, before);
    Check(!off.done && off.error == ERROR_ACCESS_DENIED && w.Monitors() == 2, "refused by Windows: nothing has changed");

    w = Desk();
    w.drops_virtual = true;
    off = SwitchOff(w, before);
    Check(!off.done && w.Monitors() == 2, "the virtual display goes dark as the only one: the monitors are back at once");

    w = Desk();
    w.stubborn = true;
    off = SwitchOff(w, before);
    Check(!off.done && w.Monitors() == 2 && w.on.size() == 3, "a monitor stays on: everything as before");

    // A virtual display whose place Windows doesn't tell can't become the main one
    Desktop now;
    w = Desk();
    w.Read(now);
    now.paths.back().sourceInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
    Check(!WithoutMonitors(now, [](const auto& p) { return PretendWindows::Virtual(p.targetInfo.id); }), "no place, no switch");
}

void KeeperTests()
{
    using Next = Keeper::Next;
    PretendWindows w = Desk();
    std::vector<Display> displays;
    auto look = [&](Keeper& k, uint64_t now) {
        w.List(displays);
        return k.Look(displays, now);
    };
    Keeper k;
    Check(look(k, 0) == Next::Nothing, "never switched off: none of its business");
    Desktop before;
    SwitchOff(w, before);
    k.WentOff(1000);
    Check(look(k, 2000) == Next::Nothing && k.Off(), "off, and the virtual display is there");
    w.Unplug(kTablet);
    Check(look(k, 3000) == Next::On && look(k, 900000) == Next::On && k.Off(), "the virtual display is gone: the monitors have to come back, however often it takes");
    k.WentOn();
    Check(look(k, 4000) == Next::Nothing, "until they are");

    w = Desk();
    k.WentOff(1000);
    Check(look(k, 2000) == Next::OffAgain && look(k, 5000) == Next::OffAgain, "a monitor that comes back as it falls asleep goes off again");
    Check(look(k, 8000) == Next::Over && !k.Off(), "twice, not for ever");
    k.WentOff(1000);
    Check(look(k, 1000 + Keeper::restless_ms) == Next::Over, "later it was somebody's wish");
    // Somebody wants them on, whatever stands in the way at first
    w = Desk();
    SwitchOff(w, before);
    k.WentOff(1000);
    k.WantOn();
    Check(look(k, 2000) == Next::On && look(k, 4000) == Next::On, "asked for: tried again until one is on");
    w.Unplug(kLeft);
    w.Unplug(kRight);
    Check(look(k, 6000) == Next::Nothing && k.Wanted(), "none reports in: the virtual display is left in peace");
    w.connected.push_back(kLeft);
    Check(look(k, 8000) == Next::On, "one does: on");
    w.on[kLeft] = { 100, 0 };
    Check(look(k, 9000) == Next::Over && !k.Off(), "it came on by itself: never off again after that");
    k.WentOff(1000);
    Check(!k.Wanted(), "a new switch off starts afresh");
    k.WentOn();
    k.WantOn();
    Check(!k.Wanted(), "nothing to want while they are on");

    w = Desk();
    w.Unplug(kTablet);
    k.WentOff(1000);
    Check(look(k, 2000) == Next::Over, "Windows brought them back as the virtual display went: done");
}

/// The Switch itself, with its thread and its messages, as the program has it
class Program
{
public:
    static constexpr UINT kDone = WM_APP + 1;
    Program(PretendWindows& w)
        : windows(w)
        , window(CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr))
        , monitors(window, kDone, w)
    {
        monitors.on_off = [this](bool off) { noted = off; };
    }
    ~Program()
    {
        monitors.WaitBack(5000);
        DestroyWindow(window);
    }
    /// The message loop, until the switch under way is over
    Switch::Finished Finish()
    {
        MSG msg {};
        for (const ULONGLONG end = GetTickCount64() + 5000; GetTickCount64() < end;) {
            if (PeekMessageW(&msg, window, kDone, kDone, PM_REMOVE)) {
                if (const auto f = monitors.Finish(msg.wParam, msg.lParam); !monitors.Busy())
                    return f;
            } else {
                Sleep(1);
            }
        }
        Check(false, "a switch never ended");
        return {};
    }
    bool TurnOff() { return monitors.Begin(false, "the test") && Finish().done; }

    PretendWindows& windows;
    HWND window;
    Switch monitors;
    bool noted = false;
};

void LetGoTests()
{
    // Another person signs in beside this one: Windows refuses the program the switch from then on
    {
        PretendWindows w = Desk();
        Program p(w);
        Check(p.TurnOff() && w.Monitors() == 0 && p.monitors.OffByUs() && p.noted, "off, and noted for a program that is ended by force");
        w.refuse = ERROR_ACCESS_DENIED;
        p.monitors.PutBack(2000);
        Check(p.monitors.OffByUs() && p.noted, "letting go refused: not forgotten that they are off");
        Check(!p.Finish().done && w.Monitors() == 0 && p.monitors.OffByUs() && p.monitors.BackWanted() && !p.monitors.Busy(), "and they stay wanted");
        // The timer, meanwhile
        for (int i = 0; i < 3; i++) {
            p.monitors.Check();
            Check(p.monitors.Busy() && !p.Finish().done && p.monitors.OffByUs(), "tried again, refused again");
        }
        // This session is back (TakeBack), or unlocked
        w.refuse = 0;
        p.monitors.Again();
        Check(p.monitors.Busy() && p.Finish().done && w.Monitors() == 2 && w.on[kRight].x == 100 && w.on[kTablet].x == 200, "back: on, each where it was");
        Check(!p.monitors.OffByUs() && !p.noted, "and only now over");
        const int applied = w.applied;
        p.monitors.Again();
        p.monitors.Check();
        Check(!p.monitors.Busy() && w.applied == applied, "nothing more to do");
    }
    // Locked, and the virtual display goes: refused on the lock screen until the unlock
    {
        PretendWindows w = Desk();
        Program p(w);
        p.TurnOff();
        w.refuse = ERROR_ACCESS_DENIED;
        w.Unplug(kTablet);
        for (int i = 0; i < 20; i++) {
            p.monitors.Check();
            p.Finish();
        }
        Check(p.monitors.OffByUs() && p.monitors.Tries() >= 12, "refused on the lock screen for minutes: looked at less often, not given up");
        w.refuse = 0;
        p.monitors.Again();
        Check(p.monitors.Tries() <= 1 && p.Finish().done && w.Monitors() == 2, "unlocked: on at once");
    }
    // The PC falls asleep: on before it does
    {
        PretendWindows w = Desk();
        Program p(w);
        p.TurnOff();
        p.monitors.PutBack(0);
        p.monitors.WaitBack(2000);
        Check(w.Monitors() == 2 && !p.monitors.OffByUs() && !p.noted, "asleep with the monitors on, known before any message is read");
        Check(p.Finish().on && !p.monitors.OffByUs(), "and after it");
    }
    // ... and Windows was too busy with that: after waking up
    {
        PretendWindows w = Desk();
        Program p(w);
        p.TurnOff();
        w.refuse = ERROR_GEN_FAILURE;
        p.monitors.PutBack(500);
        p.Finish();
        w.refuse = 0;
        p.monitors.Again();
        Check(p.Finish().done && w.Monitors() == 2, "refused while it fell asleep: on after it woke up");
    }
    // Let go of while a switch off is still under way: whichever comes first, they end up on
    for (int i = 0; i < 20; i++) {
        PretendWindows w = Desk();
        Program p(w);
        p.monitors.Begin(false, "the test");
        if (i % 2)
            Sleep(i % 5);
        p.monitors.PutBack(i % 3 ? 2000 : 0);
        p.Finish();
        Check(w.Monitors() == 2 && !p.monitors.OffByUs(), "let go of in the middle of a switch off");
    }
    // Asked back on, and let go of right after that: once, and each stays where it was
    {
        PretendWindows w = Desk();
        w.remembered = { { kLeft, { 0, 0 } }, { kRight, { -100, 0 } } }; // (Windows remembers them the other way round)
        Program p(w);
        p.TurnOff();
        p.monitors.Back("the test");
        p.monitors.PutBack(2000);
        p.Finish();
        Check(w.Monitors() == 2 && w.on[kRight].x == 100 && !p.monitors.OffByUs(), "on once, where they were");
    }
    // They were never off: nothing is touched
    {
        PretendWindows w = Desk();
        Program p(w);
        p.monitors.PutBack(100);
        p.monitors.Again();
        Check(!p.monitors.Busy() && w.applied == 0, "never off: letting go changes nothing");
    }
    // Ended by force while they were off: the next start brings them back; if Windows did, that is all
    {
        PretendWindows w = Desk();
        Desktop before;
        SwitchOff(w, before);
        Program p(w);
        p.monitors.LeftOff();
        Check(p.Finish().done && w.Monitors() == 2 && !p.monitors.OffByUs() && !p.noted, "left off the last time: on");
        p.noted = true;
        const int applied = w.applied;
        p.monitors.LeftOff();
        Check(!p.monitors.Busy() && !p.monitors.OffByUs() && !p.noted && w.applied == applied, "on already: only the note goes");
    }
}

} // namespace

int MonitorSwitchTests()
{
    failed = 0;
    OfferTests();
    RoundTests();
    TroubleTests();
    KeeperTests();
    LetGoTests();
    return failed;
}
