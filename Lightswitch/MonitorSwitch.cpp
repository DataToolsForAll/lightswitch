// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "MonitorSwitch.hpp"

#include "lighting/Log.hpp"

#include <algorithm>
#include <cstdlib>
#include <thread>

namespace monitor_switch {

namespace {

/// Never SDC_SAVE_TO_DATABASE: Windows' own memory of the desktop has the monitors on
constexpr UINT32 kSupplied = SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES;

struct Count
{
    int monitors_on = 0, monitors_ready = 0, virtual_on = 0;
};

Count CountOf(const std::vector<Display>& displays)
{
    Count n;
    for (const Display& d : displays) {
        if (d.is_virtual)
            n.virtual_on += d.active;
        else if (d.active)
            n.monitors_on++;
        else
            n.monitors_ready += d.connected;
    }
    return n;
}

class RealWindows final : public System
{
public:
    bool Read(Desktop& now) override { return Query(QDC_ONLY_ACTIVE_PATHS, now); }

    bool List(std::vector<Display>& displays) override
    {
        Desktop all;
        if (!Query(QDC_ALL_PATHS, all))
            return false;
        displays.clear();
        // (a connected display is listed once for each picture it could show)
        for (const auto& path : all.paths) {
            const bool active = (path.flags & DISPLAYCONFIG_PATH_ACTIVE) != 0;
            if (!active && !path.targetInfo.targetAvailable)
                continue;
            const hdrctl::OutputRef id { path.targetInfo.adapterId.LowPart, path.targetInfo.adapterId.HighPart, path.targetInfo.id };
            auto known = std::find_if(displays.begin(), displays.end(), [&](const Display& d) { return d.id == id; });
            if (known == displays.end())
                displays.push_back({ id, active, true, IsVirtual(path) });
            else
                known->active |= active;
        }
        return true;
    }

    LONG Set(const Desktop* to, UINT32 flags) override
    {
        if (!to)
            return SetDisplayConfig(0, nullptr, 0, nullptr, flags);
        Desktop copy = *to; // (it takes them as not const)
        return SetDisplayConfig(UINT32(copy.paths.size()), copy.paths.data(), UINT32(copy.modes.size()),
                                copy.modes.empty() ? nullptr : copy.modes.data(), flags);
    }

