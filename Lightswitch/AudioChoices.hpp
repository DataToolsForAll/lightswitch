// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef AUDIO_CHOICES_HPP_
#define AUDIO_CHOICES_HPP_

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

/**
 * The default devices someone chose, newest first, one list per direction and role, so a
 * device that comes back (plugged in again, enabled again, back in Bluetooth range) gets its
 * role back. Windows does keep its own order, but only a choice made in its Sound settings
 * moves a device up in it: a device it fell back to when another left never does, so it can
 * hand the role to a device chosen long ago instead of the one in use before.
 *
 * Pure: no Windows calls, for the unit tests.
 */
namespace audio::choices {

/// How many devices each list keeps
inline constexpr size_t kKept = 8;

/// `id` was chosen: first in the list, once, the oldest dropped past kKept
inline void Choose(std::vector<std::wstring>& list, const std::wstring& id)
{
    if (id.empty())
        return;
    list.erase(std::remove(list.begin(), list.end(), id), list.end());
    list.insert(list.begin(), id);
    if (list.size() > kKept)
        list.resize(kKept);
}

/**
 * Whether the default moving from one device to another was someone's choice: the device that
 * had it is still there to use, and the one that has it now was already there. Otherwise
 * Windows moved it: the first left (unplugged, disabled), or the second just arrived and Windows
 * gave it the role on its own.
 */
inline bool WasChosen(bool before_still_active, bool now_was_active)
{
    return before_still_active && now_was_active;
}

/// `id` one place sooner (`by` -1) or later (+1) in the list; false when it can't move
inline bool Move(std::vector<std::wstring>& list, const std::wstring& id, int by)
{
    auto at = std::find(list.begin(), list.end(), id);
    if (at == list.end())
        return false;
    ptrdiff_t from = at - list.begin(), to = from + (by < 0 ? -1 : 1);
    if (to < 0 || to >= ptrdiff_t(list.size()))
        return false;
    std::swap(list[size_t(from)], list[size_t(to)]);
    return true;
}

/// `id` out of the list; false when it wasn't in it
inline bool Forget(std::vector<std::wstring>& list, const std::wstring& id)
{
    auto at = std::remove(list.begin(), list.end(), id);
    if (at == list.end())
        return false;
    list.erase(at, list.end());
    return true;
}

/// The device the role belongs to: the newest choice that can take it now; empty when none can
inline std::wstring Wanted(const std::vector<std::wstring>& list, const std::function<bool(const std::wstring&)>& active)
{
    for (const auto& id : list)
        if (active(id))
            return id;
    return {};
}

} // namespace audio::choices

#endif
