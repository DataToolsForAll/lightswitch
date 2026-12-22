// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* A mainboard with an ITE IT8696E, in memory: its registers, its own automatic fan control, a CPU
 * that warms up under a changing load and cools with its fans, and fans that turn as fast as they are told.
 * The state is a plain struct, so it can live in memory several processes share and outlive any of
 * them, as a real chip does.
 *
 * The behavior is the one lsw-sensors/superio.cpp names its sources for: bit 7 of a control register
 * hands the fan to the chip's own curve; cleared, the duty register is what the fan gets. What that
 * register is while the curve runs the fan, the sources see differently, so the chip here can be either:
 * it shows what the chip does at the moment, or it holds the start of the curve (`duty_is_start`), and
 * then a value left in it spoils the board's own control. All numbers are made up. */
#pragma once

#include "../lsw-sensors/fan-control.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace sim {

struct Chip
{
    uint8_t reg[256];
    uint8_t original[256];
    uint32_t index;             ///< the monitoring part's index register: shared by everyone on the bus
    uint32_t config_index, key, config_mode, device;
    uint32_t duty_is_start;
    uint8_t out[6];             ///< what each fan really gets
    double celsius, rpm[6], load;
    double seconds;             ///< the chip's own clock
    double hottest;
    // Seen from the outside
    uint32_t wrong;             ///< writes that must never happen, counted
    uint32_t wrong_reg;
    uint32_t gone;              ///< the driver to it has vanished: every call fails
    uint32_t stuck_temperature, no_temperature, standing;
    uint32_t takes_always;      ///< a duty written while the board runs the fan is kept, which spoils its curve: the worst a chip could do
};

inline constexpr unsigned base = 0xA40;
inline constexpr uint8_t control[6] = { 0x15, 0x16, 0x17, 0x7F, 0xA7, 0xAF };
inline constexpr uint8_t duty[6] = { 0x63, 0x6B, 0x73, 0x7B, 0xA3, 0xAB };

/// As the firmware sets it up at every start
inline void PowerOn(Chip& c)
{
    c.config_mode = c.key = 0;
    memset(c.reg, 0, sizeof(c.reg));
    c.reg[0x00] = 0x13;
    c.reg[0x58] = 0x90;
    c.reg[0x0C] = 0x77;
    c.reg[0x13] = 0x77;
    // The CPU fan, three case fans and the pump follow the board's curves; the last is fixed in the firmware
    static constexpr uint8_t as_set[6] = { 0x82, 0x80, 0x81, 0x82, 0x83, 0x00 };
    for (int i = 0; i < 6; i++) {
        c.reg[control[i]] = as_set[i];
        for (int k = 0; k < 6; k++)
            c.reg[sensors::ite_curve[i] + k + (k >= 3 ? 1 : 0)] = uint8_t(0x20 + 7 * i + 3 * k); // (the duty is among them)
    }
    for (int i = 0; i < 6; i++)
        c.reg[duty[i]] = c.duty_is_start && i < 5 ? 0x30 : 0x80; // (a start slower than Lightswitch's floor)
    memcpy(c.original, c.reg, sizeof(c.reg));
}

inline void Reset(Chip& c, bool duty_is_start = false)
{
    memset(&c, 0, sizeof(c));
    c.duty_is_start = duty_is_start;
    c.celsius = 45;
    c.device = 0x07;
    PowerOn(c);
}

/// What the board's own control would do
inline uint8_t BoardDuty(double celsius) { return uint8_t(std::clamp(90.0 + (celsius - 45) * 5, 90.0, 255.0)); }

inline bool Automatic(const Chip& c, int fan) { return c.reg[control[fan]] & 0x80; }

/// Time passes for the chip, the fans and the CPU
inline void Pass(Chip& c, double seconds)
{
    seconds = std::clamp(seconds, 0.0, 20.0);
    c.seconds += seconds;
    double air = 0;
    for (int i = 0; i < 6; i++) {
        c.out[i] = !Automatic(c, i) ? c.reg[duty[i]]
            : c.duty_is_start      ? uint8_t(std::min(255, BoardDuty(c.celsius) - 0x30 + c.reg[duty[i]]))
                                   : BoardDuty(c.celsius);
        if (!c.duty_is_start)
            c.reg[duty[i]] = c.out[i];
        c.rpm[i] = i == int(c.standing) - 1 ? 0 : (i == 4 ? 11 : 6.5) * c.out[i] + 100;
        if (i < 4)
            air += c.out[i] / 255.0 / 4;
    }
    // Load comes and goes in steps; full load with fans at their slowest ends a little below the limit
    c.load = std::fmod(c.seconds, 90) < 45 ? 20 : 45 + 30 * std::fmod(c.seconds / 90, 1);
    const double goal = 25 + c.load / (0.55 + 1.1 * air);
    c.celsius += (goal - c.celsius) * (1 - std::exp(-seconds / 12));
    c.hottest = std::max(c.hottest, c.celsius);
}

