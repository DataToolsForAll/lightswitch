// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_LOOKADOPTION_HPP_
#define LIGHTING_LOOKADOPTION_HPP_

#include "BrightnessKeys.hpp"
#include "Lighting.hpp"

#include <algorithm>
#include <optional>

namespace lighting::adoption {

/// A group's or zone's own look as it shows over its parent's
inline Look Over(const Look& own, Look parent)
{
    if (!own.level_only)
        return own;
    parent.brightness = own.brightness;
    parent.level_only = true;
    return parent;
}

/// A brightness set by hand for a group or zone (`shown`: what it shows now). One that follows its
/// parent (it has no look of its own, or one its device's keys made: `adopted`) goes on following
/// everything else. False when nothing changes.
inline bool SetLevel(std::optional<Look>& own, bool& adopted, const Look& shown, int percent)
{
    percent = std::clamp(percent, 0, 100);
    if (own && !adopted) {
        if (own->brightness == percent)
            return false;
    } else {
        if (shown.brightness == percent)
            return false;
        own = shown;
        own->level_only = true;
        adopted = false;
    }
    own->brightness = percent;
    return true;
}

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
    /* The lowest levels share a brightness on the device (10% and 11% are both 3 of 255): turned
     * back to where the level is, it is that level, and the group shows the main look again */
    const int here = group && !adopted ? group->brightness : global.brightness;
    if (brightness_keys::Raw(percent) == brightness_keys::Raw(here))
        percent = here;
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

/// Whether a look can be one a device's own brightness keys made: the main look at another level.
/// (0.9.2 changes looks without knowing about that mark: one its user chose is his own.)
inline bool FollowsMain(const Look& global, Look group)
{
    group.brightness = global.brightness;
    return group == global;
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

/// Whether an alert (see Engine::SetAlert) shows on a zone of `group` with this look: only on what
/// is lit, so a group kept dark at brightness 0 stays dark. "Every group" is the PC's: smart lights
/// light the room, and other people in it.
inline bool AlertShows(const std::optional<Group>& alert, Group group, const Look& look)
{
    return alert && (*alert == group || (*alert == Group::Count && group != Group::Smart)) && look.effect != Effect::Off && look.brightness > 0;
}

/// Whether a level turned on a device itself is taken for its look. Not while its lights are out
/// (`dark`: all of them are off, or nobody is looking; `held`: it is switched off and kept dark): it
/// is at 0 then whatever its look says, and a key up would save a level counted from there. Nor
/// while an alert or the Identify flash (`flashing`) shows on it, at full whatever its level.
inline bool TakesDeviceLevel(bool dark, bool held, bool flashing)
{
    return !dark && !held && !flashing;
}

/// The groups a Razer device can be in: the only ones whose look the program ever made by itself
inline bool CanBeAdopted(Group g)
{
    return g == Group::Keyboard || g == Group::Mouse || g == Group::Mousemat || g == Group::Headset || g == Group::Other;
}

/// The step of `steps` that Heat shows at a temperature (`celsius` below 0: none, so the first
/// color). On the edge of two steps the one shown (`was`) is kept until the temperature is two
/// degrees past that edge, so that the lights do not change with every reading; the coolest and
/// the hottest step are taken at once, as the Heat note on the Lighting page says.
inline int HeatStep(int celsius, int was, const HeatRange& range, int steps)
{
    if (celsius < 0)
        return 0;
    auto at = [&](int c) { return std::clamp((c - range.cool) * steps / (range.hot - range.cool), 0, steps); };
    int step = at(celsius);
    if (step != 0 && step != steps && at(celsius - 2) <= was && was <= at(celsius + 2))
        return was;
    return step;
}

} // namespace lighting::adoption

#endif // LIGHTING_LOOKADOPTION_HPP_
