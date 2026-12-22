// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The memory modules' temperature sensors on the SMBus, reading only:
 *   - DDR5: the SPD5118 hub every module has, at 0x50..0x57 (JEDEC JESD300-5; Linux's spd5118.c,
 *     GPL-2.0-or-later, for the register numbers);
 *   - DDR4: the JC-42.4 sensor some modules have, at 0x18..0x1F, the module's own number. It is
 *     looked for only where the module's own data (its SPD, at 0x50 plus that number) says it is
 *     DDR4 with a thermal sensor, and counted only when its identification matches a known part
 *     (register numbers, checks and parts from Linux's jc42.c, GPL-2.0-or-later; written from those facts).
 * Nothing is ever written, not even the page select of DDR4's SPD: when another program left it on
 * the second page, the module isn't recognized, and is looked for again a minute later. */
#pragma once

#include "ports.h"

#include <cstdint>
#include <vector>

namespace sensors {

struct MemoryModule
{
    uint8_t address;     ///< 0x50..0x57: the module's place
    uint8_t jc42 = 0;    ///< 0x18..0x1F: its JC-42.4 sensor; 0 for DDR5, whose sensor is at `address`
};

/// The modules with a sensor (at most eight), holding the bus
std::vector<MemoryModule> FindModules(Smbus& bus);

/// A module's temperature in tenths of a degree, or memsensors::no_reading; holding the bus
int16_t ReadModule(Smbus& bus, const MemoryModule& module);

} // namespace sensors
