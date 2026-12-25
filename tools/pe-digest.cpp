// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Part of the build, not of the program: writes the line of Lightswitch.exe's version information that
// names the libraries that belong to it, each with its Authenticode SHA-256 (see common/PeDigest.hpp).
//
//   pe-digest <out.rc> <name>=<library> ...
//   pe-digest - <name>=<library> ...        (only prints it)

#include "PeDigest.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

/// FIPS 180-4
class Sha256
{
public:
    void Add(const uint8_t* data, size_t size)
    {
        total += size;
        for (size_t i = 0; i < size; i++) {
            block[used++] = data[i];
            if (used == 64) {
                Round();
                used = 0;
            }
        }
    }
    std::string Text()
    {
        const uint64_t bits = total * 8;
        const uint8_t one = 0x80, zero = 0;
        Add(&one, 1);
        while (used != 56)
            Add(&zero, 1);
        for (int i = 7; i >= 0; i--) {
            const uint8_t byte = uint8_t(bits >> (8 * i));
            Add(&byte, 1);
        }
        std::string text;
        for (uint32_t word : h)
            for (int i = 28; i >= 0; i -= 4)
                text += "0123456789abcdef"[word >> i & 15];
        return text;
    }

private:
    static uint32_t Turn(uint32_t v, int by) { return v >> by | v << (32 - by); }
    void Round()
    {
        static constexpr uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
            0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
            0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
            0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
            0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
            0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
        };
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = uint32_t(block[4 * i]) << 24 | uint32_t(block[4 * i + 1]) << 16 | uint32_t(block[4 * i + 2]) << 8 | block[4 * i + 3];
        for (int i = 16; i < 64; i++)
            w[i] = (Turn(w[i - 2], 17) ^ Turn(w[i - 2], 19) ^ w[i - 2] >> 10) + w[i - 7] + (Turn(w[i - 15], 7) ^ Turn(w[i - 15], 18) ^ w[i - 15] >> 3)
                + w[i - 16];
        uint32_t v[8];
        memcpy(v, h, sizeof(v));
        for (int i = 0; i < 64; i++) {
            const uint32_t a = v[7] + (Turn(v[4], 6) ^ Turn(v[4], 11) ^ Turn(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
            const uint32_t b = (Turn(v[0], 2) ^ Turn(v[0], 13) ^ Turn(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            memmove(v + 1, v, 7 * sizeof(uint32_t));
            v[4] += a;
            v[0] = a + b;
        }
        for (int i = 0; i < 8; i++)
            h[i] += v[i];
    }

    uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    uint8_t block[64];
    size_t used = 0;
    uint64_t total = 0;
};

} // namespace

int main(int argc, char** argv)
{
    std::string all;
    for (int i = 2; i < argc; i++) {
        const std::string given = argv[i];
        const size_t is = given.find('=');
        std::vector<uint8_t> file;
        FILE* f = is == std::string::npos ? nullptr : fopen(given.c_str() + is + 1, "rb");
        if (f) {
            uint8_t part[65536];
            for (size_t n; (n = fread(part, 1, sizeof(part), f)) > 0;)
                file.insert(file.end(), part, part + n);
            fclose(f);
        }
        Sha256 hash;
        if (!pe_digest::Covered(file, [&](const uint8_t* data, size_t size) { hash.Add(data, size); })) {
            fprintf(stderr, "pe-digest: %s can't be read as a library\n", given.c_str());
            return 1;
        }
        all += (all.empty() ? "" : ";") + given.substr(0, is) + "=" + hash.Text();
    }
    if (argc < 3)
        return 2;
    if (!strcmp(argv[1], "-")) {
        puts(all.c_str());
        return 0;
    }
    FILE* out = fopen(argv[1], "wb");
    if (!out)
        return 1;
    fprintf(out, "VALUE \"Libraries\", \"%s\"\n", all.c_str());
    return fclose(out) ? 1 : 0;
}
