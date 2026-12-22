// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The vendor lighting programs Lightswitch knows, how each is recognised (its programs' file
 * names and its Windows services' names, compared whole, without case), the folder the ones
 * "Close them" closes are installed in, the command line that stops them, and the one that
 * restarts OpenRGB's service. Pure code: it is
 * handed what runs and touches nothing, so the unit tests check it as it is. */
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
    /// The folder its file is in, under the program's home_base (null: the program's own, `home`)
    const wchar_t* home = nullptr;
    /// It counts only while one of the program's windows runs: left behind on its own it holds no
    /// device as far as is known, and the user has closed the program already
    bool with_window = false;
};

/// The folder a program is installed in, under one of Windows' known folders
enum class Home
{
    None,          ///< not known (a program "Close them" does not close)
    ProgramFiles,  ///< under Program Files, which only an administrator can write to
    LocalAppData,  ///< under the user's own AppData\Local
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
    /// "Close them" closes it: a program that keeps the devices to itself while it runs and
    /// gives them up only when it is closed. What else stops while it is closed is said in
    /// `also`. A program the user keeps open for button assignments or profiles is left to the
    /// user, with its advice.
    bool closable;
    const wchar_t* also;   ///< what else stops while it is closed, one sentence (null: nothing else)
    /// Where a closable program's files are: only a process or service whose file is in that
    /// folder (or one below it) is closed, not one that merely has the same file name
    Home home_base;
    const wchar_t* home;   ///< the folder under home_base ("Lian-Li\L-Connect 3")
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

/// Whether `path` (a program file's full path, quoted or not) is in `folder` or a folder below
/// it, case aside. A path that climbs with ".." is not.
bool InFolder(std::wstring path, const std::wstring& folder);

/// A window or a service of a program in Table(), by place, and the process it runs as
struct Ref
{
    size_t program = 0;
    size_t index = 0;
    uint32_t pid = 0;      ///< the process found (a service's: 0 when it has none)
};

/// A name that may go on a command line: letters, digits, spaces, '-', '.' and '_' only
bool Plain(const wchar_t* text);

/**
 * The arguments for `<system_dir>\cmd.exe` that, run with administrator rights, close
 * `windows` (asked first, ended after 5 s) and stop `services` (each program's in its table
 * order, a watcher first), then end by force the process of a service that is still running.
 * Every tool by its full path in `system_dir`; every name from Table(). A process is named by
 * its id, and only ended while that id is still the table's file in the expected session
 * (`session` for windows, 0 for services): nothing else with the same file name is touched.
 * Nothing is disabled or reconfigured. Empty when there is nothing to do, or a reference, a
 * process id or the folder is not usable.
 */
std::wstring StopCommand(const std::wstring& system_dir, const std::vector<Ref>& windows, const std::vector<Ref>& services,
                         uint32_t session);

/**
 * The arguments for `<system_dir>\cmd.exe` that, run with administrator rights, restart the
 * service `service`: stop it, after 3 s end its process by force if it still runs (a hung
 * service ignores the stop), and start it 2 s later. Only the process that holds the service at
 * that moment is ended, with the processes it started (a service run through a wrapper program
 * has the program as the wrapper's child). Never by file name. Empty when the name or the folder
 * is not usable.
 */
std::wstring RestartCommand(const std::wstring& system_dir, const wchar_t* service);

} // namespace vendor_programs

#endif // LIGHTING_VENDORPROGRAMS_HPP_
