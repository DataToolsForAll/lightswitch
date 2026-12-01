// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef SHELLRUN_HPP_
#define SHELLRUN_HPP_

#include <cstdint>
#include <string>

/**
 * Starting other programs and opening documents. This program never runs with administrator
 * rights, so it opens things the ordinary way, as the signed-in user. Two exceptions:
 *  - started elevated by someone ("Run as administrator"), it starts itself again through the
 *    desktop shell (Explorer, which runs as the plain user) and leaves: RestartThroughDesktop;
 *  - the two fixed jobs that need rights (the memory sensor helper's install/uninstall, an
 *    OpenRGB service restart) go through a UAC prompt for a program given by its full path,
 *    with fixed arguments: RunElevated.
 */
namespace shell_run {

/// Opens a document, a folder, a URI (ms-settings:...) or a program as the signed-in user.
/// False when nothing was started.
bool OpenAsUser(const std::wstring& what, const std::wstring& args = {}, const std::wstring& dir = {});

/// Asks Explorer (the desktop shell, unelevated) to start a program. False when it couldn't
/// be asked (no Explorer, or Explorer refused).
bool RestartThroughDesktop(const std::wstring& exe, const std::wstring& args, const std::wstring& dir);

/// Runs a program by its full path through a UAC prompt. With `wait`, waits up to `wait_ms` for
/// it to finish and puts its exit code in `exit_code`. Returns whether it started (and, when
/// waited for, finished in time).
bool RunElevated(const std::wstring& exe, const std::wstring& params, const std::wstring& dir, bool wait, bool hidden,
                 uint32_t wait_ms = 30000, unsigned long* exit_code = nullptr);

} // namespace shell_run

#endif // SHELLRUN_HPP_
