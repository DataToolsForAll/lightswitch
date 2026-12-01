// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Where Windows keeps things, asked of Windows instead of assumed ("C:\Program Files" is wrong
 * when Windows lives on another drive or the folder was moved). */

#ifndef LIGHTING_KNOWNPATHS_HPP_
#define LIGHTING_KNOWNPATHS_HPP_

#include "WinSdk.h"

#include <knownfolders.h>
#include <shlobj.h>

#include <string>

namespace paths {

/// A known folder without a trailing backslash ("" when Windows doesn't say)
inline std::wstring KnownFolder(REFKNOWNFOLDERID id)
{
    PWSTR p = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p)
        result = p;
    CoTaskMemFree(p);
    while (!result.empty() && (result.back() == L'\\' || result.back() == L'/'))
        result.pop_back();
    return result;
}

/// The 64-bit Program Files folder ("C:\Program Files" on most PCs)
inline std::wstring ProgramFiles()
{
    std::wstring pf = KnownFolder(FOLDERID_ProgramFiles);
    return pf.empty() ? std::wstring(L"C:\\Program Files") : pf;
}

/// Program Files (x86), or "" where there is none
inline std::wstring ProgramFilesX86()
{
    return KnownFolder(FOLDERID_ProgramFilesX86);
}

} // namespace paths

#endif // LIGHTING_KNOWNPATHS_HPP_
