// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LANGFILE_HPP_
#define LANGFILE_HPP_

/**
 * A language file, as in Lightswitch/lang and as a translator may put one beside the program or in
 * %APPDATA%\Lightswitch\lang. UTF-8 text:
 *
 *   # anything after "#" at the start of a line is a comment
 *   language: de
 *   name: Deutsch
 *
 *   # lang: a button
 *   en: Look for displays again
 *   de: Erneut nach Bildschirmen suchen
 *
 * "en:" is the English text as the source has it, the line after it, with the file's own code, the
 * translation; an empty one shows the English. In either, \n is a line break, \t a tab, \s a space
 * (at an end, where a plain one would be lost) and \\ a backslash. A text with a number has its forms
 * with | between ("%1 device|%1 devices"), as many as the language needs.
 *
 * What a translation must keep is checked here, for the build, the tests and a file from outside
 * alike: one that would lose a value or show a stray "%2" isn't used.
 *
 * Pure code: no Windows calls.
 */
#include "Lang.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lang_file {

constexpr size_t kMaxBytes = 2 * 1024 * 1024; ///< of a file; more isn't a language file
constexpr size_t kMaxTexts = 20000;
constexpr size_t kMaxChars = 8000;            ///< of one text

struct Problem
{
    size_t line = 0;
    std::string what;
};

struct Pair
{
    std::wstring english, text;
    size_t line = 0; ///< of the translation
};

struct File
{
    std::string code;
    std::wstring name;
    std::vector<Pair> pairs; ///< those with a translation that passed the checks
    size_t texts = 0;        ///< all it lists, translated or not
    std::vector<std::wstring> english; ///< ... each of them
    std::vector<Problem> problems;
};

/// "de", "pt-BR", "zh-Hans": letters and digits, parts of 2 to 8 with "-" between
inline bool ValidCode(std::string_view code)
{
    size_t part = 0;
    for (char c : code) {
        if (c == '-') {
            if (part < 2)
                return false;
            part = 0;
        } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            if (++part > 8)
                return false;
        } else {
            return false;
        }
    }
    return part >= 2 && code.size() <= 15;
}

inline bool SameCode(std::string_view a, std::string_view b)
{
    auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return lower(x) == lower(y); });
}

/// A code as the program writes it, however a file has it: "PT-br" is "pt-BR", "zh-hans" "zh-Hans"
/// (plural forms, fonts and the program's own languages go by it)
inline std::string UsualCode(std::string_view code)
{
    std::string out(code);
    size_t part = 0;
    for (size_t from = 0; from < out.size(); part++) {
        size_t end = std::min(out.find('-', from), out.size());
        for (size_t i = from; i < end; i++) {
            char& c = out[i];
            bool big = part && (end - from == 2 || (end - from == 4 && i == from)); // (a country; a script)
            if (big && c >= 'a' && c <= 'z')
                c = char(c - 32);
            else if (!big && c >= 'A' && c <= 'Z')
                c = char(c + 32);
        }
        from = end + 1;
    }
    return out;
}

/// UTF-8 to UTF-16; what isn't UTF-8 becomes U+FFFD
inline std::wstring Wide(std::string_view s)
{
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        auto c = static_cast<unsigned char>(s[i]);
        int more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : -1;
        uint32_t cp = more <= 0 ? c : c & (0x3F >> more);
        size_t at = i + 1;
        for (int k = 0; k < more; k++, at++) {
            if (at >= s.size() || (static_cast<unsigned char>(s[at]) & 0xC0) != 0x80) {
                more = -1;
                break;
            }
            cp = cp << 6 | (static_cast<unsigned char>(s[at]) & 0x3F);
        }
        if (more < 0 || (more == 2 && (cp < 0x800 || (cp >= 0xD800 && cp < 0xE000))) || (more == 3 && (cp < 0x10000 || cp > 0x10FFFF))) {
            out += wchar_t(0xFFFD);
            i++;
            continue;
        }
        i = at;
        if (cp >= 0x10000) {
            out += wchar_t(0xD800 + ((cp - 0x10000) >> 10));
            out += wchar_t(0xDC00 + ((cp - 0x10000) & 0x3FF));
        } else {
            out += wchar_t(cp);
        }
    }
    return out;
}

