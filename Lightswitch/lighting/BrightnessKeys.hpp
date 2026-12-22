// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>

/**
 * A device whose own brightness (0-255) follows Lightswitch's level (0-100), and whose own
 * brightness keys Lightswitch's level follows in turn: what a reading of that brightness means.
 *
 * Pure: no device, for the unit tests. RazerDock.cpp reads and writes.
 */
namespace brightness_keys {

/// The device's brightness for a level: squared, as the colors are dimmed
inline int Raw(int percent)
{
    if (percent <= 0)
        return 0;
    float b = std::min(percent, 100) / 100.f;
    return std::clamp(int(255.f * b * b + 0.5f), 1, 255);
}
inline int Percent(int raw)
{
    if (raw <= 0)
        return 0;
    return std::clamp(int(100.f * std::sqrt(std::min(raw, 255) / 255.f) + 0.5f), 1, 100);
}

/// Whether the device is at that level. Both ways round: the low levels lie so close together
/// that 10% is written as 3 and 3 reads as 11%, and a key can leave the device between two levels.
inline bool At(int raw, int level)
{
    return raw == Raw(level) || Percent(raw) == level;
}

/**
 * While another program sets the device up (it was opened, or somebody is back), a changed
 * brightness is that program's doing, except for a small step from the level that Lightswitch had
 * already put on it (`reached`): that is a key press. Keys move it by about 13, two of them
 * between two readings by about 25; the other program goes to the device's own level
 * (`original`), most often far away.
 */
inline bool KeyStep(int raw, int written, int original, bool reached)
{
    return reached && raw > 0 && written > 0 && raw != written && raw != original && std::abs(raw - written) <= 30;
}

} // namespace brightness_keys
