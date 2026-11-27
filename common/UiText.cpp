// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "UiText.h"

#include "WinSdk.h"

#include <cwchar>

namespace ui_text {

std::wstring_view View(unsigned id)
{
    // LoadStringW's documented read-only mode: a buffer size of 0 makes it store a pointer to
    // the resource's own characters (which are not NUL-terminated) and return their count.
    const wchar_t* chars = nullptr;
    int count = LoadStringW(GetModuleHandleW(nullptr), id, reinterpret_cast<wchar_t*>(&chars), 0);
    if (count <= 0 || chars == nullptr)
        return {};
    return { chars, size_t(count) };
}

std::wstring WithNumber(unsigned id, int number)
{
    std::wstring pattern = Get(id);
    std::wstring out(pattern.size() + 16, L'\0');
    int written = std::swprintf(out.data(), out.size(), pattern.c_str(), number);
    out.resize(written > 0 ? size_t(written) : 0);
    return out;
}

} // namespace ui_text
