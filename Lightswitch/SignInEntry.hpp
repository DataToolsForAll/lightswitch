// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef SIGNINENTRY_HPP_
#define SIGNINENTRY_HPP_

#include <string>

#include <cwchar>

namespace settings {

/**
 * The entry that starts Lightswitch at sign-in names another copy, one that is still there: does
 * this one take it over? Only the installed copy does. Somebody who changed from the portable
 * copy to the installed one would otherwise get the old one back at every sign-in, and the
 * installed one with its updates never. A portable copy never takes the entry from another: it
 * may just be tried out. `entry`: the program the entry starts.
 */
inline bool TakesOverSignIn(const std::wstring& entry, bool installed_copy)
{
    size_t slash = entry.find_last_of(L"\\/");
    const wchar_t* file = entry.c_str() + (slash == std::wstring::npos ? 0 : slash + 1);
    return installed_copy && _wcsicmp(file, L"Lightswitch.exe") == 0;
}

} // namespace settings

#endif // SIGNINENTRY_HPP_
