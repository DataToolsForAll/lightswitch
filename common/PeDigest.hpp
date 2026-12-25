// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// What of a program file its Authenticode digest covers: all of it but the checksum, the entry that
// says where the signature is, and the signature. So the digest of a file is the same before it is
// signed and after, and the build can write down the digest of a library that is signed later.
// From Microsoft's published description of the PE format. Plain C++: tools/pe-digest.cpp uses it in
// the build, on any system.

#ifndef PEDIGEST_HPP_
#define PEDIGEST_HPP_

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pe_digest {

/// Calls `add(data, size)` for each covered part, in order. False for what is no whole PE file.
template <typename Add>
bool Covered(const std::vector<uint8_t>& file, Add&& add)
{
    auto u16 = [&](size_t at) { return size_t(file[at]) | size_t(file[at + 1]) << 8; };
    auto u32 = [&](size_t at) { return u16(at) | u16(at + 2) << 16; };
    const size_t size = file.size();
    if (size < 0x40 || u16(0) != 0x5A4D)
        return false;
    const size_t headers = u32(0x3C);
    if (headers > size || size - headers < 24 + 2 || u32(headers) != 0x00004550)
        return false;
    const size_t optional = headers + 24, optional_size = u16(headers + 20);
    if (size - optional < optional_size || optional_size < 2)
        return false;
    const size_t magic = u16(optional);
    if (magic != 0x10B && magic != 0x20B)
        return false;
    const size_t checksum = optional + 64, directories = optional + (magic == 0x20B ? 112 : 96), entry = directories + 4 * 8;
    if (entry + 8 > optional + optional_size || u32(directories - 4) <= 4)
        return false;
    // The signature is the last thing in the file, or there is none
    size_t end = size;
    if (const size_t at = u32(entry), length = u32(entry + 4); at || length) {
        if (at < entry + 8 || at > size || length != size - at)
            return false;
        end = at;
    }
    add(file.data(), checksum);
    add(file.data() + checksum + 4, entry - checksum - 4);
    add(file.data() + entry + 8, end - entry - 8);
    // (a file is filled up to a multiple of 8 when it is signed)
    static constexpr uint8_t zeros[8] = {};
    if (end % 8)
        add(zeros, 8 - end % 8);
    return true;
}

} // namespace pe_digest

#endif // PEDIGEST_HPP_
