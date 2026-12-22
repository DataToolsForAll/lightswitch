// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include "Lighting.hpp"

#include <algorithm>
#include <set>
#include <vector>

namespace lighting {

/// Whether the device has a zone in the group (one with no zone known yet: whether its row is there)
inline bool InGroup(const DeviceView& d, Group group)
{
    return d.zones.empty() ? d.group == group
                           : std::any_of(d.zones.begin(), d.zones.end(), [&](const ZoneView& z) { return z.group == group; });
}

/// Whether a group's switch, turned on, leaves its untested devices as they are: there are others
/// in it, and those are what was meant
template <class... Lists>
bool SparesUntested(Group group, const Lists&... lists)
{
    auto tested = [&](const std::vector<DeviceView>& devices) {
        return std::any_of(devices.begin(), devices.end(), [&](const DeviceView& d) { return d.supported && !d.untested && InGroup(d, group); });
    };
    return (tested(lists) || ...);
}

/// What "Switch on all" switches on: the groups of the devices that can be driven, and how many
/// devices those are
struct AllOn
{
    std::set<Group> groups;
    size_t devices = 0;
};

inline AllOn WhatSwitchesOn(const std::vector<DeviceView>& devices)
{
    AllOn all;
    for (const auto& d : devices) {
        if (!d.supported || d.untested)
            continue;
        all.devices++;
        // (a device with no zone known yet goes by the group its row is in)
        if (d.zones.empty())
            all.groups.insert(d.group);
        for (const auto& z : d.zones)
            all.groups.insert(z.group);
    }
    return all;
}

} // namespace lighting
