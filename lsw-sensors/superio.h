// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The mainboard's Super I/O chip: finding it, and reading its fan tachometers, fan controls and
 * temperature inputs. Which chips, and from where their facts come: superio.cpp.
 *
 * Nothing that controls anything is written here. Finding a chip writes what finding it takes (its
 * configuration key and exit, the logical device select, register indexes) and puts the device
 * select back; Nuvoton's chips also need their register bank selected for a reading, and it is put
 * back in the same burst. */
#pragma once

#include "MemorySensors.h"
#include "ports.h"

#include <cstdint>
#include <string>

namespace sensors {

/// An ITE chip this helper reads
struct ItePart
{
    uint16_t id;
    uint8_t fans;
    bool alt_regs;  ///< IT8625E: the sixth tachometer at 0x93/0x94 rather than 0x4C/0x4D, and the
                    ///< fan controls at 0x15, 0x16, 0x17, 0x1E, 0x1F, 0x92
    uint8_t controls;
    bool duty_regs; ///< 8-bit duty registers (0x63...); else the 7-bit value in the control register
    uint8_t temps;
    bool on_off;    ///< fan outputs 1-3 have an ON/OFF mode (register 0x13): Linux's FEAT_FANCTL_ONOFF
};

/// Which header and which input is what on this mainboard
struct Board
{
    bool known = false;             ///< the board is in the table
    uint8_t cpu_fan = 0;
    uint8_t pump = memsensors::no_index;
    uint8_t cpu_temp = memsensors::no_index;
    uint8_t case_fans = 0;          ///< one bit for each header that is a plain case fan with its own control
    bool controls_unpaired = false; ///< the controls belong to other headers than their numbers say
};

/// One full read. What isn't there is no_rpm, no_percent, no_temp, no_index
struct Readings
{
    uint8_t fans = 0;
    uint8_t cpu = memsensors::no_cpu_fan;
    uint8_t pump = memsensors::no_index;
    uint16_t rpm[memsensors::max_fans];
    uint8_t percent[memsensors::max_fans];
    uint8_t temps = 0;
    uint8_t cpu_temp = memsensors::no_index;
    int8_t temp[memsensors::max_temps];
    uint8_t temp_enable = 0, temp_ifsel = 0;

    Readings()
    {
        for (auto& r : rpm)
            r = memsensors::no_rpm;
        for (auto& p : percent)
            p = memsensors::no_percent;
        for (auto& t : temp)
            t = memsensors::no_temp;
    }
};

/// Puts the CPU's own reading among the inputs, for a mainboard whose CPU input isn't known (or
/// that has no chip this helper reads)
inline void AddCpu(Readings& r, int degrees)
{
    if (r.cpu_temp != memsensors::no_index || degrees < memsensors::min_temp || degrees > memsensors::max_temp)
        return;
    if (r.temps < memsensors::max_temps)
        r.temps++;
    r.cpu_temp = uint8_t(r.temps - 1);
    r.temp[r.cpu_temp] = int8_t(degrees);
}

class SuperIo
{
public:
    /**
     * Looks for the chip, holding the bus. `maker` and `product` are the mainboard's names in upper
     * case, `amd` whether the CPU is AMD's (it decides which of a Nuvoton chip's temperatures is
     * the CPU's own). Ok: Read may be called. NoChip, UnknownChip (`id` says which), NoController:
     * there is nothing to read here.
     */
    memsensors::FanStatus Detect(Lpc& bus, const std::wstring& maker, const std::wstring& product, bool amd);

    /// Reads everything, holding the bus. False: the chip didn't answer as itself this time
    bool Read(Lpc& bus, Readings& out) const;

    /// One register of an ITE chip's environment controller, with the check that it answered
    bool ControllerIn(Lpc& bus, unsigned reg, unsigned& value) const;

    uint16_t id = 0;               ///< the chip's id, 0 while none answered
    uint16_t port = 0;             ///< the base of its monitoring ports
    const ItePart* ite = nullptr;  ///< the chip is this one of ITE's
    Board board;

private:
    enum class Nuvoton : uint8_t { None, Nct6775, Nct6683 };
    struct Family;

    Nuvoton nuvoton = Nuvoton::None;
    const Family* family = nullptr;
    unsigned slot = 0;
    bool fan_off[6] = {};
    uint8_t temp_enable = 0, temp_ifsel = 0;
    bool amd_cpu = false, msi = false;
    /// Nuvoton: where each published temperature is read, and which register says what feeds it
    struct Input
    {
        uint16_t value = 0, source = 0;
        uint8_t want = 0;
    };
    Input inputs[memsensors::max_temps];
    uint8_t input_count = 0;
    bool cpu_input = false; ///< inputs[0] is the CPU's own

    bool DetectNuvoton(Lpc& bus, unsigned at, memsensors::FanStatus& status);
    bool SetUpNct6775(Lpc& bus);
    bool SetUpNct6683(Lpc& bus);
    bool OpenPorts(Lpc& bus, bool open) const;
    void ReadIte(Lpc& bus, Readings& out) const;
    uint8_t ItePercent(Lpc& bus, uint32_t i) const;
    bool ReadNct6775(Lpc& bus, Readings& out) const;
    bool ReadNct6683(Lpc& bus, Readings& out) const;
    bool EcIn(Lpc& bus, unsigned reg, unsigned& value) const;
    bool locked = false; ///< the firmware shuts the chip's monitoring ports: opened for each reading
};

/// The registers of an ITE chip's fan controls (superio.cpp says where they come from)
inline constexpr uint8_t ite_main_control = 0x13;
inline constexpr uint8_t ite_control[6] = { 0x15, 0x16, 0x17, 0x7F, 0xA7, 0xAF };
inline constexpr uint8_t ite_control_alt[6] = { 0x15, 0x16, 0x17, 0x1E, 0x1F, 0x92 };
inline constexpr uint8_t ite_duty[6] = { 0x63, 0x6B, 0x73, 0x7B, 0xA3, 0xAB };
/// The first register of each output's own automatic curve
inline constexpr uint8_t ite_curve[6] = { 0x60, 0x68, 0x70, 0x78, 0xA0, 0xA8 };
inline uint8_t IteControl(const ItePart& p, unsigned i) { return p.alt_regs ? ite_control_alt[i] : ite_control[i]; }

} // namespace sensors
