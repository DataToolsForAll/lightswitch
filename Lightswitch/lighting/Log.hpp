// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_LOG_HPP_
#define LIGHTING_LOG_HPP_

#include <cstdarg>
#include <cstdio>
#include <string>

/**
 * Diagnostics log: %LOCALAPPDATA%\Lightswitch\Lightswitch.log, one file for every copy of the
 * program. The tray program's lines are written as they are, under a banner that says it
 * started; every other copy (a self-test, a render, a second start that hands over to the
 * running one) puts its process id at the start of each line, so its lines can't be taken for
 * the tray's. Only the tray starts the file over when it has grown too big.
 */
namespace hdrlog {
void Write(const char* format, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;
/// vsnprintf for log lines: wide strings (%ls) come out as UTF-8 whatever the process's
/// locale, so the scrubber reads names as they are. A line that still can't be formatted is
/// replaced by a note that says so; one too long is cut. Returns what the formatting returned.
int VFormat(char* buf, size_t size, const char* format, va_list args)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 3, 0)))
#endif
    ;
/// This copy is the tray program (it holds the single-instance lock): writes its banner, and
/// from now on its lines go without the process id
void BeginTray();
/// This copy is a run of another kind ("self-test"): writes a banner that says so
void BeginRun(const char* what);
std::wstring Path();
std::wstring Folder();

/**
 * Opens a file for writing in a folder the user owns, without following anything planted
 * there: no part of the path below `base` may
 * be a junction or symbolic link, and the file must not be a link or have other hard links.
 * The folder below `base` is created if need be. `truncate` empties the file, else writing
 * appends. Text mode, like fopen. nullptr when refused or on error.
 */
FILE* OpenUserFile(const std::wstring& base, const std::wstring& relative_path, bool truncate);
} // namespace hdrlog

#endif // LIGHTING_LOG_HPP_
