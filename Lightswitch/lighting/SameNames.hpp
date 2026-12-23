// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_SAMENAMES_HPP_
#define LIGHTING_SAMENAMES_HPP_

/* Devices of the same name (four memory modules, two hubs, two WLED strips that are both called
 * "WLED") get a number behind it where they are listed: "WLED (2)". Parts of the same name on two
 * headers of one device ("Fan 1", as Split evenly calls them) say which header: "Fan 1 · Header 2". */
#include <algorithm>
#include <cwchar>
#include <string>
#include <vector>

namespace lighting {

/// Numbers the devices of a list that share a name. The numbers go by the devices' keys, so each keeps
/// its own while the same devices are there, whatever order they were found in.
template <class Device>
void TellApart(std::vector<Device>& devices)
{
    auto same = [](const Device* a, const Device* b) { return _wcsicmp(a->name.c_str(), b->name.c_str()) == 0; };
    std::vector<Device*> by_name;
    for (Device& d : devices)
        by_name.push_back(&d);
    std::sort(by_name.begin(), by_name.end(), [](const Device* a, const Device* b) {
        int c = _wcsicmp(a->name.c_str(), b->name.c_str());
        return c != 0 ? c < 0 : a->key < b->key;
    });
    for (size_t i = 0; i < by_name.size();) {
        size_t end = i + 1;
        while (end < by_name.size() && same(by_name[i], by_name[end]))
            end++;
        if (end - i > 1 && !by_name[i]->name.empty())
            for (size_t n = i; n < end; n++)
                by_name[n]->name += L" (" + std::to_wstring(n - i + 1) + L")";
        i = end;
    }
    for (Device& d : devices) {
        std::vector<bool> twice;
        for (const auto& z : d.zones)
            twice.push_back(!z.whole.empty() && std::any_of(d.zones.begin(), d.zones.end(), [&z](const auto& other) {
                return !other.whole.empty() && other.whole != z.whole && _wcsicmp(other.name.c_str(), z.name.c_str()) == 0;
            }));
        for (size_t i = 0; i < d.zones.size(); i++)
            if (twice[i])
                d.zones[i].name += L" · " + d.zones[i].whole_name;
    }
}

/// Where the number at the end of such a name starts, or the name's length: a name too long for its
/// place is cut before the number
inline size_t NumberAt(const std::wstring& name)
{
    size_t at = name.rfind(L" (");
    if (name.empty() || name.back() != L')' || at == std::wstring::npos || at == 0 || name.size() - at > 5)
        return name.size();
    for (size_t i = at + 2; i + 1 < name.size(); i++)
        if (name[i] < L'0' || name[i] > L'9')
            return name.size();
    return name.size() - at > 3 ? at : name.size();
}

} // namespace lighting

#endif // LIGHTING_SAMENAMES_HPP_
