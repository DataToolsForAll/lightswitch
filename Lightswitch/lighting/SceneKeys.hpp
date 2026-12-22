// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include <map>
#include <set>
#include <string>

namespace lighting::scene_keys {

constexpr const char part_mark[] = "|part ";

/// The key of part `number` (from 1) of a zone: where its switch and color are stored
inline std::string PartKey(const std::string& whole, size_t number)
{
    return whole + part_mark + std::to_string(number);
}

/// The zone a part's key belongs to, or "" for a key that is no part's
inline std::string WholeOf(const std::string& key)
{
    size_t at = key.rfind(part_mark);
    return at == std::string::npos ? std::string() : key.substr(0, at);
}

/**
 * A scene names the zones as they were split when it was saved. Made to fit the split of now:
 * the parts of a zone the scene knows whole are each as the zone was, and a zone that was in
 * parts is on when one of them was, with that part's own look. Without this, splitting a header
 * leaves it dark in every scene saved before.
 *
 * `split`: each zone in parts now, and into how many. A zone that is split may still have its old
 * switch as a whole in the scene; the parts count then.
 */
template <typename Look>
void Fit(const std::map<std::string, size_t>& split, std::map<std::string, bool>& on, std::map<std::string, Look>& look)
{
    std::set<std::string> in_parts;
    for (const auto& [key, value] : on)
        if (std::string whole = WholeOf(key); !whole.empty())
            in_parts.insert(whole);
    for (const auto& whole : in_parts) {
        if (split.count(whole))
            continue;
        bool any = false;
        look.erase(whole);
        const std::string prefix = whole + part_mark;
        for (auto it = on.lower_bound(prefix); it != on.end() && it->first.compare(0, prefix.size(), prefix) == 0;) {
            if (it->second && !any) {
                any = true;
                if (auto l = look.find(it->first); l != look.end())
                    look[whole] = l->second;
            }
            look.erase(it->first);
            it = on.erase(it);
        }
        on[whole] = any;
    }
    for (const auto& [whole, parts] : split) {
        auto known = on.find(whole);
        if (in_parts.count(whole) || known == on.end())
            continue;
        const bool value = known->second;
        for (size_t n = 1; n <= parts; n++) {
            on[PartKey(whole, n)] = value;
            if (auto l = look.find(whole); l != look.end())
                look[PartKey(whole, n)] = Look(l->second);
        }
    }
}

} // namespace lighting::scene_keys
