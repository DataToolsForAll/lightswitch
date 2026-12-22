// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The real buses, through PawnIO (https://pawnio.eu) and its signed modules: each module lets through
 * only what it was made for, and this program only what ports.h has. The library and every module
 * are used only from places administrators alone can change (common/PathTrust.h).
 *
 * The modules, by namazso and others (LGPL-2.1-or-later, https://github.com/namazso/PawnIO.Modules),
 * whose published sources say how they are called: SmbusPIIX4 (AMD's SMBus), SmbusI801 (Intel's), LpcIO
 * (the Super I/O chip), and, where someone put them beside this program, AMDFamily17 and
 * IntelMSR (the CPU's own temperature). */
#pragma once

#include "ports.h"

#include <memory>
#include <string>

namespace sensors {

/// Why a bus couldn't be opened, in the order they are found out
enum class Opened
{
    Ok,
    NoPawnIO,      ///< not installed, or its folder isn't administrators-only
    PawnIORefused, ///< it wouldn't open
    NoModule,      ///< no module file in an administrators-only place
    ModuleRefused, ///< PawnIO refused to load it (for the SMBus: this PC has another chipset)
    NoMutex,       ///< the shared mutex couldn't be had: the bus is left alone
};

std::unique_ptr<Smbus> OpenSmbus(Opened& result);
std::unique_ptr<Lpc> OpenLpc(Opened& result);
/// The CPU's own sensor; null when no module for this CPU is there
std::unique_ptr<CpuSensor> OpenCpuSensor(bool amd);

/// The CPU is AMD's (else Intel's, or unknown)
bool IsAmdCpu();

/// One of the mainboard's names as Windows recorded them at start-up, upper-cased; empty when it
/// isn't there. From HKLM\HARDWARE, which only the system writes.
std::wstring BoardName(const wchar_t* value);

/// Program Files (64-bit), from the machine's own registry (not from the environment)
std::wstring ProgramFiles();

} // namespace sensors