/// \n, \t, \s and \\ in a line of a file; any other is a mistake
inline bool Unescape(const std::wstring& line, std::wstring& out)
{
    out.clear();
    for (size_t i = 0; i < line.size(); i++) {
        if (line[i] != L'\\') {
            out += line[i];
            continue;
        }
        if (++i >= line.size())
            return false;
        switch (line[i]) {
        case L'n': out += L'\n'; break;
        case L't': out += L'\t'; break;
        case L's': out += L' '; break;
        case L'\\': out += L'\\'; break;
        default: return false;
        }
    }
    return true;
}

/// A text's places: which of %1 to %9 it has (a bit each), and its other "%x" in order, as printf
/// takes them ("%d", "%%")
struct Places
{
    unsigned numbered = 0;
    std::wstring others;
};
inline Places PlacesOf(const std::wstring& text)
{
    Places p;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] != L'%' || i + 1 >= text.size())
            continue;
        wchar_t c = text[i + 1];
        if (c >= L'1' && c <= L'9')
            p.numbered |= 1u << (c - L'1'), i++;
        else if (c == L'%' || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z'))
            p.others += c, i++;
    }
    return p;
}

inline std::vector<std::wstring> Forms(const std::wstring& text)
{
    std::vector<std::wstring> forms;
    for (size_t from = 0;;) {
        size_t bar = text.find(L'|', from);
        forms.push_back(text.substr(from, bar - from));
        if (bar == std::wstring::npos)
            return forms;
        from = bar + 1;
    }
}

/// Access keys: "&x" marks one, "&&" is an ampersand
inline int AccessKeys(const std::wstring& text)
{
    int n = 0;
    for (size_t i = 0; i + 1 < text.size(); i++) {
        if (text[i] != L'&')
            continue;
        if (text[i + 1] != L'&')
            n++;
        i++;
    }
    return n;
}

/// What makes a translation unusable, in a few words; empty: it can be used
inline std::string Broken(const std::string& code, const std::wstring& key, const std::wstring& text)
{
    // (the context before "##" isn't shown)
    size_t mark = key.find(L"##");
    std::wstring english = mark == std::wstring::npos ? key : key.substr(mark + 2);
    if (text.size() > kMaxChars)
        return "too long";
    if (text.find(wchar_t(0xFFFD)) != std::wstring::npos)
        return "not valid UTF-8";
    for (wchar_t c : text)
        if (c < 0x20 && c != L'\n' && c != L'\t')
            return "a control character";
    auto places = [](unsigned bits) {
        std::string s;
        for (int i = 0; i < 9; i++)
            if (bits & 1u << i)
                s += (s.empty() ? "%" : ", %") + std::to_string(i + 1);
        return s;
    };
    bool counted = english.find(L'|') != std::wstring::npos;
    if (!counted) {
        if (text.find(L'|') != std::wstring::npos)
            return "has a \"|\", the English doesn't";
        Places want = PlacesOf(english), have = PlacesOf(text);
        if (unsigned lost = want.numbered & ~have.numbered)
            return "lacks " + places(lost);
        if (unsigned added = have.numbered & ~want.numbered)
            return "has " + places(added) + ", the English doesn't";
        // (a percent sign is written %% in both or in neither)
        if (want.others != have.others)
            return "its % signs differ from the English";
    } else {
        unsigned all = 0, needed = PlacesOf(Forms(english).back()).numbered;
        for (const auto& f : Forms(english))
            all |= PlacesOf(f).numbered;
        auto forms = Forms(text);
        int most = lang::PluralForms(code);
        if (int(forms.size()) > most || (int(forms.size()) < most && forms.size() != 1))
            return "has " + std::to_string(forms.size()) + " forms, this language needs " + std::to_string(most);
        for (size_t i = 0; i < forms.size(); i++) {
            Places have = PlacesOf(forms[i]);
            if (unsigned added = have.numbered & ~all)
                return "has " + places(added) + ", the English doesn't";
            // The form for 1 alone may leave the number out; one that is for 21 too, or 0, may not
            bool only_one = forms.size() > 1 && i == 0 && lang::PluralForm(code, 21) != 0 && lang::PluralForm(code, 0) != 0;
            if (unsigned lost = needed & ~have.numbered; lost && !(only_one && lost == 1u))
                return "form " + std::to_string(i + 1) + " lacks " + places(lost);
            if (forms[i].empty())
                return "form " + std::to_string(i + 1) + " is empty";
        }
    }
    int keys = AccessKeys(text), wanted = AccessKeys(english);
    if (keys > 1 && keys > wanted)
        return "has more than one access key (&)";
    if (keys && !wanted)
        return "has an access key (&), the English doesn't";
    return {};
}

