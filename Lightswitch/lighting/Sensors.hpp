// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LIGHTING_SENSORS_HPP_
#define LIGHTING_SENSORS_HPP_

#include <memory>

namespace sensors {

/**
 * Readings from whichever monitoring program is running: LibreHardwareMonitor or Open
 * Hardware Monitor (their WMI providers). Windows itself has no
 * CPU die temperature to offer, so these are the sources when neither NVAPI nor Afterburner
 * has a value; and no fan speeds at all: the CPU fan sits on the mainboard's sensor chip,
 * which only such a program reads. Cheap to call: the sources are polled at most once a second.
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
    /// Which program the readings come from ("" when none)
    const wchar_t* Source();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace sensors

#endif // LIGHTING_SENSORS_HPP_
