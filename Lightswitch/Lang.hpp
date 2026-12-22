// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LANG_HPP_
#define LANG_HPP_

/**
 * The language of what Lightswitch shows. T(L"English text") is that text in the language in use;
 * the English is the key, so a text without a translation shows in English. The argument is a plain
 * literal (tools/lang.py reads it from the source). Logs, the self-test report and stored values stay
 * English. Numbers and names go in through %1, %2... with Fill, so a translation can put them in its
 * own order.
 *
 *   T(L"Link displays")                         a text
 *   TC(L"verb", L"Open")                        a text that needs telling apart from the same English elsewhere
 *   TN(L"%1 device|%1 devices", n)              a text with a number: one form for 1, one for the rest
 *                                               (a translation has the forms its language needs)
 *   TLater(L"Lighting on / off")                marks a text in a table that is made once: it stays
 *                                               English there, and T(entry) where it is shown translates it
 *   lang::Fill(T(L"%1 of %2"), { a, b })        a text with its places filled
 *
 * A comment that starts with "lang:" on the line before a text, or behind it, goes into the language
 * files, for the translators.
 *
 * The pointer T returns stays good for as long as the program runs, also after the language has
 * changed. English costs a test of one pointer; another language a hash and a search, no memory.
 * Any thread may ask.
 */
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

// One copy of each in the program: there are hundreds of texts, and a text is looked up in nanoseconds
#ifdef _MSC_VER
#define LANG_ONE_COPY __declspec(noinline)
#else
#define LANG_ONE_COPY __attribute__((noinline))
#endif

namespace lang {

/// FNV-1a over UTF-16, one step a character
constexpr uint64_t kHashStart = 0xcbf29ce484222325u;
constexpr uint64_t Hash(const wchar_t* text, uint64_t h = kHashStart)
{
    for (; *text; text++)
        h = (h ^ uint16_t(*text)) * 0x100000001b3u;
    return h;
}

/// A language's texts, found by the hash of their English. Made whole, then only read.
struct Table
{
    struct Entry
    {
        uint64_t key;
        const wchar_t* text;
    };
    std::vector<Entry> entries; ///< by key
    std::string code;           ///< "de", "zh-Hans"

    void Sort()
    {
        std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.key < b.key; });
    }
    const wchar_t* Find(uint64_t key) const
    {
        auto it = std::lower_bound(entries.begin(), entries.end(), key, [](const Entry& e, uint64_t k) { return e.key < k; });
        return it != entries.end() && it->key == key ? it->text : nullptr;
    }
};

/// The table in use; none for English. Lang.cpp sets it.
inline std::atomic<const Table*> current { nullptr };

/// The text in the language in use, or the English
LANG_ONE_COPY inline const wchar_t* Text(const wchar_t* english)
{
    const Table* table = current.load(std::memory_order_acquire);
    if (!table)
        return english;
    const wchar_t* text = table->Find(Hash(english));
    return text ? text : english;
}

/// The same with a context (in the language files the text is "context##English")
LANG_ONE_COPY inline const wchar_t* Text(const wchar_t* context, const wchar_t* english)
{
    const Table* table = current.load(std::memory_order_acquire);
    if (!table)
        return english;
    const wchar_t* text = table->Find(Hash(english, Hash(L"##", Hash(context))));
    return text ? text : english;
}

/// Which of a language's forms of a text goes with a number: 0 for the first. (CLDR's rules for
/// whole numbers, https://www.unicode.org/cldr/charts/latest/supplemental/language_plural_rules.html,
/// facts written down here from that page.)
LANG_ONE_COPY inline int PluralForm(const std::string& code, long long number)
{
    unsigned long long n = number < 0 ? 0ull - static_cast<unsigned long long>(number) : static_cast<unsigned long long>(number);
    unsigned long long ones = n % 10, tens = n % 100;
    bool few = ones >= 2 && ones <= 4 && !(tens >= 12 && tens <= 14);
    if (code == "ja" || code == "ko" || code == "zh-Hans" || code == "zh-Hant")
        return 0;
    if (code == "fr" || code == "pt-BR")
        return n <= 1 ? 0 : 1;
    if (code == "pl")
        return n == 1 ? 0 : few ? 1 : 2;
    if (code == "ru" || code == "uk")
        return ones == 1 && tens != 11 ? 0 : few ? 1 : 2;
    return n == 1 ? 0 : 1;
}

/// How many forms a text with a number has in a language
inline int PluralForms(const std::string& code)
{
    if (code == "ja" || code == "ko" || code == "zh-Hans" || code == "zh-Hant")
        return 1;
    return code == "pl" || code == "ru" || code == "uk" ? 3 : 2;
}

/// Form number `form` of "one|few|many" (its last form where it has fewer)
LANG_ONE_COPY inline std::wstring Form(const wchar_t* forms, int form)
{
    std::wstring all = forms;
    size_t from = 0;
    for (; form > 0; form--) {
        size_t bar = all.find(L'|', from);
        if (bar == std::wstring::npos)
            break;
        from = bar + 1;
    }
    return all.substr(from, all.find(L'|', from) - from);
}

/// "%1 of %2" with its places filled; "%%" is a percent sign, anything else stays as it is
LANG_ONE_COPY inline std::wstring Fill(const wchar_t* text, std::initializer_list<std::wstring> parts)
{
    std::wstring out;
    for (const wchar_t* p = text; *p; p++) {
        if (*p == L'%' && p[1] >= L'1' && p[1] <= L'9' && size_t(p[1] - L'1') < parts.size())
            out += parts.begin()[*++p - L'1'];
        else if (*p == L'%' && p[1] == L'%')
            out += *p++;
        else
            out += *p;
    }
    return out;
}

/// The form of "one|other" that goes with `number`, still with its places
LANG_ONE_COPY inline std::wstring Counted(const wchar_t* forms, long long number)
{
    const Table* table = current.load(std::memory_order_acquire);
    const wchar_t* text = table ? table->Find(Hash(forms)) : nullptr;
    return text ? Form(text, PluralForm(table->code, number)) : Form(forms, PluralForm("en", number));
}

} // namespace lang

inline const wchar_t* T(const wchar_t* english) { return lang::Text(english); }
inline const wchar_t* TC(const wchar_t* context, const wchar_t* english) { return lang::Text(context, english); }
constexpr const wchar_t* TLater(const wchar_t* english) { return english; }

/// %1 is the number; what else the text has places for comes after it, as %2, %3...
LANG_ONE_COPY inline std::wstring TN(const wchar_t* forms, long long number) { return lang::Fill(lang::Counted(forms, number).c_str(), { std::to_wstring(number) }); }
LANG_ONE_COPY inline std::wstring TN(const wchar_t* forms, long long number, const std::wstring& second)
{
    return lang::Fill(lang::Counted(forms, number).c_str(), { std::to_wstring(number), second });
}

namespace lang {

/// "40%" as the language writes it ("40 %")
LANG_ONE_COPY inline std::wstring Percent(int number) { return Fill(T(L"%1%%"), { std::to_wstring(number) }); }

/// "a, b, c"
LANG_ONE_COPY inline std::wstring List(const std::vector<std::wstring>& texts)
{
    std::wstring out;
    for (const auto& text : texts)
        out += (out.empty() ? L"" : T(L", ")) + text; // lang: between the items of a list
    return out;
}

} // namespace lang

#endif // LANG_HPP_
