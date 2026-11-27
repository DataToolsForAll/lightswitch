// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LIGHTING_LOG_HPP_
#define LIGHTING_LOG_HPP_

#include <cstdio>
#include <string>

/// Diagnostics log: %LOCALAPPDATA%\Lightswitch\Lightswitch.log
namespace hdrlog {
void Write(const char* format, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;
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
