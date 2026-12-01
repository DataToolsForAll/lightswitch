// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Picking the part of a picture that becomes the Universal Screen's background: a window
 * showing the picture behind a frame with the screen's shape; drag to move, scroll to zoom. */

#ifndef SCREENBACKGROUND_HPP_
#define SCREENBACKGROUND_HPP_

#include "WinSdk.h"
#include "lighting/ScreenPanel.hpp"

#include <string>

namespace screen_background {

enum class Result
{
    Cancelled,
    Chosen,     ///< crop set
    Removed,    ///< the user wants no background
};

/// Modal; `crop` holds the current choice on entry (empty = whole picture) and the new one on Chosen
Result Pick(HWND owner, const std::wstring& path, bool horizontal, screen::Crop& crop);

} // namespace screen_background

#endif // SCREENBACKGROUND_HPP_