inline File Parse(std::string_view bytes)
{
    File file;
    auto problem = [&](size_t line, std::string what) {
        if (file.problems.size() < 200)
            file.problems.push_back({ line, std::move(what) });
    };
    if (bytes.size() > kMaxBytes) {
        problem(0, "the file is too big");
        return file;
    }
    if (bytes.substr(0, 3) == "\xEF\xBB\xBF")
        bytes.remove_prefix(3);
    std::map<std::wstring, size_t> seen;
    std::wstring english;
    size_t english_line = 0; // 0: no "en:" waits for its translation
    size_t number = 0;
    while (!bytes.empty()) {
        size_t end = bytes.find('\n');
        std::string_view line = bytes.substr(0, end);
        bytes = end == std::string_view::npos ? std::string_view() : bytes.substr(end + 1);
        number++;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
            line.remove_suffix(1);
        if (line.empty() || line.front() == '#')
            continue;
        size_t colon = line.find(':');
        if (colon == std::string_view::npos || colon > 15) {
            problem(number, "not a comment, and not \"en:\" or a translation");
            continue;
        }
        std::string_view what = line.substr(0, colon), rest = line.substr(colon + 1);
        while (!rest.empty() && rest.front() == ' ')
            rest.remove_prefix(1);
        if (file.code.empty()) {
            if (what != "language" || !ValidCode(rest) || SameCode(rest, "en")) {
                problem(number, "the first line has to be \"language:\" and the language's code");
                return file; // (not a language file: the rest would only give more of the same)
            }
            file.code = UsualCode(rest);
            continue;
        }
        if (what == "name" && file.name.empty()) {
            file.name = Wide(rest).substr(0, 40);
            for (wchar_t& c : file.name)
                if (c < 0x20)
                    c = L' ';
            continue;
        }
        std::wstring text;
        if (!Unescape(Wide(rest), text)) {
            // (nor does the next translation belong to an English text before this one)
            problem(number, "a \\ that isn't \\n, \\t, \\s or \\\\");
            english_line = 0;
            continue;
        }
        if (what == "en") {
            if (english_line)
                problem(english_line, "no translation line after it");
            english_line = 0;
            if (text.empty()) {
                problem(number, "an empty English text");
                continue;
            }
            if (file.texts >= kMaxTexts) {
                problem(number, "too many texts");
                return file;
            }
            auto [it, fresh] = seen.emplace(text, number);
            if (!fresh) {
                problem(number, "the same English text as on line " + std::to_string(it->second));
                // (its translation line is read past)
            }
            english = std::move(text);
            english_line = number;
            if (fresh) {
                file.texts++;
                file.english.push_back(english);
            }
        } else if (SameCode(what, file.code)) {
            if (!english_line) {
                problem(number, "a translation without its \"en:\" line before it");
                continue;
            }
            bool first = seen[english] == english_line;
            english_line = 0;
            if (text.empty() || !first)
                continue;
            if (std::string why = Broken(file.code, english, text); !why.empty()) {
                problem(number, why);
                continue;
            }
            file.pairs.push_back({ english, std::move(text), number });
        } else {
            problem(number, "\"" + std::string(what) + ":\" isn't \"en:\" nor \"" + file.code + ":\"");
        }
    }
    if (english_line)
        problem(english_line, "no translation line after it");
    if (file.code.empty())
        problem(0, "no \"language:\" line");
    return file;
}

