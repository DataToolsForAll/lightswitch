// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LANG_HPP_
#define LANG_HPP_

/**
 * The language of what Lightswitch shows. T(L"English text") is that text in the language in use;
 * the English is the key, so a text without a translation shows in English. The argument is a plain
 * literal (tools read it from the source). Logs, the self-test report and stored values stay English.
 * Numbers and names go in through %1, %2... with Fill, so a translation can put them in its own order.
 */
#include <initializer_list>
#include <string>

namespace lang {

/// The text in the language in use (English itself until there are others)
inline const wchar_t* Text(const wchar_t* english) { return english; }

/// "%1 of %2" with its places filled; "%%" is a percent sign, anything else stays as it is
inline std::wstring Fill(const wchar_t* text, std::initializer_list<std::wstring> parts)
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

} // namespace lang

inline const wchar_t* T(const wchar_t* english) { return lang::Text(english); }

#endif // LANG_HPP_
