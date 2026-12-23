// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The C++ runtime brings 150 KB of code along only to write a type's name readably when a program ends by an
 * exception nobody caught. Nobody would read that here, so this takes the place of its function: a null answer
 * means "couldn't be made readable", and the name is written as it is. (MinGW builds only: CMakeLists.txt) */
#include <cstddef>

extern "C" char* __cxa_demangle(const char*, char*, size_t*, int* status)
{
    if (status)
        *status = -2; // (not a name it can read)
    return nullptr;
}
