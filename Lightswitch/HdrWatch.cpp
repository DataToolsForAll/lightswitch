// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "HdrWatch.hpp"

#include "HdrProgramsCore.hpp"

#include "lighting/Log.hpp"

#include <algorithm>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

/// No notification covers every way HDR can change, so it is also read on a timer
constexpr UINT kPollMs = 2000;
/// ... less often while nobody sees it, and least where no display has HDR (one that comes, or
/// has HDR switched on in its menu, is a display change, which Windows does tell)
constexpr UINT kPollAwayMs = 15000;
constexpr UINT kPollNoHdrMs = 30000;
/// After a switch or a display change: read again this often, this many times
constexpr UINT kSettleMs = 500;
constexpr unsigned kSettleReadsAfterSwitch = 6;
constexpr unsigned kSettleReadsAfterDisplayChange = 10;

/// How the worker's result travels in the done message: wParam is one of these, with kWentOn
/// added when the switch was to be on, lParam the state afterwards
constexpr WPARAM kWentOn = 0x100;
constexpr WPARAM kRefused = 0;      ///< Windows switched no display
constexpr WPARAM kMoved = 1;        ///< a display changed
constexpr WPARAM kAlreadyThere = 2; ///< every display with HDR was in that state already
constexpr WPARAM kPartly = 3;       ///< a display changed, and Windows refused another

LPARAM Pack(hdrctl::State state)
{
    return LPARAM(state);
}

hdrctl::State Unpack(LPARAM value)
{
    switch (value) {
    case LPARAM(hdrctl::State::On): return hdrctl::State::On;
    case LPARAM(hdrctl::State::Off): return hdrctl::State::Off;
    default: return hdrctl::State::Unavailable;
    }
}

const char* Word(hdrctl::State state)
{
    switch (state) {
    case hdrctl::State::On: return "on";
    case hdrctl::State::Off: return "off";
    case hdrctl::State::Unavailable: break;
    }
    return "no HDR";
}

std::string Utf8(const std::wstring& text)
{
    char utf8[512] = {};
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), int(text.size()), utf8, int(sizeof(utf8)) - 1, nullptr, nullptr);
    return utf8;
}

/// Windows' error as its number and its own words for it: "5 (Access is denied)"
std::string ErrorText(long error)
{
    std::string text = std::to_string(error);
    wchar_t words[256] = {};
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, DWORD(error), 0, words,
                             DWORD(std::size(words)), nullptr);
    while (n > 0 && (words[n - 1] == L'\r' || words[n - 1] == L'\n' || words[n - 1] == L' ' || words[n - 1] == L'.'))
        words[--n] = 0;
    if (n > 0)
        text += " (" + Utf8(words) + ")";
    return text;
}

/// What the switch did on each display, for the log:
/// "AW3225QF off -> on; iPad: refused by Windows, error 5 (Access is denied)"
std::string Steps(const std::vector<hdrctl::SwitchStep>& steps, bool on)
{
    hdrctl::State wanted = on ? hdrctl::State::On : hdrctl::State::Off;
    std::string text;
    for (const auto& step : steps) {
        std::string part = Utf8(step.name);
        if (step.before == hdrctl::State::Unavailable)
            part += ": no HDR";
        else if (!step.sent)
            part += std::string(": ") + Word(step.before) + " already";
        else if (!step.taken && step.colour_error)
            part += ": refused by Windows, error " + ErrorText(step.error) + ", then " + ErrorText(step.colour_error);
        else if (!step.taken && step.error && step.after != wanted)
            part += ": refused by Windows, error " + ErrorText(step.error);
        else if (step.after == wanted)
            part += std::string(" ") + Word(step.before) + " -> " + Word(step.after);
        else
            part += std::string(": Windows took the request, but it is still ") + Word(step.after);
        text += (text.empty() ? "" : "; ") + part;
    }
    return text.empty() ? "no display" : text;
}

} // namespace

HdrWatch::HdrWatch(const Wiring& wiring_)
    : wiring(wiring_)
{
    state = hdrctl::SystemState();
    Pace();
}

HdrWatch::~HdrWatch()
{
    KillTimer(wiring.window, wiring.poll_timer);
    KillTimer(wiring.window, wiring.settle_timer);
}

