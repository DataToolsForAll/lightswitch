// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Text shown to the user that lives in the program's string table (Lightswitch/Resources.rc), so it can
// be translated without touching the code.

#pragma once

#include <string>
#include <string_view>

namespace ui_text {

/**
 * The string table entry with this id, read in place from the executable's resources (no copy,
 * no length limit). The view stays valid while the program runs. An id with no entry gives an
 * empty view.
 */
std::wstring_view View(unsigned id);

/// The same entry as an owned string, for building messages
inline std::wstring Get(unsigned id)
{
    return std::wstring(View(id));
}

/// An entry that holds one printf-style %d, with the number filled in
std::wstring WithNumber(unsigned id, int number);

} // namespace ui_text
