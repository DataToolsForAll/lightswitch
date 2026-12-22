// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef BRIGHTNESS_HPP_
#define BRIGHTNESS_HPP_

#include "WinSdk.h"
#include "DisplayHdr.h"
#include "Lang.hpp"
#include "Settings.hpp"

#include <cstdlib>
#include <cmath>
#include <algorithm>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace brightness {

/// How brightness is controlled for a display
enum class Method
{
    /// No way to control brightness
    None,
    /// Built-in display, via WMI (same as the Windows brightness slider)
    WMI,
    /// External monitor, via DDC/CI (monitor backlight)
    DDC,
    /// "SDR content brightness" (HDR mode only)
    SdrWhite,
};

/// What a slider sets. With HDR on a display can have both at once.
enum class Kind
{
    /// The display's own brightness: built-in (WMI) or external monitor (DDC/CI)
    Backlight,
    /// "SDR content brightness" (HDR mode only)
    SdrContent,
};

/// One way of setting a display's brightness
struct Control
{
    /// None: the display has no control of this kind (right now)
    Method method = Method::None;
    /// In percent, if known; where the control doesn't apply now, the last value known
    std::optional<int> percent;
    /// False: the display has this control, but it does nothing in the present HDR state (the
    /// backlight while HDR is on, SDR content while it is off). The flyout leaves it out, and
    /// it is not written to.
    bool applies = true;
    /// How many steps it has from 0 to 100% (a monitor's own maximum, a laptop's list of levels)
    unsigned steps = 100;
};

/**
 * Where a small change by key or wheel takes a control with `steps` steps: `delta` percent on, or,
 * where its steps are larger than that, one step on. (Else the monitor would round the change
 * away, read back as before, and the key would seem to do nothing.)
 */
inline int StepTo(int from, int delta, unsigned steps)
{
    const double step = 100.0 / std::max(steps, 1u);
    if (delta == 0 || std::abs(delta) >= step)
        return std::clamp(from + delta, 0, 100);
    long at = std::lround(from / step) + (delta > 0 ? 1 : -1);
    return std::clamp(int(std::lround(at * step)), 0, 100);
}

/// State of a single display
/// A monitor's own brightness value (VCP 0x10) as a percentage of its `maximum`
inline int DdcToPercent(unsigned long value, unsigned long maximum)
{
    return maximum ? std::clamp(int(std::lround(value * 100.0 / maximum)), 0, 100) : 0;
}
inline unsigned long DdcFromPercent(int percent, unsigned long maximum)
{
    return static_cast<unsigned long>(std::lround(std::clamp(percent, 0, 100) * maximum / 100.0));
}
/// Whether a value read back is the one written: the same step, or within 2% (some monitors round).
/// A monitor with few steps reads back a percentage well off the one asked for.
inline bool DdcTaken(int percent, unsigned long maximum, unsigned long back, unsigned long back_maximum)
{
    return (back_maximum == maximum && back == DdcFromPercent(percent, maximum))
        || std::abs(DdcToPercent(back, back_maximum) - percent) <= 2;
}

struct DisplayState
{
    /// Stable key identifying the display
    std::wstring key;
    /// Display name
    std::wstring name;
    bool internal = false;
    /// No screen at all (a streaming or remote display; see hdrctl::Screen): no backlight to set
    bool virtual_display = false;
    /// Its monitor can't be told from the one that shows the same picture (Windows' Duplicate), so
    /// its backlight is left alone
    bool duplicated = false;
    /// The primary display (MONITORINFOF_PRIMARY: the one at the desktop's origin)
    bool primary = false;
    /// This display's own HDR state (Unavailable: it can't do HDR)
    hdrctl::State hdr_state = hdrctl::State::Unavailable;
    /// WMI, DDC or None
    Control backlight;
    /// SdrWhite or None (None on displays without HDR, on built-in displays, or where Windows
    /// refused it); with HDR off it is there but doesn't apply
    Control sdr;
    /// SDR white level, if sdr.method is SdrWhite
    float nits = 0;

    Control& Of(Kind kind) { return kind == Kind::SdrContent ? sdr : backlight; }
    const Control& Of(Kind kind) const { return kind == Kind::SdrContent ? sdr : backlight; }
};

