// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "UiText.h"

#include "WinSdk.h"

#include <atomic>

namespace ui_text {

static std::atomic<Translator> translate { nullptr };

void SetTranslator(Translator translator)
{
    translate.store(translator);
}

std::wstring_view View(unsigned id)
{
    // LoadStringW's documented read-only mode: a buffer size of 0 makes it store a pointer to
    // the resource's own characters (which are not NUL-terminated) and return their count.
    const wchar_t* chars = nullptr;
    int count = LoadStringW(GetModuleHandleW(nullptr), id, reinterpret_cast<wchar_t*>(&chars), 0);
    if (count <= 0 || chars == nullptr)
        return {};
    std::wstring_view text { chars, size_t(count) };
    Translator to = translate.load();
    return to ? to(text) : text;
}

std::wstring WithNumber(unsigned id, int number)
{
    // Not printf: the text may come from a translator's file
    std::wstring_view pattern = View(id);
    std::wstring out;
    for (size_t i = 0; i < pattern.size(); i++) {
        wchar_t next = pattern[i] == L'%' && i + 1 < pattern.size() ? pattern[i + 1] : L'\0';
        if (next == L'd')
            out += std::to_wstring(number), i++;
        else if (next == L'%')
            out += L'%', i++;
        else
            out += pattern[i];
    }
    return out;
}

} // namespace ui_text
