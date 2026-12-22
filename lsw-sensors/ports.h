// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The three ways the sensor helper reaches the mainboard, as interfaces: the SMBus, the ports of the
 * Super I/O chip and the CPU's own sensor. Everything that decides what is read or written works on
 * these, so the unit tests and the fan control's proof run the same code against simulated chips.
 * The real ones are in pawnio.cpp, which only the helper links.
 *
 * A bus is shared with other monitoring programs through a mutex: Take before anything, Give after. */
#pragma once

#include <cstdint>

namespace sensors {

/// A bus with its shared mutex
struct SharedBus
{
    virtual ~SharedBus() = default;
    virtual bool Take(uint32_t ms) = 0;
    virtual void Give() = 0;
};

/// The bus held for as long as this is in scope
class Hold
{
public:
    Hold(SharedBus& b, uint32_t ms) : bus(b), held(b.Take(ms)) { }
    ~Hold()
    {
        if (held)
            bus.Give();
    }
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;
    explicit operator bool() const { return held; }

private:
    SharedBus& bus;
    bool held;
};

/// The SMBus the memory modules sit on. Reading is all it can do.
struct Smbus : SharedBus
{
    virtual bool ReadByte(unsigned address, unsigned reg, unsigned& value) = 0;
    /// Two bytes, the first one the device sends in the low half
    virtual bool ReadWord(unsigned address, unsigned reg, unsigned& value) = 0;
};

/// The Super I/O chip: its configuration ports (slot 0: 0x2E/0x2F, slot 1: 0x4E/0x4F) and, once
/// FindBars has seen where they are, the ports of its monitoring part
struct Lpc : SharedBus
{
    virtual bool SelectSlot(unsigned slot) = 0;
    virtual bool FindBars() = 0;
    virtual bool ConfigIn(unsigned reg, unsigned& value) = 0;
    virtual bool ConfigInWord(unsigned reg, unsigned& value) = 0;
    virtual bool ConfigOut(unsigned reg, unsigned value) = 0;
    virtual bool PortIn(unsigned port, unsigned& value) = 0;
    virtual bool PortOut(unsigned port, unsigned value) = 0;
    /// About 1 ms, without giving up the processor
    virtual void Pause() = 0;
};

/// The CPU's own temperature, where a module for it is present
struct CpuSensor
{
    virtual ~CpuSensor() = default;
    /// Whole degrees, or -1
    virtual int Read() = 0;
};

} // namespace sensors
