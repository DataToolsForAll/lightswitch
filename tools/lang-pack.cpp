// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Part of the build, not of the program: checks the language files and packs them into the one
// file the program carries (its form is described in LangFile.hpp).
//
//   lang-pack <languages.bin> <de.txt> <fr.txt> ...
//
// A file with something wrong in it stops the build, each problem on a line that starts with
// file:line. A language with no translation at all is left out.

#include "LangFile.hpp"

#ifdef _WIN32
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00 // (a toolchain default can be older than compressapi.h's functions)
#define NOMINMAX
#include <windows.h>

#include <compressapi.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#ifdef _WIN32
using Char = wchar_t;
static FILE* OpenFile(const Char* path, bool write) { return _wfopen(path, write ? L"wb" : L"rb"); }
static std::string Name(const Char* path)
{
    std::string name;
    for (; *path; path++)
        name += *path < 0x80 ? char(*path) : '?';
    return name;
}
#else
using Char = char;
static FILE* OpenFile(const Char* path, bool write) { return fopen(path, write ? "wb" : "rb"); }
static std::string Name(const Char* path) { return path; }
#endif

static bool Read(const Char* path, std::string& bytes)
{
    FILE* f = OpenFile(path, false);
    if (!f)
        return false;
    char part[65536];
    while (size_t n = fread(part, 1, sizeof(part), f))
        bytes.append(part, n);
    return fclose(f) == 0;
}

/// UTF-16 (as lang_file::Wide makes it, on any system) to UTF-8
static std::string Narrow(const std::wstring& s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        uint32_t c = uint32_t(s[i]) & 0xFFFF;
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < s.size())
            c = 0x10000 + ((c - 0xD800) << 10) + ((uint32_t(s[++i]) & 0xFFFF) - 0xDC00);
        if (c < 0x80) {
            out += char(c);
            continue;
        }
        int more = c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
        out += char((more == 1 ? 0xC0 : more == 2 ? 0xE0 : 0xF0) | c >> (6 * more));
        while (more--)
            out += char(0x80 | ((c >> (6 * more)) & 0x3F));
    }
    return out;
}

/// Empty when it can't be made smaller
static std::string Smaller([[maybe_unused]] const std::string& raw)
{
#ifndef _WIN32
    return {};
#else
    COMPRESSOR_HANDLE compressor = nullptr;
    if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &compressor))
        return {};
    std::string out(raw.size(), 0);
    SIZE_T size = 0;
    bool ok = Compress(compressor, const_cast<char*>(raw.data()), raw.size(), out.data(), out.size(), &size) && size < raw.size();
    CloseCompressor(compressor);
    out.resize(ok ? size : 0);
    return out;
#endif
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    if (argc < 2) {
        std::fprintf(stderr, "lang-pack <out> <language files>\n");
        return 2;
    }
    bool ok = true;
    std::vector<lang_file::File> files;
    std::map<uint64_t, std::wstring> keys;
    for (int i = 2; i < argc; i++) {
        std::string bytes;
        if (!Read(argv[i], bytes)) {
            std::fprintf(stderr, "%s:1: error: can't be read\n", Name(argv[i]).c_str());
            return 1;
        }
        lang_file::File file = lang_file::Parse(bytes);
        for (const auto& p : file.problems)
            std::fprintf(stderr, "%s:%zu: error: %s\n", Name(argv[i]).c_str(), p.line, p.what.c_str());
        ok = ok && file.problems.empty();
        for (const std::wstring& english : file.english) {
            auto [it, fresh] = keys.emplace(lang::Hash(english.c_str()), english);
            if (!fresh && it->second != english) {
                std::fprintf(stderr, "%s:1: error: two texts have the same hash; change a word in one of them\n", Name(argv[i]).c_str());
                ok = false;
            }
        }
        if (!file.pairs.empty())
            files.push_back(std::move(file));
    }
    if (!ok)
        return 1;

    lang_file::Header header {};
    std::memcpy(header.magic, lang_file::kMagic, sizeof(header.magic));
    header.languages = uint32_t(files.size());
    header.keys = uint32_t(keys.size());
    std::string hashes, data;
    for (const auto& [key, english] : keys)
        hashes.append(reinterpret_cast<const char*>(&key), sizeof(key));
    size_t start = sizeof(header) + files.size() * sizeof(lang_file::Packed) + hashes.size();
    std::vector<lang_file::Packed> list;
    for (const auto& file : files) {
        std::map<std::wstring, std::wstring> texts;
        for (const auto& pair : file.pairs)
            texts.emplace(pair.english, pair.text);
        std::string raw;
        for (const auto& [key, english] : keys) {
            auto it = texts.find(english);
            raw += it == texts.end() ? std::string() : Narrow(it->second);
            raw += '\0';
        }
        std::string packed = Smaller(raw);
        lang_file::Packed p {};
        std::memcpy(p.code, file.code.data(), std::min(file.code.size(), sizeof(p.code) - 1));
        for (size_t k = 0; k < file.name.size() && k < std::size(p.name) - 1; k++)
            p.name[k] = char16_t(file.name[k]);
        p.done = uint32_t(texts.size());
        p.offset = uint32_t(start + data.size());
        p.raw = uint32_t(raw.size());
        p.packed = uint32_t(packed.empty() ? raw.size() : packed.size());
        data += packed.empty() ? raw : packed;
        list.push_back(p);
        std::printf("%-8s %5u of %u texts, %u bytes (%u unpacked)\n", p.code, p.done, header.keys, p.packed, p.raw);
    }

    FILE* out = OpenFile(argv[1], true);
    if (!out)
        return 1;
    fwrite(&header, sizeof(header), 1, out);
    if (!list.empty())
        fwrite(list.data(), sizeof(list[0]), list.size(), out);
    fwrite(hashes.data(), 1, hashes.size(), out);
    fwrite(data.data(), 1, data.size(), out);
    bool written = !ferror(out);
    return fclose(out) == 0 && written ? 0 : 1;
}