bool HdrWatch::BeginSwitch(const char* origin, std::optional<bool> to)
{
    if (state == hdrctl::State::Unavailable) {
        hdrlog::Write("HDR: not switched (from %s): no display has HDR", origin);
        return false;
    }
    if (switching.exchange(true)) {
        hdrlog::Write("HDR: not switched (from %s): a switch is under way", origin);
        return false;
    }
    // The way the worker will go, unless the state changes before it reads it (its line says)
    hdrlog::Write("HDR: switching %s (from %s)", to.value_or(state != hdrctl::State::On) ? "on" : "off", origin);
    HWND window = wiring.window;
    UINT done = wiring.done_message;
    std::string from = origin;
    std::thread([window, done, from, to] {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch HDR switch");
        // A color mode change makes Windows put the mouse pointer in the middle of the
        // screen. Where it was is noted first and given back afterwards.
        POINT pointer {};
        bool know_pointer = GetCursorPos(&pointer) != FALSE;
        // Without a target: off when any display is on, otherwise on, as they are now
        hdrctl::State now = hdrctl::SystemState();
        bool on = to.value_or(now != hdrctl::State::On);
        std::vector<hdrctl::SwitchStep> steps;
        bool tried = to || now != hdrctl::State::Unavailable;
        std::optional<hdrctl::State> after = tried ? hdrctl::SwitchAll(on, &steps) : std::nullopt;
        if (know_pointer)
            SetCursorPos(pointer.x, pointer.y);
        if (tried)
            hdrlog::Write("HDR: %s %s (from %s): %s", after ? "switched" : "not switched", on ? "on" : "off", from.c_str(),
                          Steps(steps, on).c_str());
        else
            hdrlog::Write("HDR: not switched (from %s): no display has HDR now", from.c_str());
        // A display counts once Windows took its request, though it may still report the old state
        // for a moment: only "every display was there already" leaves nothing to undo later
        auto outcome = hdr_programs::Judge(steps);
        PostMessageW(window, done,
                     (!after || outcome.Failed() ? kRefused : !outcome.moved ? kAlreadyThere : outcome.refused ? kPartly : kMoved)
                         | (on ? kWentOn : 0),
                     Pack(after.value_or(hdrctl::State::Unavailable)));
    }).detach();
    return true;
}

bool HdrWatch::FinishSwitch(WPARAM wparam, LPARAM lparam, bool* moved, bool* refused, bool* to)
{
    switching = false;
    if (to)
        *to = (wparam & kWentOn) != 0;
    wparam &= ~kWentOn;
    bool switched = wparam != kRefused;
    if (moved)
        *moved = wparam == kMoved || wparam == kPartly;
    if (refused)
        *refused = wparam == kRefused || wparam == kPartly;
    // When Windows refused one, the displays are asked what they are doing instead (the answer
    // leaves out those that refused)
    state = switched && wparam != kPartly ? Unpack(lparam) : hdrctl::SystemState();
    Pace();
    // The state just reported may still be the one before the switch: look again shortly
    SettleFor(kSettleReadsAfterSwitch);
    return switched;
}

/// The poll timer at the pace that suits the state (Windows may put it off a little, to wake
/// the processor for several timers at once)
void HdrWatch::Pace()
{
    UINT ms = state == hdrctl::State::Unavailable ? kPollNoHdrMs : away ? kPollAwayMs : kPollMs;
    if (ms != std::exchange(pace, ms))
        SetCoalescableTimer(wiring.window, wiring.poll_timer, ms, nullptr, ms / 4);
}

bool HdrWatch::SetAway(bool now_away)
{
    if (away == now_away)
        return false;
    away = now_away;
    bool changed = !away && !switching && Refresh();
    Pace();
    return changed;
}

bool HdrWatch::Refresh()
{
    hdrctl::State now = hdrctl::SystemState();
    bool changed = now != state;
    state = now;
    Pace();
    return changed;
}

bool HdrWatch::OnDisplayChange()
{
    if (Refresh())
        return true;
    SettleFor(kSettleReadsAfterDisplayChange);
    return false;
}

void HdrWatch::SettleFor(unsigned reads)
{
    settle_reads_left = reads;
    SetTimer(wiring.window, wiring.settle_timer, kSettleMs, nullptr);
}

bool HdrWatch::OnTimer(UINT_PTR timer, bool& changed)
{
    changed = false;
    if (timer == wiring.poll_timer) {
        // During a switch the worker's result is the one that counts
        if (!switching)
            changed = Refresh();
        return true;
    }
    if (timer == wiring.settle_timer) {
        changed = Refresh();
        if (settle_reads_left > 0)
            --settle_reads_left;
        // Once it has moved there is nothing left to wait for
        if (changed || settle_reads_left == 0)
            KillTimer(wiring.window, wiring.settle_timer);
        return true;
    }
    return false;
}