/// A display's name as it is shown: its own, or the one made up for a display without any
/// (FallbackName in common/DisplayHdr.cpp, English there for the log and lsw)
inline std::wstring ShownName(const std::wstring& name)
{
    constexpr std::wstring_view numbered = L"Display ";
    if (name == L"Built-in display")
        return T(L"Built-in display"); // lang: a laptop's own screen
    if (name == L"Display")
        return TC(L"monitor", L"Display"); // lang: a monitor without a name of its own
    if (name.size() > numbered.size() && name.starts_with(numbered) && name.find_first_not_of(L"0123456789", numbered.size()) == std::wstring::npos)
        return lang::Fill(T(L"Display %1"), { name.substr(numbered.size()) }); // lang: a monitor without a name of its own; %1 is its number
    return name;
}

/// How often the monitors are asked whether they are still on (for "lights out")
enum class Watch
{
    /// Not at all (the setting is off, or the lights are out for another reason)
    Off,
    /// The lights are on: every few seconds
    Normal,
    /// The lights are out because no display is on: more often, so they come back quickly
    Quick,
};

/// Whether any display counts as on, as the last looks found
struct Presence
{
    /// No display counts as on: every listed display is virtual, is listed with no monitor
    /// device behind it, or is a monitor that answered DDC/CI earlier and has stopped
    /// answering; or Windows lists none
    bool none_on = false;
    /// What the latest change of `none_on` was down to, the monitors named
    std::wstring why;
};

/**
 * Brightness control service.
 * All (potentially slow) hardware access happens on a worker thread.
 * When the state changes a message is posted to the notification window.
 * Brightness changes are coalesced, ie only the latest requested value is applied,
 * so dragging a slider stays smooth even with slow DDC/CI monitors.
 */
class Service
{
public:
    /// `remember`: which monitors answer DDC/CI is stored for the next run (the program
    /// itself; a diagnostic mode only reads it)
    Service(HWND notify_wnd, UINT notify_msg, bool remember = false);
    ~Service();

    /// Request re-detection of displays and re-reading brightness values.
    void Refresh(bool redetect);
    /// Set one kind of brightness of a display
    void SetBrightness(const std::wstring& key, Kind kind, int percent);
    /// Set one kind of brightness of all displays that have it
    void SetBrightnessAll(Kind kind, int percent);
    /// Whether an external monitor's backlight is written while HDR is on (off: its slider is
    /// left out then, as most monitors ignore it in HDR)
    void SetBacklightInHdr(bool on);
    /// Start, change or stop asking the monitors whether they are on. Starting or stopping
    /// starts the judgement afresh: until it has been made again, every display counts as on,
    /// or, with `none_on` (NoDisplayOn said so), none does, until a look finds one on.
    void SetWatch(Watch watch, bool none_on = false);
    /// Whether any display counts as on (with Watch::Off, always "some display is on")
    Presence GetPresence() const;

    /// Get current state of all displays
    std::vector<DisplayState> GetState() const;
    /// Whether display detection finished at least once
    bool IsReady() const;

private:
    HWND notify_wnd;
    UINT notify_msg;
    bool remember;

    struct Worker;
    std::unique_ptr<Worker> worker;

    mutable std::mutex mutex;
    std::condition_variable cond;
    bool quit = false;
    bool want_redetect = true;
    bool want_refresh = true;
    std::map<std::pair<std::wstring, Kind>, int> pending; // (key, kind) -> percent
    std::map<Kind, int> pending_all;
    /// Taken by the worker for the round under way and not yet written: until each is written
    /// (or fails), a state published mid-round shows it, not the display's level from before
    std::map<std::pair<std::wstring, Kind>, int> in_flight;
    std::vector<DisplayState> state;
    bool ready = false;
    bool backlight_in_hdr = false;
    Watch watch = Watch::Off;
    unsigned watch_epoch = 0; ///< counts the SetWatch changes; a judgement made before one is dropped
    bool start_none_on = false; ///< the watch started with no display on (SetWatch)
    Presence presence;

    std::thread thread;

    void ThreadFunc();
    void PublishState(std::vector<DisplayState> new_state);
};

/// The monitors Windows lists now (their device paths), read without asking any of them
/// anything: a USB change that leaves it the same needs no new detection
std::wstring MonitorList();

/// Whether Windows' list of displays alone says no display is on: every display it lists is
/// virtual or has no monitor behind it (a list with none, or one it could not give in full, says
/// nothing). Read without asking any monitor anything, so it can be known before the first
/// look; `why` names the displays, as the looks' judgement does.
bool NoDisplayOn(std::wstring& why);

} // namespace brightness

#endif // BRIGHTNESS_HPP_
