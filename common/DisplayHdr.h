// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// HDR on the displays Windows is driving right now: read it, switch it, and read or write the
// "SDR content brightness" (SDR white level) that applies while HDR is on. Everything goes
// through the DisplayConfig API; nothing here keeps state between calls.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hdrctl {

/**
 * What a display (or the PC as a whole) can do and is doing. The values are ordered: the
 * state of the PC is the greatest state of its displays, so one display in HDR makes it On
 * and one HDR-capable display makes it at least Off.
 */
enum class State : std::uint8_t
{
    Unavailable, ///< no HDR (an SDR panel, or one in Auto Color Management)
    Off,
    On,
};

/// One output of one graphics adapter, stable while the display stays connected
struct OutputRef
{
    std::uint32_t adapter_low = 0;
    std::int32_t adapter_high = 0;
    std::uint32_t target_id = 0;

    bool operator==(const OutputRef&) const = default;
};

/// An active display as the brightness and lighting code see it
struct Screen
{
    std::wstring name;                ///< from the EDID; "Display 2" or "Built-in display" without one
    State state = State::Unavailable;
    OutputRef id;
    bool internal = false;            ///< a laptop's own panel (or another embedded one)
    /// A display that is no screen at all: its driver or its adapter says so (see ListScreens
    /// for what counts)
    bool virtual_display = false;
    /// The connection as the driver reports it (a DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY value)
    std::uint32_t output_technology = 0;
    std::wstring gdi_device_name;    ///< "\\.\DISPLAY1": what HMONITOR-based APIs call it
    /// The monitor's device interface (for SetupAPI and WMI); empty when Windows has no monitor
    /// device for this display
    std::wstring monitor_device_path;
    /// The graphics adapter's device interface ("\\?\PCI#VEN_10DE&..."); empty when Windows
    /// did not give it
    std::wstring adapter_device_path;
};

/// The state of the PC: the greatest state of any active display
State SystemState();

/// What a switch did on one display, for a log or a message
struct SwitchStep
{
    std::wstring name;                 ///< as ListScreens names it
    OutputRef id;                      ///< as ListScreens gives it (two displays can share a name)
    State before = State::Unavailable;
    State after = State::Unavailable;  ///< as the display reports it afterwards
    bool sent = false;                 ///< a request went to Windows (the display was not there already)
    /// Windows took one of the requests. The display may still report the old state for a moment
    /// afterwards, so this, not `after`, says whether the switch did anything.
    bool taken = false;
    long error = 0;                    ///< Windows' answer when it refused the request (0 when it took it)
    /// Windows 11 24H2 and later: the answer to the older "advanced color" request, tried after
    /// the HDR request was refused (0 when it was not tried or was taken)
    long colour_error = 0;
};

/**
 * Turns HDR on or off on every display that has it, leaving the ones already in that state
 * alone. Returns the resulting state of the PC as the displays now report it, or nothing when
 * not one display could be switched. `steps` (if given) gets a line for each active display.
 */
std::optional<State> SwitchAll(bool on, std::vector<SwitchStep>* steps = nullptr);

/// The active displays, with names and states, in DisplayConfig's order. `complete` (if given)
/// is false when Windows could not be asked, or did not name every display it listed: then an
/// empty or short list says nothing about what is connected.
std::vector<Screen> ListScreens(bool* complete = nullptr);

/// Whether an output has no physical screen behind it (ListScreens' `virtual_display`), for one that
/// is connected but not part of the desktop too. `technology`: its DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY.
bool IsVirtualOutput(const OutputRef& output, std::uint32_t technology);

/// The span of Windows' "SDR content brightness" slider, in nits
inline constexpr float kSdrWhiteMinNits = 80.f;
inline constexpr float kSdrWhiteMaxNits = 480.f;

/// The SDR white level of one display, in nits (clamped to the slider's span when written)
std::optional<float> ReadSdrWhite(const OutputRef& output);
bool WriteSdrWhite(const OutputRef& output, float nits);

} // namespace hdrctl
