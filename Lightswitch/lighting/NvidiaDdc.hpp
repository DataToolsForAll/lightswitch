// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LIGHTING_NVIDIADDC_HPP_
#define LIGHTING_NVIDIADDC_HPP_

#include <cstdint>
#include <string>
#include <vector>

/**
 * Raw DDC/CI messages to a monitor over its DisplayPort/HDMI cable, through the NVIDIA
 * driver's I2C interface (nvapi64.dll, loaded at run time; nothing happens on other GPUs).
 * Windows itself only offers standard "set VCP" messages, but Alienware monitors take their
 * lighting commands as a vendor DDC/CI message (the same bytes their USB bridge forwards).
 */
namespace nvddc {

struct Display
{
    void* gpu = nullptr;    ///< NvPhysicalGpuHandle
    uint32_t output = 0;    ///< output id (display mask) on that GPU
    std::wstring name;      ///< monitor name from its EDID, eg "AW2725QF"
    std::string edid_id;    ///< PnP id and product code, eg "DEL4331"
    bool active = false;    ///< part of the desktop
};

/// False when there's no NVIDIA driver (or an old one)
bool Available();

/// Every monitor connected to an NVIDIA GPU (fresh each call: handles change when cables do)
std::vector<Display> List();

/// Send one DDC/CI message (the bytes after the 0x51 source address, checksum included).
/// Returns the NvAPI status: 0 = ok.
int Write(const Display& display, const uint8_t* data, size_t length);

/// Read a DDC/CI reply into data (NvAPI status: 0 = ok)
int Read(const Display& display, uint8_t* data, size_t length);

/// Readings of the first NVIDIA GPU, for the Universal Screen's stats page (-1 = unknown)
struct GpuStats
{
    std::wstring name;
    int utilization = -1;     ///< graphics engine load, percent
    int temperature = -1;     ///< GPU core, degrees C
    int memory_used_mb = -1;
    int memory_total_mb = -1;
    int core_mhz = -1;        ///< current graphics clock
    int memory_mhz = -1;      ///< current memory clock
    bool memory_is_data_rate = true; ///< memory_mhz is the effective rate (NVAPI), not the clock (AMD)
    int fan_rpm = -1;         ///< the fastest of the card's fans, turns a minute (0: standing still)
    int fan_percent = -1;     ///< the highest of the card's fan control values, percent of full speed
    /// Each fan controller the driver lists, in the card's order (NVIDIA: by cooler id, 1 first):
    /// its control value in percent and its turns a minute (-1: that speed not believable); one
    /// whose control value is not believable is left out. Empty when the driver lists none (AMD's library has one value for the card:
    /// then fan_percent alone). Several fans may share one controller: a card has as many
    /// entries as its driver lists, which can be fewer than its fans.
    std::vector<int> fan_percents, fan_rpms;
};
bool GetGpuStats(GpuStats& out);

} // namespace nvddc

#endif // LIGHTING_NVIDIADDC_HPP_
