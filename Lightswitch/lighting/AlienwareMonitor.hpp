// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_ALIENWAREMONITOR_HPP_
#define LIGHTING_ALIENWAREMONITOR_HPP_

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace alienware {

/// LEDs on the back of the monitor
enum Led
{
    Logo,
    Number,
    PowerButton,
    LedCount
};

struct MonitorInfo
{
    std::string id;      ///< HID device path
    std::wstring name;   ///< Product string, eg "AW3225QF"
    uint16_t pid = 0;
    bool supported = true; ///< false: listed so the user sees it, never opened for writing
    bool needs_key = false; ///< AW2725QF without Alienware Command Center's key file (see AlienwareKey.hpp)
    std::wstring key_problem; ///< why a key file found wasn't used
};

/**
 * Alienware monitor lighting over USB HID (vendor 187C, usage page FFDA), same protocol as
 * OpenRGB's AW3225QF driver. Needs the monitor's USB upstream cable connected to the PC.
 * Writes happen on a worker thread: the monitor wants ~50 ms between commands.
 */
class Monitors
{
public:
    Monitors();
    ~Monitors();
    Monitors(const Monitors&) = delete;
    Monitors& operator=(const Monitors&) = delete;

    std::vector<MonitorInfo> Get() const;
    /// Colors as 0xRRGGBB per LED; only changes are sent
    void SetColors(const std::string& id, const std::array<uint32_t, LedCount>& colors);
    /// Stop sending to a monitor (switched off); it keeps the colour it shows
    void Clear(const std::string& id);
    /// Look for monitors again (eg after USB changes)
    void Rescan();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace alienware

#endif // LIGHTING_ALIENWAREMONITOR_HPP_
