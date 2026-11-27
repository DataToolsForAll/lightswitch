// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// The one way every source file in this project pulls in the Windows SDK, so they all see the
// same target version and the same trimmed-down <windows.h>.

#pragma once

// Target Windows 10 and later: the DisplayConfig, DPI and notification-area calls used here
// are declared only for that target. Any value set earlier (a toolchain default) is replaced.
#ifdef _WIN32_WINNT
#undef _WIN32_WINNT
#endif
#define _WIN32_WINNT 0x0A00

// std::min / std::max instead of the SDK's macros; no rarely used headers (Winsock 1, DDE, ...)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>

#include <cstring>
#include <cwchar>

/// The tray program's module handle, for loading its resources and registering its window
/// classes. Defined and set in Main.cpp; the command-line tool and the helper do not use it.
extern HINSTANCE g_module;
