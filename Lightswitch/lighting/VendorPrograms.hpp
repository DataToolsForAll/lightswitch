// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The vendor lighting programs Lightswitch knows, how each is recognised (its programs' file
 * names and its Windows services' names, compared whole, without case), and the command line
 * that stops the ones "Close them" closes. Pure code: it is handed what runs and touches nothing,
 * so the unit tests check it as it is. */
#ifndef LIGHTING_VENDORPROGRAMS_HPP_
#define LIGHTING_VENDORPROGRAMS_HPP_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vendor_programs {

/// One of a program's Windows services
struct Service
{
    const wchar_t* name;    ///< its short name, as Windows knows it ("LConnectService")
    const wchar_t* display; ///< the name Windows' Services list shows
    const wchar_t* image;   ///< its program file, ended by force when the service does not stop (null: none known)
};

struct Program
{
    const wchar_t* name;   ///< "Corsair iCUE"
    const wchar_t* holds;  ///< "Corsair devices, and Corsair memory and coolers"
    /// What to do about it while it runs with a window. One that "Close them" closes has none:
    /// the button is what to do.
    const wchar_t* advice;
    std::vector<const wchar_t*> windows;   ///< its programs the user runs, by file name
    /// Its services in the order they are stopped: one that starts the others again when they
    /// stop (a watcher) comes before them
    std::vector<Service> services;
    const wchar_t* part_of_name;           ///< no exact file name known: a part of one (null: none)
    std::vector<const wchar_t*> brands;    ///< lower case words in the names of devices it may hold
    bool board_suite;      ///< also holds motherboard, memory and header lighting
    bool everything;       ///< holds any RGB device it supports
    /// "Close them" closes it. Only programs that do nothing but lighting: one that also keeps
    /// button assignments, fan curves or profiles is left to the user, with its advice.
    bool closable;
    const wchar_t* also;   ///< what stops working while it is closed, one sentence (null: nothing else)
};

/// Every program, in a fixed order (a match names its program by its place here)
const std::vector<Program>& Table();

/// A process that runs, as the process list has it
struct Process
{
    std::wstring exe;      ///< file name ("L-Connect 3.exe")
    uint32_t pid = 0;
    bool own_session = true; ///< in the signed-in user's session (a program with a window can be)
};

enum class Kind
{
    Window,   ///< a program the user runs (it may sit in the notification area)
    Service,  ///< a Windows service: no window, Windows starts it
};

struct Found
{
    Kind kind = Kind::Window;
    size_t index = 0;      ///< which of the program's windows or services (SIZE_MAX: found by part of its name)
    std::wstring name;     ///< the table's spelling (a window's file name, a service's display name), or the file name found
    uint32_t pid = 0;      ///< a window's process
};

struct Match
{
    size_t program = 0;    ///< place in Table()
    std::vector<Found> found;
    bool HasWindow() const;
};

/// The programs among what runs: `processes` from the process list, `services` the short names
/// of the services that run. Only whole names count (case aside), and only a program in the
/// user's own session counts as one with a window.
std::vector<Match> Find(const std::vector<Process>& processes, const std::vector<std::wstring>& services);

/// A window or a service of a program in Table(), by place
struct Ref
{
    size_t program = 0;
    size_t index = 0;
};

/// A name that may go on a command line: letters, digits, spaces, '-', '.' and '_' only
bool Plain(const wchar_t* text);

/**
 * The arguments for `<system_dir>\cmd.exe` that, run with administrator rights, close
 * `windows` (asked first, ended after 5 s) and stop `services` (each program's in its table
 * order, a watcher first), then end by force the program file of a service that did not stop.
 * Every tool by its full path in `system_dir`; every name from Table(). Nothing is disabled or
 * reconfigured. Empty when there is nothing to do, or a reference or the folder is not usable.
 */
std::wstring StopCommand(const std::wstring& system_dir, const std::vector<Ref>& windows, const std::vector<Ref>& services);

} // namespace vendor_programs

#endif // LIGHTING_VENDORPROGRAMS_HPP_
