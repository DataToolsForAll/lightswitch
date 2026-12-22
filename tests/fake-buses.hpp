// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* A mainboard in memory: the SMBus with its modules, and the Super I/O chip's ports, behaving as
 * the sources named in lsw-sensors/superio.cpp and memory-temps.cpp describe the real ones. They
 * count everything that must not happen: an access without the bus's mutex, and a write to a
 * register that isn't one of those finding or reading a chip takes. All values are made up. */
#pragma once

#include "../lsw-sensors/ports.h"

#include <cstdint>
#include <map>

namespace fakes {

struct Smbus : sensors::Smbus
{
    std::map<unsigned, std::map<unsigned, unsigned>> bytes; ///< address, register
    std::map<unsigned, std::map<unsigned, unsigned>> words; ///< ...as the bus carries them, low byte first
    bool held = false, busy = false;
    int misuse = 0;
    std::map<unsigned, int> asked;

    bool Take(uint32_t) override { return !busy && (held = true); }
    void Give() override { held = false; }
    bool ReadByte(unsigned address, unsigned reg, unsigned& value) override { return Read(bytes, address, reg, value); }
    bool ReadWord(unsigned address, unsigned reg, unsigned& value) override { return Read(words, address, reg, value); }

private:
    bool Read(std::map<unsigned, std::map<unsigned, unsigned>>& from, unsigned address, unsigned reg, unsigned& value)
    {
        misuse += !held;
        asked[address]++;
        auto device = from.find(address);
        if (device == from.end())
            return false;
        value = device->second.count(reg) ? device->second[reg] : 0;
        return true;
    }
};

struct Lpc : sensors::Lpc
{
    enum class Kind { None, Ite, Nct6775, Nct6683 };
    Kind kind = Kind::None;
    unsigned at = 0;                    ///< the slot the chip answers in
    unsigned id = 0, base = 0x290;
    unsigned base_low_bits = 0;         ///< what the firmware left in the base's low three bits
    unsigned device = 0x07;             ///< the logical device selected when nobody is looking
    std::map<unsigned, unsigned> regs;  ///< the monitoring part's registers (Nuvoton: bank or page in the high byte)
    unsigned lock = 0;                  ///< Nuvoton's configuration register 0x28
    bool enabled = true, echo = true;

    bool held = false, busy = false, bars = false;
    int misuse = 0, burst_writes = 0;
    unsigned slot = 0, index = 0, bank = 0x03, page = 0xFF, config_index = 0;
    bool config_mode = false;
    int key = 0;

    bool Take(uint32_t) override { return !busy && (held = true); }
    void Give() override
    {
        // Left as found: the bus is never let go in configuration mode
        misuse += config_mode;
        held = false;
    }
    void Pause() override { }
    bool SelectSlot(unsigned s) override
    {
        slot = s;
        return s < 2;
    }
    bool FindBars() override { return bars = Here(); }
    bool ConfigIn(unsigned reg, unsigned& value) override
    {
        misuse += !held;
        value = Here() ? Config(reg) : 0xFF;
        return true;
    }
    bool ConfigInWord(unsigned reg, unsigned& value) override
    {
        unsigned hi = 0, lo = 0;
        ConfigIn(reg, hi);
        ConfigIn(reg + 1, lo);
        value = hi << 8 | lo;
        return true;
    }
    bool ConfigOut(unsigned reg, unsigned value) override
    {
        misuse += !held;
        if (!Here())
            return true;
        if (reg == 0x07)
            device = value;
        else if (reg == 0x28 && kind == Kind::Nct6775)
            lock = value;
        else
            misuse++;
        return true;
    }
    bool PortOut(unsigned port, unsigned value) override
    {
        misuse += !held;
        if (port == 0x2E || port == 0x4E) {
            if ((port == 0x4E) == (at == 1) && kind != Kind::None)
                Key(value);
            return true;
        }
        if (port == 0x2F || port == 0x4F) {
            if (config_mode && kind == Kind::Ite && config_index == 0x02 && value == 0x02)
                config_mode = false;
            return true;
        }
        if (!bars || port < base || port > base + 7)
            return false; // the module lets nothing else through
        if (Shut())
            return true;
        if (kind == Kind::Nct6683) {
            if (port == base + 4)
                page = value;
            else if (port == base + 5)
                index = value;
            else
                misuse++;
        } else if (port == base + 5) {
            index = value;
        } else if (port == base + 6 && kind == Kind::Nct6775 && index == 0x4E) {
            bank = value;
        } else {
            misuse++; // a write to a register that holds a setting
        }
        return true;
    }
    bool PortIn(unsigned port, unsigned& value) override
    {
        misuse += !held;
        if (!bars || port < base || port > base + 7)
            return false;
        value = 0xFF;
        if (Shut())
            return true;
        if (port == base + 5)
            value = echo ? index : 0;
        else if (port == base + 6 && kind == Kind::Nct6775 && index == 0x4E)
            value = bank;
        else if (port == base + 6)
            value = Reg(kind == Kind::Nct6775 ? bank << 8 | index : kind == Kind::Nct6683 ? page << 8 | index : index);
        return true;
    }

private:
    bool Here() const { return config_mode && slot == at; }
    bool Shut() const { return kind == Kind::Nct6775 && (lock & 0x10); }
    unsigned Reg(unsigned r) const
    {
        auto it = regs.find(r);
        return it == regs.end() ? 0 : it->second;
    }
    unsigned Config(unsigned reg) const
    {
        const bool monitor = device == (kind == Kind::Ite ? 0x04u : 0x0Bu);
        switch (reg) {
        case 0x07: return device;
        case 0x20: return id >> 8;
        case 0x21: return id & 0xFF;
        case 0x28: return lock;
        case 0x30: return monitor && enabled;
        case 0x60: return monitor ? base >> 8 : 0;
        case 0x61: return monitor ? (base & 0xFF) | base_low_bits : 0;
        }
        return 0;
    }
    /// The bytes that open configuration mode: ITE's 87 01 55 55, Nuvoton's 87 twice (left with AA)
    void Key(unsigned value)
    {
        static constexpr unsigned ite[] = { 0x87, 0x01, 0x55, 0x55 };
        config_index = value;
        if (config_mode) {
            if (kind != Kind::Ite && value == 0xAA)
                config_mode = false;
            return;
        }
        if (kind == Kind::Ite) {
            key = value == ite[key] ? key + 1 : value == ite[0];
            if (key == 4) {
                config_mode = true;
                key = 0;
            }
        } else {
            key = value == 0x87 ? key + 1 : 0;
            if (key == 2) {
                config_mode = true;
                key = 0;
            }
        }
    }
};

} // namespace fakes