    bool IsVirtual(const DISPLAYCONFIG_PATH_INFO& path) override
    {
        return hdrctl::IsVirtualOutput({ path.targetInfo.adapterId.LowPart, path.targetInfo.adapterId.HighPart, path.targetInfo.id },
                                       std::uint32_t(path.targetInfo.outputTechnology));
    }

private:
    static bool Query(UINT32 which, Desktop& out)
    {
        for (int round = 0; round < 4; round++) {
            UINT32 paths = 0, modes = 0;
            if (GetDisplayConfigBufferSizes(which, &paths, &modes) != ERROR_SUCCESS)
                return false;
            out.paths.resize(paths);
            out.modes.resize(modes);
            LONG result = QueryDisplayConfig(which, &paths, out.paths.data(), &modes, out.modes.data(), nullptr);
            if (result == ERROR_INSUFFICIENT_BUFFER)
                continue; // (one came in between)
            if (result != ERROR_SUCCESS)
                return false;
            out.paths.resize(paths);
            out.modes.resize(modes);
            return true;
        }
        return false;
    }
};

constexpr WPARAM kDone = 1, kWentOn = 2, kFresh = 4;

} // namespace

System& Windows()
{
    static RealWindows windows;
    return windows;
}

Offer OfferFrom(const std::vector<Display>& displays)
{
    const Count n = CountOf(displays);
    if (n.monitors_on)
        return n.virtual_on ? Offer::Off : Offer::Nothing;
    return n.monitors_ready && n.virtual_on ? Offer::On : Offer::Nothing;
}

std::optional<Desktop> WithoutMonitors(const Desktop& now, const std::function<bool(const DISPLAYCONFIG_PATH_INFO&)>& is_virtual)
{
    Desktop left;
    left.modes = now.modes; // (the paths point into it; what none points at is ignored)
    std::vector<UINT32> sources;
    for (const auto& path : now.paths) {
        if (!is_virtual(path))
            continue;
        const UINT32 mode = path.sourceInfo.modeInfoIdx;
        // (without its place it can't be moved to where the main display has to be)
        if (mode >= now.modes.size() || now.modes[mode].infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE)
            return std::nullopt;
        left.paths.push_back(path);
        if (std::find(sources.begin(), sources.end(), mode) == sources.end())
            sources.push_back(mode);
    }
    if (left.paths.empty() || left.paths.size() == now.paths.size())
        return std::nullopt;
    auto far_off = [&](UINT32 mode) {
        const POINTL at = now.modes[mode].sourceMode.position;
        return std::llabs(static_cast<long long>(at.x)) + std::llabs(static_cast<long long>(at.y));
    };
    const UINT32 main = *std::min_element(sources.begin(), sources.end(), [&](UINT32 a, UINT32 b) { return far_off(a) < far_off(b); });
    const POINTL origin = now.modes[main].sourceMode.position;
    for (UINT32 mode : sources) {
        left.modes[mode].sourceMode.position.x -= origin.x;
        left.modes[mode].sourceMode.position.y -= origin.y;
    }
    return left;
}

Outcome SwitchOff(System& system, Desktop& before)
{
    Outcome out;
    Desktop now;
    std::vector<Display> displays;
    if (!system.Read(now) || !system.List(displays)) {
        out.how = "Windows doesn't list the displays";
        return out;
    }
    if (OfferFrom(displays) != Offer::Off) {
        out.how = "there is no virtual display beside the monitors";
        return out;
    }
    const auto left = WithoutMonitors(now, [&](const DISPLAYCONFIG_PATH_INFO& path) { return system.IsVirtual(path); });
    if (!left) {
        out.how = "no virtual display could be the only one";
        return out;
    }
    out.error = system.Set(&*left, SDC_VALIDATE | kSupplied);
    if (out.error == ERROR_SUCCESS)
        out.error = system.Set(&*left, SDC_APPLY | kSupplied);
    if (out.error != ERROR_SUCCESS) {
        out.how = "refused by Windows";
        return out;
    }
    before = std::move(now);
    // What counts is what is there afterwards: a picture somewhere, and none on the monitors
    const Count n = system.List(displays) ? CountOf(displays) : Count {};
    if (n.virtual_on && !n.monitors_on) {
        out.done = true;
        out.how = "only the virtual display is left";
        return out;
    }
    const Outcome back = SwitchOn(system, before);
    out.how = std::string(n.virtual_on ? "a monitor stayed on" : "the virtual display went dark too")
        + (back.done ? "; as before again" : "; and what was before couldn't be set again");
    return out;
}

Outcome SwitchOn(System& system, const Desktop& before)
{
    Outcome out;
    auto lit = [&] {
        std::vector<Display> displays;
        return system.List(displays) && CountOf(displays).monitors_on > 0;
    };
    if (!before.paths.empty()) {
        // (it doesn't fit any more once the virtual display is gone)
        out.error = system.Set(&before, SDC_VALIDATE | kSupplied);
        if (out.error == ERROR_SUCCESS)
            out.error = system.Set(&before, SDC_APPLY | kSupplied);
        if (out.error == ERROR_SUCCESS && lit()) {
            out.done = true;
            out.how = "as they were";
            return out;
        }
    }
    for (auto [topology, name] : { std::pair { UINT32(SDC_USE_DATABASE_CURRENT), "as Windows remembers them" },
                                   std::pair { UINT32(SDC_TOPOLOGY_EXTEND), "side by side" } }) {
        const LONG answer = system.Set(nullptr, SDC_APPLY | topology);
        if (answer == ERROR_SUCCESS && lit()) {
            out.done = true;
            out.error = 0;
            out.how = name;
            return out;
        }
        if (answer != ERROR_SUCCESS)
            out.error = answer;
    }
    out.how = out.error ? "refused by Windows" : "no monitor came on (switched off at its button, or no longer connected)";
    return out;
}

Keeper::Next Keeper::Look(const std::vector<Display>& displays, uint64_t now)
{
    if (!off)
        return Next::Nothing;
    const Count n = CountOf(displays);
    if (!n.monitors_on)
        return !n.virtual_on || (wanted && n.monitors_ready) ? Next::On : Next::Nothing;
    if (n.virtual_on && !wanted && now - since < restless_ms && again < most_again) {
        again++;
        return Next::OffAgain;
    }
    off = false;
    return Next::Over;
}

Switch::Switch(HWND w, UINT message, System& s)
    : window(w)
    , done_message(message)
    , system(s)
{
}

Switch::~Switch() = default;

bool Switch::Look()
{
    std::vector<Display> displays;
    if (busy || !system.List(displays))
        return false;
    const Offer was = offer;
    offer = OfferFrom(displays);
    // (asleep, a monitor may say it isn't connected: the way back stays all the same)
    if (offer == Offer::Nothing && keeper.Off())
        offer = Offer::On;
    virtual_here = CountOf(displays).virtual_on > 0;
    return offer != was;
}

bool Switch::Begin(bool on, const char* origin)
{
    if (busy) {
        hdrlog::Write("Monitors: not switched (from %s): a switch is under way", origin);
        return false;
    }
    Look();
    if (offer != (on ? Offer::On : Offer::Off)) {
        hdrlog::Write("Monitors: not switched %s (from %s): %s", on ? "on" : "off", origin,
                      on ? "none is off" : "there is no virtual display to use instead, or no monitor is on");
        return false;
    }
    Start(on, true, origin);
    return true;
}

void Switch::Start(bool on, bool fresh, std::string origin)
{
    busy = true;
    going_off = !on;
    shared->run = ++run;
    tries = fresh ? 0 : tries + 1;
    hdrlog::Write("Monitors: switching %s (from %s)", on ? "on" : "off", origin.c_str());
    std::thread([on, fresh, run = run, shared = shared, window = window, message = done_message, &system = system] {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch monitors");
        Outcome outcome;
        {
            std::lock_guard lock(shared->mutex);
            if (!on && shared->run != run)
                return; // (let go of meanwhile: see PutBack)
            // (off a second time: what is on now isn't what the way back leads to)
            Desktop now;
            outcome = on ? SwitchOn(system, shared->before) : SwitchOff(system, fresh ? shared->before : now);
            if (on && outcome.done)
                shared->before = {};
        }
        hdrlog::Write("Monitors: %s %s: %s%s", outcome.done ? "switched" : "not switched", on ? "on" : "off", outcome.how.c_str(),
                      outcome.error ? (" (error " + std::to_string(outcome.error) + ")").c_str() : "");
        PostMessageW(window, message, (outcome.done ? kDone : 0) | (on ? kWentOn : 0) | (fresh ? kFresh : 0), LPARAM(run));
    }).detach();
}

Switch::Finished Switch::Finish(WPARAM wparam, LPARAM lparam)
{
    if (unsigned(lparam) != run)
        return {}; // (let go of meanwhile)
    busy = false;
    const Finished f { (wparam & kWentOn) != 0, (wparam & kDone) != 0, (wparam & kFresh) != 0 };
    if (f.done && f.on)
        keeper.WentOn();
    else if (f.done && f.fresh)
        keeper.WentOff(GetTickCount64());
    TellOff();
    Look();
    return f;
}

void Switch::TellOff()
{
    if (keeper.Off() != told_off) {
        told_off = keeper.Off();
        if (on_off)
            on_off(told_off);
    }
}

void Switch::Back(const char* origin)
{
    keeper.WantOn();
    if (!busy && keeper.Off())
        Start(true, true, origin);
}

void Switch::Check()
{
    if (busy || !keeper.Off())
        return;
    std::vector<Display> displays;
    if (!system.List(displays))
        return;
    switch (keeper.Look(displays, GetTickCount64())) {
    case Keeper::Next::Nothing:
        if (keeper.Wanted())
            tries++; // (no monitor has reported in: looked for less often after a while)
        break;
    case Keeper::Next::On: Start(true, false, keeper.Wanted() ? "asked for before" : "the virtual display is gone"); break;
    case Keeper::Next::OffAgain: Start(false, false, "a monitor came back by itself"); break;
    case Keeper::Next::Over:
        hdrlog::Write("Monitors: on again, not by Lightswitch");
        if (std::unique_lock lock(shared->mutex, std::try_to_lock); lock)
            shared->before = {};
        TellOff();
        break;
    }
}

void Switch::Again()
{
    if (!keeper.Off())
        return;
    tries = 0;
    Check();
}

void Switch::LeftOff()
{
    if (keeper.Off() || busy)
        return;
    keeper.WentOff(GetTickCount64());
    keeper.WantOn();
    told_off = true;
    Check();
}

void Switch::PutBack(DWORD wait_ms)
{
    if (!keeper.Off() && !(busy && going_off))
        return;
    /* They count as off, and as wanted on, until one is on: what fails here is tried again (Check). Another
     * person's session, the lock screen and a PC falling asleep all let Windows refuse it. */
    if (!keeper.Off())
        keeper.WentOff(GetTickCount64());
    keeper.WantOn();
    TellOff();
    // A switch off under way is not begun any more, or undone here right after it
    shared->run = ++run;
    busy = true;
    going_off = false;
    tries = 0;
    hdrlog::Write("Monitors: switching on (Lightswitch lets go of the PC)");
    back.reset();
    if (HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr))
        back.reset(event, CloseHandle);
    std::thread([shared = shared, over = back, run = run, window = window, message = done_message, &system = system] {
        Outcome outcome;
        {
            std::lock_guard lock(shared->mutex);
            // (one that was asked for just before has done it already: their places stay as they are)
            std::vector<Display> displays;
            if (shared->before.paths.empty() && system.List(displays) && CountOf(displays).monitors_on)
                outcome = { true, 0, "on already" };
            else
                outcome = SwitchOn(system, shared->before);
            if (outcome.done)
                shared->before = {};
            hdrlog::Write("Monitors: %s: %s%s", outcome.done ? "switched on" : "not switched on", outcome.how.c_str(),
                          outcome.error ? (" (error " + std::to_string(outcome.error) + ")").c_str() : "");
        }
        if (outcome.done)
            shared->is_back = run;
        PostMessageW(window, message, (outcome.done ? kDone : 0) | kWentOn, LPARAM(run));
        if (over)
            SetEvent(over.get());
    }).detach();
    WaitBack(wait_ms);
}

void Switch::WaitBack(DWORD wait_ms)
{
    // (noted here too: at the end of the program nobody reads its message any more)
    if (back && wait_ms && WaitForSingleObject(back.get(), wait_ms) == WAIT_OBJECT_0 && shared->is_back == run) {
        keeper.WentOn();
        TellOff();
    }
}

} // namespace monitor_switch
