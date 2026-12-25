// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// When two names are one scene's. Scenes are stored as registry values, whose names Windows compares
// without case in every alphabet; _wcsicmp only does so for A to Z here. Where the two disagree, a scene
// could be taken for another one and written over, or deleted.

#ifndef LIGHTING_SCENENAMES_HPP_
#define LIGHTING_SCENENAMES_HPP_

#include "WinSdk.h"

#include <string>

namespace scene_names {

inline bool Same(const std::wstring& a, const std::wstring& b)
{
    return a.size() == b.size() && CompareStringOrdinal(a.c_str(), int(a.size()), b.c_str(), int(b.size()), TRUE) == CSTR_EQUAL;
}

} // namespace scene_names

#endif // LIGHTING_SCENENAMES_HPP_