inline uint8_t Read(const Chip& c, unsigned reg)
{
    static constexpr uint8_t low[6] = { 0x0D, 0x0E, 0x0F, 0x80, 0x82, 0x4C }, high[6] = { 0x18, 0x19, 0x1A, 0x81, 0x83, 0x4D };
    for (int i = 0; i < 6; i++) {
        const unsigned count = c.rpm[i] < 11 ? 0xFFFF : unsigned(675000 / c.rpm[i]);
        if (reg == low[i])
            return uint8_t(count);
        if (reg == high[i])
            return uint8_t(count >> 8);
    }
    if (reg == 0x2B)
        return c.no_temperature ? 0x80 : c.stuck_temperature ? 52 : uint8_t(std::lround(c.celsius));
    if (reg == 0x29 || reg == 0x2A)
        return 34;
    return c.reg[reg & 0xFF];
}

/// Every fan is run by the board, with exactly the registers the firmware gave it
inline bool IsOriginal(const Chip& c)
{
    for (unsigned r = 0; r < 256; r++) {
        bool live = false;
        for (uint8_t d : duty)
            live |= r == d && !c.duty_is_start; // (what the chip itself does at the moment)
        if (!live && c.reg[r] != c.original[r])
            return false;
    }
    return true;
}

/// The bus to it. Take, Give and the hooks are the caller's: in one process, or shared between many.
class Bus : public sensors::Lpc
{
public:
    explicit Bus(Chip& c) : chip(c) { }
    bool Take(uint32_t) override { return true; }
    void Give() override { }
    void Pause() override { }

    bool SelectSlot(unsigned s) override
    {
        slot = s;
        return Call([&] { return true; });
    }
    bool FindBars() override
    {
        return Call([&] { return bars = chip.config_mode && slot == 0; });
    }
    bool ConfigIn(unsigned reg, unsigned& value) override
    {
        return Call([&] {
            value = chip.config_mode && slot == 0 ? Config(reg) : 0xFF;
            return true;
        });
    }
    bool ConfigInWord(unsigned reg, unsigned& value) override
    {
        return Call([&] {
            value = chip.config_mode && slot == 0 ? Config(reg) << 8 | Config(reg + 1) : 0xFFFF;
            return true;
        });
    }
    bool ConfigOut(unsigned reg, unsigned value) override
    {
        return Call([&] {
            if (chip.config_mode && reg == 0x07)
                chip.device = value;
            else if (chip.config_mode)
                Wrong(reg);
            return true;
        });
    }
    bool PortOut(unsigned port, unsigned value) override
    {
        return Call([&] {
            static constexpr uint32_t keys[] = { 0x87, 0x01, 0x55, 0x55 };
            if (port == 0x2E) {
                chip.config_index = value;
                if (!chip.config_mode) {
                    chip.key = value == keys[chip.key & 3] ? chip.key + 1 : value == keys[0];
                    if (chip.key == 4)
                        chip.config_mode = 1, chip.key = 0;
                }
                return true;
            }
            if (port == 0x2F) {
                if (chip.config_mode && chip.config_index == 0x02 && value == 0x02)
                    chip.config_mode = 0;
                return true;
            }
            if (port == 0x4E || port == 0x4F)
                return true;
            if (!bars || (port != base + 5 && port != base + 6))
                return false;
            if (port == base + 5)
                chip.index = value;
            else
                Write(chip.index & 0xFF, uint8_t(value));
            return true;
        });
    }
    bool PortIn(unsigned port, unsigned& value) override
    {
        return Call([&] {
            if (!bars || (port != base + 5 && port != base + 6))
                return false;
            value = port == base + 5 ? chip.index : Read(chip, chip.index & 0xFF);
            return true;
        });
    }

    Chip& chip;

protected:
    /// Before every call: a test may end the process here, or let time pass
    virtual void Before() { }
    virtual void Lock() { }
    virtual void Unlock() { }
    virtual void After() { }

private:
    template <class F> bool Call(F&& f)
    {
        Before();
        Lock();
        const bool ok = !chip.gone && f();
        After();
        Unlock();
        return ok;
    }
    void Wrong(unsigned reg)
    {
        chip.wrong++;
        chip.wrong_reg = reg;
    }
    void Write(unsigned reg, uint8_t value)
    {
        for (int i = 0; i < 6; i++) {
            if (reg == control[i]) {
                if (i >= 4)
                    Wrong(reg); // the pump's, and the one the firmware fixed
                chip.reg[reg] = value;
                return;
            }
            if (reg == duty[i]) {
                if (i >= 4)
                    Wrong(reg);
                else if (value < 76 && value != chip.original[reg])
                    Wrong(reg); // slower than the floor
                if (Automatic(chip, i) && !chip.takes_always)
                    Wrong(reg); // nobody knows what that does
                else
                    chip.reg[reg] = value;
                return;
            }
        }
        Wrong(reg);
    }
    unsigned Config(unsigned reg) const
    {
        const bool monitor = chip.device == 0x04;
        switch (reg) {
        case 0x07: return chip.device;
        case 0x20: return 0x86;
        case 0x21: return 0x96;
        case 0x60: return monitor ? base >> 8 : 0;
        case 0x61: return monitor ? base & 0xFF : 0;
        }
        return 0;
    }
    unsigned slot = 0;
    bool bars = false;
};

inline constexpr wchar_t maker[] = L"GIGABYTE TECHNOLOGY CO., LTD.";
inline constexpr wchar_t product[] = L"X870E AORUS PRO ICE";

} // namespace sim
