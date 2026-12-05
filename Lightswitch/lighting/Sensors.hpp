// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_SENSORS_HPP_
#define LIGHTING_SENSORS_HPP_

#include <memory>

namespace sensors {

/**
 * Readings from whichever monitoring program is running: LibreHardwareMonitor or Open
 * Hardware Monitor (their WMI providers). Windows itself has no CPU temperature and no mainboard
 * fan readings to offer; this program's own source for them is the sensor helper (on boards with
 * an ITE sensor chip), so these are the last fallback, after the helper, the graphics driver's
 * library and Afterburner. Cheap to call: the sources are polled at most once a second.
 */
class External
{
public:
    External();
    ~External();
    External(const External&) = delete;
    External& operator=(const External&) = delete;

    /// Degrees C, -1 when no program has it
    int CpuTemperature();
    int GpuTemperature();
    /// Turns a minute, -1 when no program has it
    int CpuFanRpm();
    int GpuFanRpm();
    /// Fan control values in percent of full speed, -1 when no program has them: the CPU fan
    /// header's and the CPU's second header's (CPU_OPT, an AIO pump's) on the mainboard's sensor
    /// chip, and the highest of the graphics card's
    int CpuFanPercent();
    int CpuPumpPercent();
    int GpuFanPercent();
    /// Which program the readings come from ("" when none)
    const wchar_t* Source();
    /// Lets go of the WMI connection. The thread that made it calls this before it leaves COM, so
    /// the connection never outlives the thread's apartment; a later reading would connect anew.
    void Close();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace sensors

#endif // LIGHTING_SENSORS_HPP_
