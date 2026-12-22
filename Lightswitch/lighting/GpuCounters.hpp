// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include <cwchar>
#include <cwctype>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace gpu_counters {

/// How Windows' GPU performance counters name an adapter in their instances
inline std::wstring LuidTag(long high, unsigned long low)
{
    wchar_t tag[40];
    swprintf(tag, 40, L"luid_0x%08lx_0x%08lx", static_cast<unsigned long>(high), low);
    return tag;
}

/// The sum over the instances of one adapter ("luid_0x00000000_0x0000c0de_phys_0", any case);
/// nothing when none is its
inline std::optional<double> SumOf(const std::vector<std::pair<std::wstring, double>>& instances, const std::wstring& tag)
{
    std::optional<double> sum;
    for (const auto& [name, value] : instances) {
        std::wstring n = name;
        for (auto& c : n)
            c = wchar_t(towlower(c));
        if (n.find(tag) != std::wstring::npos)
            sum = sum.value_or(0) + value;
    }
    return sum;
}

} // namespace gpu_counters
