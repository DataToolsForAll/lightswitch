// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_LOOKADOPTION_HPP_
#define LIGHTING_LOOKADOPTION_HPP_

#include "Lighting.hpp"

#include <algorithm>
#include <optional>

namespace lighting::adoption {

enum class AdoptResult
{
    Unchanged,
    UpdatedOwn,
    Adopted,
    ReturnedToMain,
};

/// Updates a group's look when a device's own brightness keys change to `percent`.
inline AdoptResult AdoptGroupLevel(const Look& global, std::optional<Look>& group, bool& adopted, int percent)
{
    percent = std::clamp(percent, 0, 100);
    if (group && !adopted) {
        if (group->brightness == percent)
            return AdoptResult::Unchanged;
        group->brightness = percent;
        return AdoptResult::UpdatedOwn;
    }
    if (percent == global.brightness) {
        if (!group) {
            adopted = false;
            return AdoptResult::Unchanged;
        }
        group.reset();
        adopted = false;
        return AdoptResult::ReturnedToMain;
    }
    Look next = global;
    next.brightness = percent;
    if (group && *group == next && adopted)
        return AdoptResult::Unchanged;
    group = next;
    adopted = true;
    return AdoptResult::Adopted;
}

/// Keeps a hardware-adopted group look in sync with changes to the main look.
inline bool SyncAdoptedOnMainLook(const Look& prev_global, const Look& new_global, std::optional<Look>& group, bool& adopted)
{
    if (!adopted)
        return false;
    if (!group) {
        adopted = false;
        return true;
    }
    if (new_global.brightness != prev_global.brightness || group->brightness == new_global.brightness) {
        group.reset();
        adopted = false;
        return true;
    }
    Look next = new_global;
    next.brightness = group->brightness;
    if (*group == next)
        return false;
    group = next;
    return true;
}

/// Applies an explicit user edit to a group's look, claiming ownership (or clearing it).
inline bool ApplyUserGroupLook(std::optional<Look>& group, bool& adopted, const std::optional<Look>& wanted)
{
    if (group == wanted && !adopted)
        return false;
    group = wanted;
    adopted = false;
    return true;
}

/// Clears a group look that is identical to the main look.
inline bool DropIfMatchesGlobal(const Look& global, std::optional<Look>& group, bool& adopted)
{
    if (!group || !(*group == global))
        return false;
    group.reset();
    adopted = false;
    return true;
}

} // namespace lighting::adoption

#endif // LIGHTING_LOOKADOPTION_HPP_