/// The languages there are, for Match
struct Known
{
    std::string code;
    bool automatic = true; ///< complete enough to be taken without having been chosen
};

/**
 * The language for someone whose Windows shows `wanted` ("de-AT", "en-US"...), first choice first:
 * the first of them that there is, English among them. Empty: English.
 */
inline std::string Match(const std::vector<std::string>& wanted, const std::vector<Known>& known)
{
    for (const std::string& w : wanted) {
        std::string base = w.substr(0, w.find('-'));
        if (SameCode(base, "en"))
            return {};
        std::string look = w;
        if (SameCode(base, "zh")) {
            // Traditional in Taiwan, Hong Kong and Macao, or where Windows says so; else Simplified
            auto has = [&](std::string_view part) {
                for (size_t from = w.find('-'); from != std::string::npos; from = w.find('-', from + 1))
                    if (SameCode(std::string_view(w).substr(from + 1, w.find('-', from + 1) - from - 1), part))
                        return true;
                return false;
            };
            look = has("Hant") || (!has("Hans") && (has("TW") || has("HK") || has("MO"))) ? "zh-Hant" : "zh-Hans";
        }
        for (const Known& k : known)
            if (k.automatic && SameCode(k.code, look))
                return k.code;
        for (const Known& k : known)
            if (k.automatic && !SameCode(base, "zh") && SameCode(k.code.substr(0, k.code.find('-')), base))
                return k.code;
    }
    return {};
}

/* The languages as the program carries them (lang-pack makes it, Lang.cpp reads it). Little-endian:
 * the header, a Packed for each language, the English texts' hashes in order, then each language's
 * texts in that same order, UTF-8, each with a NUL after it (nothing before the NUL: not
 * translated), compressed with Windows' LZMS where `packed` is less than `raw`. */
constexpr char kMagic[8] = { 'L', 'S', 'W', 'L', 'A', 'N', 'G', '1' };
struct Header
{
    char magic[8];
    uint32_t languages, keys;
};
struct Packed
{
    char code[16];
    char16_t name[40];
    uint32_t done; ///< texts translated
    uint32_t offset, packed, raw;
};
static_assert(sizeof(Header) == 16 && sizeof(Packed) == 112);

/// The container's parts, or nothing when a number in it can't be right
struct Container
{
    const Packed* languages = nullptr;
    const uint8_t* hashes = nullptr; ///< 8 bytes each (not aligned)
    uint32_t count = 0, keys = 0;
    const uint8_t* data = nullptr;
};
inline Container Open(const void* data, size_t size)
{
    Container c;
    if (!data || size < sizeof(Header))
        return c;
    const auto* bytes = static_cast<const uint8_t*>(data);
    const auto* h = static_cast<const Header*>(data);
    if (!std::equal(kMagic, kMagic + 8, h->magic) || h->languages > 100 || h->keys > kMaxTexts)
        return c;
    size_t hashes = sizeof(Header) + size_t(h->languages) * sizeof(Packed), texts = hashes + size_t(h->keys) * 8;
    if (texts > size)
        return c;
    const auto* list = reinterpret_cast<const Packed*>(bytes + sizeof(Header));
    for (uint32_t i = 0; i < h->languages; i++) {
        const Packed& p = list[i];
        if (p.code[15] || p.name[39] || p.offset < texts || p.offset > size || p.packed > size - p.offset || p.packed > p.raw
            || p.raw > kMaxBytes * 2)
            return c;
    }
    c.languages = list;
    c.hashes = bytes + hashes;
    c.count = h->languages;
    c.keys = h->keys;
    c.data = bytes;
    return c;
}

} // namespace lang_file

#endif // LANGFILE_HPP_
