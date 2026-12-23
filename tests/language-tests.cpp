// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The languages: finding a text (Lightswitch/Lang.hpp), reading a language file, which may be a
 * stranger's (Lightswitch/LangFile.hpp), choosing one by Windows' own, and the language files
 * themselves: a translation that loses a value or has a broken place fails here. */

#include "Access.hpp"
#include "Brightness.hpp"
#include "Lang.hpp"
#include "LangFile.hpp"
#include "MicMute.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <windows.h>

namespace {

int failures = 0;

void Check(bool ok, const std::string& what)
{
    if (!ok) {
        failures++;
        std::printf("FAIL: language: %s\n", what.c_str());
    }
}

std::string Narrow(const std::wstring& s)
{
    std::string out;
    for (wchar_t c : s)
        out += c < 0x80 ? char(c) : '?';
    return out;
}

void Lookup()
{
    static lang::Table table;
    table.code = "pl";
    auto add = [](const wchar_t* english, const wchar_t* text) { table.entries.push_back({ lang::Hash(english), text }); };
    add(L"On", L"W\u0142.");
    add(L"verb##On", L"W\u0142\u0105cz");
    add(L"%1 light|%1 lights", L"%1 \u015Bwiat\u0142o|%1 \u015Bwiat\u0142a|%1 \u015Bwiate\u0142");
    add(L"%1 of %2", L"%2, %1");
    table.Sort();
    const wchar_t* english = L"On";
    Check(T(english) == english, "English is the very text that was asked for");
    Check(TN(L"%1 light|%1 lights", 1) == L"1 light" && TN(L"%1 light|%1 lights", 0) == L"0 lights", "one and many in English");
    Check(TN(L"One light on %2|%1 lights on %2", 1, L"PC") == L"One light on PC", "one written as a word");
    lang::current.store(&table);
    Check(std::wstring(T(english)) == L"W\u0142.", "a text in another language");
    Check(std::wstring(TC(L"verb", L"On")) == L"W\u0142\u0105cz", "a text with its context");
    Check(std::wstring(TC(L"noun", L"On")) == L"On", "a context without a translation shows the English, not the context");
    Check(std::wstring(T(L"Off")) == L"Off", "a text without a translation");
    Check(TN(L"%1 light|%1 lights", 22) == L"22 \u015Bwiat\u0142a" && TN(L"%1 light|%1 lights", 12) == L"12 \u015Bwiate\u0142"
              && TN(L"%1 light|%1 lights", 1) == L"1 \u015Bwiat\u0142o",
          "three forms");
    Check(TN(L"%1 fan|%1 fans", 5) == L"5 fans" && TN(L"%1 fan|%1 fans", 1) == L"1 fan", "forms without a translation go by English");
    Check(lang::Fill(T(L"%1 of %2"), { L"a", L"b" }) == L"b, a", "a translation in its own order");
    lang::current.store(nullptr);
    Check(lang::List({ L"a", L"b", L"c" }) == L"a, b, c" && lang::List({}).empty(), "a list");
    Check(lang::Percent(40) == L"40%", "a percentage");
}

/// Texts made elsewhere in English, or of several forms, that are translated where they are shown
void ShownElsewhere()
{
    using brightness::ShownName;
    for (const wchar_t* name : { L"Built-in display", L"Display", L"Display 2", L"Display X", L"Display ", L"AW3225QF", L"" })
        Check(ShownName(name) == name, "a display's name stays as it is in English");
    static lang::Table table;
    table.code = "de";
    auto add = [](const wchar_t* english, const wchar_t* text) { table.entries.push_back({ lang::Hash(english), text }); };
    add(L"Built-in display", L"Eingebauter Bildschirm");
    add(L"monitor##Display", L"Bildschirm");
    add(L"Display %1", L"Bildschirm %1");
    add(L"%1 microphone is still on|%1 microphones are still on", L"%1 Mikrofon ist noch an|%1 Mikrofone sind noch an");
    add(L"light blue", L"hellblau");
    add(L"black", L"schwarz");
    table.Sort();
    lang::current.store(&table);
    Check(ShownName(L"Built-in display") == L"Eingebauter Bildschirm" && ShownName(L"Display") == L"Bildschirm"
              && ShownName(L"Display 12") == L"Bildschirm 12",
          "a display without a name of its own, in another language");
    Check(ShownName(L"Display X") == L"Display X" && ShownName(L"AW3225QF") == L"AW3225QF", "a display's own name is never translated");
    Check(mic_mute::Notice(true, 3, 0) == L"3 Mikrofone sind noch an" && mic_mute::Notice(true, 3, 2) == L"1 Mikrofon ist noch an",
          "the microphones left on, in another language");
    Check(reader::ColorName(0x8CB0FF) == L"hellblau" && reader::ColorName(0x000000) == L"schwarz" && reader::ColorName(0xFF0000) == L"red",
          "a color in words, in another language (or English where that lacks it)");
    lang::current.store(nullptr);
}

void Plurals()
{
    struct
    {
        const char* code;
        const char* forms; ///< of 0, 1, 2, 5, 11, 12, 21, 22, 25, 101, 111
    } const cases[] = { { "de", "10111111111" }, { "fr", "00111111111" }, { "pt-BR", "00111111111" }, { "pl", "20122221222" },
                        { "ru", "20122201202" }, { "uk", "20122201202" }, { "ja", "00000000000" }, { "tr", "10111111111" } };
    const int numbers[] = { 0, 1, 2, 5, 11, 12, 21, 22, 25, 101, 111 };
    for (const auto& c : cases) {
        std::string got;
        for (int n : numbers) {
            int form = lang::PluralForm(c.code, n);
            got += char('0' + form);
            Check(form < lang::PluralForms(c.code), std::string("no form beyond the last: ") + c.code);
        }
        Check(got == c.forms, std::string("plurals of ") + c.code + ": " + got);
    }
    Check(lang::Form(L"a|b|c", 1) == L"b" && lang::Form(L"a|b|c", 2) == L"c" && lang::Form(L"a", 2) == L"a" && lang::Form(L"", 1).empty(),
          "a form of a text, or its last");
}

void Reading()
{
    auto file = lang_file::Parse("\xEF\xBB\xBF# comment\r\nlanguage: de\r\nname: Deutsch\r\n\r\nen: Off\r\nde: Aus\r\n"
                                 "en: Two\\nlines\\s\r\nde: Zwei\\nZeilen\\s\r\nen: Later\r\nde:\r\n");
    Check(file.problems.empty() && file.code == "de" && file.name == L"Deutsch" && file.texts == 3 && file.pairs.size() == 2,
          "a language file");
    Check(file.pairs.size() == 2 && file.pairs[1].english == L"Two\nlines " && file.pairs[1].text == L"Zwei\nZeilen ", "its escapes");

    // What isn't as it should be is left out, and named by its line; the rest stays
    file = lang_file::Parse("language: de\nen: A %1\nde: B %2\nen: C\nde: D\nen: C\nde: E\nfr: x\nnonsense\nen: F\nen: G\nde: \\q\nde: H\n");
    Check(file.pairs.size() == 1 && file.pairs[0].text == L"D", "only the good one is used");
    std::string lines;
    for (const auto& p : file.problems)
        lines += std::to_string(p.line) + " ";
    Check(lines == "3 6 8 9 10 12 13 ", "the problems' lines: " + lines);

    // A line with a mistake in it takes its translation with it: that one isn't the text's before
    file = lang_file::Parse("language: de\nen: A\nen: \\q\nde: B\n");
    Check(file.pairs.empty() && file.problems.size() == 2, "a translation goes with the line above it or with none");
    // A code in other letters is still that language: its plurals, its fonts, the program's own texts
    file = lang_file::Parse("language: PT-br\nen: A\nPT-br: B\nen: C\npt-BR: D\n");
    Check(file.problems.empty() && file.code == "pt-BR" && file.pairs.size() == 2, "a code in other letters");
    Check(lang_file::UsualCode("ZH-hANT") == "zh-Hant" && lang_file::UsualCode("DE") == "de" && lang_file::UsualCode("zh-hans-hk") == "zh-Hans-HK"
              && lang_file::UsualCode("fil") == "fil",
          "a code as the program writes it");
    Check(lang_file::Parse("language: EN\nen: A\n").code.empty(), "English has no file, in capitals neither");

    Check(lang_file::Parse("").problems.size() == 1 && lang_file::Parse("en: A\nde: B\n").pairs.empty(), "no language line: not a language file");
    Check(lang_file::Parse("language: ..\\x\n").code.empty() && lang_file::Parse("language: en\n").code.empty(), "a language's code");
    Check(lang_file::Parse("language: de\nen: A").problems.size() == 1, "an English text at the end");
    Check(lang_file::Parse(std::string(lang_file::kMaxBytes + 1, 'a')).problems.size() == 1, "too big");
    // Any bytes at all: nothing worse than problems
    unsigned seed = 1;
    for (int i = 0; i < 300; i++) {
        std::string noise = "language: de\n";
        for (int k = 0; k < 400; k++) {
            seed = seed * 1103515245u + 12345u;
            unsigned r = seed >> 16;
            noise += r % 7 == 0 ? std::string("\nen: %1|\\") : r % 7 == 1 ? std::string("\nde: &%") : std::string(1, char(r & 0xFF));
        }
        auto f = lang_file::Parse(noise);
        for (const auto& pair : f.pairs)
            Check(lang_file::Broken("de", pair.english, pair.text).empty(), "a text that was let through is good");
    }
    Check(lang_file::Wide("a\xC3\xA4\xE2\x82\xAC\xF0\x9F\x98\x80") == L"a\u00E4\u20AC\xD83D\xDE00", "UTF-8");
    Check(lang_file::Wide("\xC0\x80\xED\xA0\x80\xE2\x82") == std::wstring(7, wchar_t(0xFFFD)), "what isn't UTF-8");
}

void Checking()
{
    struct
    {
        const char* code;
        const wchar_t* english;
        const wchar_t* text;
        bool good;
    } const cases[] = {
        { "de", L"%1 of %2", L"%2 von %1", true },
        { "de", L"%1 of %2", L"%1 von", false },
        { "de", L"%1", L"%1 %2", false },
        { "de", L"%1%%", L"%1 %%", true },
        { "de", L"%1%%", L"%1 %", false },
        { "de", L"%d nits", L"%d Nits", true },
        { "de", L"%d nits", L"%s Nits", false },
        { "de", L"&Quit", L"&Beenden", true },
        { "de", L"&Quit", L"Beenden", true },
        { "de", L"&Quit", L"&Be&enden", false },
        { "de", L"Quit", L"&Beenden", false },
        { "de", L"R&&D", L"F&&E", true },
        { "de", L"%1 a|%1 b", L"%1 a|%1 b", true },
        { "de", L"%1 a|%1 b", L"Ein a|%1 b", true },
        { "de", L"%1 a|%1 b", L"%1 a|Viele b", false },
        { "de", L"%1 a|%1 b", L"%1 a|%1 b|%1 c", false },
        { "ru", L"%1 a|%1 b", L"Ein a|%1 b|%1 c", false }, // (its first form is for 21 too)
        { "fr", L"%1 a|%1 b", L"Un a|%1 b", false },       // (... and here for 0)
        { "ru", L"%1 a|%1 b", L"%1 a|%1 b|%1 c", true },
        { "ru", L"%1 a|%1 b", L"%1 a|%1 b", false },
        { "ja", L"%1 a|%1 b", L"%1 a", true },
        { "ja", L"%1 a|%1 b", L"%1 a|%1 b", false },
        { "de", L"%1 a on %2|%1 b on %2", L"Ein a|%1 b auf %2", false },
        { "de", L"a or b", L"a|b", false },
        { "de", L"verb##Open", L"\u00D6ffnen", true },
        { "de", L"100% sure %1##%1", L"%1", true },
        { "de", L"a", L"b\x01", false },
    };
    for (const auto& c : cases) {
        std::string why = lang_file::Broken(c.code, c.english, c.text);
        Check(why.empty() == c.good, std::string(c.code) + " \"" + Narrow(c.english) + "\" as \"" + Narrow(c.text) + "\": " + why);
    }
}

void Choosing()
{
    const std::vector<lang_file::Known> known = { { "de" }, { "fr" }, { "pt-BR" }, { "zh-Hans" }, { "zh-Hant" }, { "nl", false } };
    struct
    {
        std::vector<std::string> wanted;
        const char* got;
    } const cases[] = { { { "de-AT" }, "de" },
                        { { "en-US", "de-DE" }, "" },
                        { { "sv-SE", "fr-CA", "en-US" }, "fr" },
                        { { "pt-PT" }, "pt-BR" },
                        { { "zh-TW" }, "zh-Hant" },
                        { { "zh-HK" }, "zh-Hant" },
                        { { "zh-Hans-HK" }, "zh-Hans" },
                        { { "zh-SG" }, "zh-Hans" },
                        { { "zh-Hant-TW" }, "zh-Hant" },
                        { { "nl-NL", "de-DE" }, "de" }, // (Dutch isn't complete)
                        { { "nl-NL" }, "" },
                        { { "", "-", "x" }, "" },
                        { {}, "" } };
    for (const auto& c : cases)
        Check(lang_file::Match(c.wanted, known) == c.got,
              "Windows in " + (c.wanted.empty() ? std::string("nothing") : c.wanted[0]) + " gives " + lang_file::Match(c.wanted, known));
    for (const char* good : { "de", "pt-BR", "zh-Hans", "fil" })
        Check(lang_file::ValidCode(good), std::string("a code: ") + good);
    for (const char* bad : { "", "d", "de-", "-de", "de..", "de\\x", "abcdefghi", "de-DE-de-DE-de-DE" })
        Check(!lang_file::ValidCode(bad), std::string("no code: ") + bad);
}

void Packed()
{
    // One language, one text, as lang-pack would write it, and every way of cutting it short
    std::string all(sizeof(lang_file::Header) + sizeof(lang_file::Packed) + 8 + 4, 0);
    lang_file::Header h {};
    std::memcpy(h.magic, lang_file::kMagic, 8);
    h.languages = h.keys = 1;
    lang_file::Packed p {};
    std::memcpy(p.code, "de", 2);
    p.offset = uint32_t(all.size() - 4);
    p.packed = p.raw = 4;
    auto put = [&] {
        std::memcpy(all.data(), &h, sizeof(h));
        std::memcpy(all.data() + sizeof(h), &p, sizeof(p));
    };
    put();
    Check(lang_file::Open(all.data(), all.size()).count == 1, "the packed languages");
    for (size_t size = 0; size < all.size(); size++)
        Check(lang_file::Open(all.data(), size).count == 0, "packed languages cut short");
    p.offset = 0xFFFFFFFF;
    put();
    Check(lang_file::Open(all.data(), all.size()).count == 0, "an offset outside");
    p.offset = uint32_t(all.size() - 4), h.keys = 0x20000000;
    put();
    Check(lang_file::Open(all.data(), all.size()).count == 0, "too many texts");
    Check(lang_file::Open(nullptr, 0).count == 0, "none");
}

/// The files in Lightswitch/lang (where the tests run beside the source they were built from)
void Files()
{
#ifdef LANGUAGES_FOLDER
    const std::wstring folder = LANGUAGES_FOLDER;
    WIN32_FIND_DATAW found {};
    HANDLE find = FindFirstFileW((folder + L"/*.txt").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) {
        std::printf("(the language files aren't there to be checked)\n");
        return;
    }
    do {
        std::string bytes;
        if (FILE* f = _wfopen((folder + L"/" + found.cFileName).c_str(), L"rb")) {
            char part[4096];
            while (size_t n = fread(part, 1, sizeof(part), f))
                bytes.append(part, n);
            fclose(f);
        }
        std::string name = Narrow(found.cFileName);
        auto file = lang_file::Parse(bytes);
        Check(file.code + ".txt" == name, name + " says it is \"" + file.code + "\"");
        Check(!file.name.empty(), name + " has no name");
        for (const auto& p : file.problems)
            Check(false, name + ":" + std::to_string(p.line) + ": " + p.what);
    } while (FindNextFileW(find, &found));
    FindClose(find);
#endif
}

} // namespace

int LanguageTests()
{
    Lookup();
    ShownElsewhere();
    Plurals();
    Reading();
    Checking();
    Choosing();
    Packed();
    Files();
    return failures;
}
