// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "memory-temps.h"
#include "MemorySensors.h"

namespace sensors {

namespace {

/// The sensors jc42.c knows: maker, device id, the bits of it that count
struct Jc42Part
{
    uint16_t maker, id, mask;
};
constexpr Jc42Part kJc42[] = {
    { 0x11d4, 0x0801, 0xffff }, { 0x001f, 0x8201, 0xffff }, { 0x1114, 0x2200, 0xff00 }, { 0x1c68, 0x2200, 0xff00 },
    { 0x132d, 0x3300, 0xff00 }, { 0x00b3, 0x2200, 0xff00 }, { 0x00b3, 0x2900, 0xff00 }, { 0x00b3, 0x3000, 0xff00 },
    { 0x004d, 0x3e00, 0xffff }, { 0x0054, 0x0200, 0xfffc }, { 0x0054, 0x0400, 0xfffc }, { 0x0054, 0x2000, 0xfffc },
    { 0x0054, 0x2100, 0xfffc }, { 0x0054, 0x2200, 0xff00 }, { 0x0054, 0x0000, 0xfffe }, { 0x1131, 0xa200, 0xfffc },
    { 0x1131, 0xa100, 0xfffc }, { 0x1b09, 0x0800, 0xffe0 }, { 0x1b09, 0x0a00, 0xfff0 }, { 0x1b09, 0x2200, 0xff00 },
    { 0x1c85, 0x2200, 0xff00 }, { 0x104a, 0x0101, 0xffff }, { 0x104a, 0x0000, 0xfffe }, { 0x104a, 0x0300, 0xffff },
    { 0x104a, 0x0200, 0xffff }, { 0x104a, 0x2200, 0xff00 },
};

/// A register of a JC-42.4 sensor: sent high byte first, so the halves arrive swapped
bool Jc42Word(Smbus& bus, unsigned address, unsigned reg, unsigned& value)
{
    unsigned v = 0;
    if (!bus.ReadWord(address, reg, v))
        return false;
    value = (v >> 8 & 0xFF) | (v & 0xFF) << 8;
    return true;
}

bool IsJc42(Smbus& bus, unsigned address)
{
    unsigned capabilities = 0, config = 0, maker = 0, id = 0;
    if (!Jc42Word(bus, address, 0x00, capabilities) || !Jc42Word(bus, address, 0x01, config) || !Jc42Word(bus, address, 0x06, maker)
        || !Jc42Word(bus, address, 0x07, id))
        return false;
    if ((capabilities & 0xff00) || (config & 0xf820)) // bits that are always zero
        return false;
    // DDR4's own kind (TSE2004) must have these capabilities
    if ((id & 0xff00) == 0x2200 && (capabilities & 0x0062) != 0x0062)
        return false;
    for (const Jc42Part& p : kJc42)
        if (maker == p.maker && (id & p.mask) == p.id)
            return true;
    return false;
}

int16_t Believable(int tenths)
{
    return tenths < memsensors::min_tenths || tenths > memsensors::max_tenths ? memsensors::no_reading : int16_t(tenths);
}

} // namespace

std::vector<MemoryModule> FindModules(Smbus& bus)
{
    std::vector<MemoryModule> found;
    for (unsigned n = 0; n < memsensors::max_modules; n++) {
        const unsigned address = 0x50 + n;
        unsigned first = 0, second = 0, sensor = 0;
        if (!bus.ReadByte(address, 0x00, first) || !bus.ReadByte(address, 0x01, second))
            continue;
        if (first == 0x51 && second == 0x18) { // SPD5118's device type
            found.push_back({ uint8_t(address) });
            continue;
        }
        // DDR4's SPD: byte 2 is the memory's kind (0x0C: DDR4), byte 14 bit 7 its thermal sensor
        if (bus.ReadByte(address, 0x02, second) && second == 0x0C && bus.ReadByte(address, 0x0E, sensor) && (sensor & 0x80)
            && IsJc42(bus, 0x18 + n))
            found.push_back({ uint8_t(address), uint8_t(0x18 + n) });
    }
    return found;
}

int16_t ReadModule(Smbus& bus, const MemoryModule& module)
{
    if (module.jc42) {
        unsigned raw = 0;
        if (!Jc42Word(bus, module.jc42, 0x05, raw))
            return memsensors::no_reading;
        int t = int(raw & 0x1FFF); // 13-bit two's complement, sixteenths of a degree; the bits above are alarms
        if (t & 0x1000)
            t -= 0x2000;
        return Believable(t >= 0 ? (t * 10 + 8) / 16 : -((-t * 10 + 8) / 16));
    }
    unsigned lo = 0, hi = 0;
    if (!bus.ReadByte(module.address, 0x31, lo) || !bus.ReadByte(module.address, 0x32, hi))
        return memsensors::no_reading;
    int raw = int(((hi & 0x1F) << 8 | lo) >> 2); // 11-bit two's complement, quarter degrees
    if (raw & 0x400)
        raw -= 0x800;
    return Believable(raw >= 0 ? (raw * 10 + 2) / 4 : -((-raw * 10 + 2) / 4));
}

} // namespace sensors
