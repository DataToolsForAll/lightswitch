// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include "Lighting.hpp"

#include <set>
#include <vector>

namespace lighting {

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
        if (!d.supported)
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
