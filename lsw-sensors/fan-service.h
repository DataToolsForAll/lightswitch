// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Fan control in the real world: the registry it keeps its settings and its note in, the Windows
 * service its guard is, and the helper's words for it. What it does and why it always gives the
 * fans back is in fan-process.h and fan-control.h.
 *
 * It is locked: without HKLM\SOFTWARE\Lightswitch\Fans, Unlocked = 1, which only "fans-unlock" from an
 * administrator's command prompt sets, nothing here writes to the chip and the tray doesn't mention it. */
#pragma once

#include "fan-process.h"

#include <functional>
#include <string>

namespace fans {

/// The helper's own Host. `program` is this program's checked path; without it no fan is ever taken, only
/// given back
std::unique_ptr<Host> RealHost(const std::wstring& program);

using Printer = std::function<void(const std::wstring&)>;

enum class Outcome
{
    Done,
    Locked,        ///< "fans-unlock" first
    SensorsOff,    ///< the sensor helper isn't switched on: it is the last layer that gives the fans back
    NothingToTake, ///< no fan of this PC can be taken
    ServiceFailed, ///< the service couldn't be made, started or removed
    NotGivenBack,  ///< the chip didn't answer: the fans may still be as Lightswitch set them
    NotSaved,      ///< the setting couldn't be written
};

/// fans-unlock: lets it be used, and prints which fans could be taken. Changes no fan.
Outcome Unlock(const Printer& print);
/// fans-lock: the board has its fans, the service and every setting are gone
Outcome Lock();
/// fans-board, fans-quieter, fans-cooler
Outcome Choose(Profile profile, const std::wstring& program);
/// fans-status: reads only, for anyone
void Status(const Printer& print);

/// While the helper's file is replaced or removed: the service goes, the choice stays
Outcome Suspend();
/// ...and comes back with the new file, when it was chosen
Outcome Resume(const std::wstring& program);

/// fans-service: the service's process, started by Windows only
int RunService(const std::wstring& program);

} // namespace fans
