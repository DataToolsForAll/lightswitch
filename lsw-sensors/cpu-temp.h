// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* What the CPU's own temperature registers say, in whole degrees. The facts are from Linux's
 * drivers/hwmon/k10temp.c and coretemp.c (GPL-2.0-or-later):
 *   - AMD since Zen: the 32-bit register at SMN address 0x59800; bits 21..31 are eighths of a degree,
 *     and bit 19 (or both bits 16 and 17) says the scale starts at -49. Some first and second
 *     generation parts report more than they have, by a fixed number of degrees;
 *   - Intel: MSR 0x1B1 has how far the package is below its limit (bits 16..22; valid with bit 31), and
 *     MSR 0x1A2 that limit (bits 16..23). */
#pragma once

#include <cstdint>
#include <initializer_list>
#include <string>

namespace cpu_temp {

inline constexpr uint32_t amd_register = 0x59800;
inline constexpr uint32_t intel_target = 0x1A2, intel_package = 0x1B1;

/// How many degrees too many this CPU reports
inline int AmdOffset(const std::string& brand)
{
    struct Known
    {
        const char* name;
        int offset;
    };
    for (const Known& k : std::initializer_list<Known> { { "AMD Ryzen 5 1600X", 20 }, { "AMD Ryzen 7 1700X", 20 }, { "AMD Ryzen 7 1800X", 20 },
                                                         { "AMD Ryzen 7 2700X", 10 }, { "AMD Ryzen Threadripper 19", 27 },
                                                         { "AMD Ryzen Threadripper 29", 27 } })
        if (brand.rfind(k.name, 0) == 0)
            return k.offset;
    return 0;
}

inline int Believable(int degrees) { return degrees >= 1 && degrees <= 126 ? degrees : -1; }

inline int FromAmd(uint32_t raw, int offset)
{
    int eighths = int(raw >> 21);
    if ((raw & 0x80000) || (raw & 0x30000) == 0x30000)
        eighths -= 49 * 8;
    return raw && raw != 0xFFFFFFFF ? Believable((eighths + 4) / 8 - offset) : -1;
}

inline int FromIntel(uint64_t target, uint64_t package)
{
    const int limit = int(target >> 16 & 0xFF);
    return (package & 0x80000000) && limit >= 50 ? Believable(limit - int(package >> 16 & 0x7F)) : -1;
}

} // namespace cpu_temp
