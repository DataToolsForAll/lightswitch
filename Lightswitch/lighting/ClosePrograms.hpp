// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* "Close them": closes the vendor lighting programs in Lightswitch's way that it may close
 * (vendor_programs::Program::closable). Only a process in the user's own session whose file is
 * the table's, in the program's own install folder, is closed, and only a service whose
 * configured file is there. Their windows are asked to close, as the user, and ended when they
 * have not within 5 s; their Windows services, and a window that runs with administrator rights,
 * are stopped through one UAC prompt for Windows' own tools in System32, with a command line made
 * only of names from the compiled-in table and the ids of the processes found. Nothing is
 * uninstalled, disabled or reconfigured: Windows starts the services again when it restarts. */
#ifndef LIGHTING_CLOSEPROGRAMS_HPP_
#define LIGHTING_CLOSEPROGRAMS_HPP_

#include "VendorPrograms.hpp"

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace close_programs {

struct Item
{
    size_t program = 0;            ///< place in vendor_programs::Table()
    vendor_programs::Found found;
    bool needs_admin = false;      ///< a service, or a window that runs with administrator rights
};

/// What a press of "Close them" closes, as found just now
struct Plan
{
    std::vector<Item> items;
    /// The signed-in account is an administrator (Windows' prompt only asks for a yes); without,
    /// the prompt asks for an administrator's password
    bool admin_user = true;
    bool NeedsAdmin() const;
    /// The programs' names, each once ("Lian Li L-Connect and SignalRGB")
    std::wstring Programs() const;
};

/// Looks now (process list and services) for what "Close them" would close of `programs`
/// (places in vendor_programs::Table(); only closable ones count)
Plan Make(const std::set<size_t>& programs);

/// The confirmation's text: each thing to be closed on a line of its own, what else stops for
/// a program that does more than light, how each is closed, what needs administrator rights,
/// and when they come back
std::wstring ConfirmText(const Plan& plan);

/**
 * Closes what `plan` names (blocking: seconds, and as long as the UAC prompt is up). `wait(ms)`
 * waits that long and returns false when Lightswitch is quitting: a program asked to close is
 * then left as it is, not ended, and nothing asks for rights. Returns one line for the status:
 * what was closed, a refused prompt, a service that would not stop or came back.
 */
std::wstring Run(const Plan& plan, const std::function<bool(unsigned ms)>& wait);

} // namespace close_programs

#endif // LIGHTING_CLOSEPROGRAMS_HPP_
