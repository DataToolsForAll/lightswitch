// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef SCENEHOTKEYS_HPP_
#define SCENEHOTKEYS_HPP_

/**
 * The scenes that have a keyboard shortcut of their own (at most eight; chosen in the Hotkeys
 * window), as they are stored: one text for each, the shortcut in the hotkey control's form as
 * four hex digits, a space, and the scene (a saved one's name, or a ready one's reference). Value
 * "SceneHotkeys" under the settings key, which 0.11.1 neither reads nor changes, and carries along
 * in its exports.
 */
#include "lighting/SceneNames.hpp"

#include "WinSdk.h"

#include "lighting/ReadyScenes.hpp"

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

namespace scene_hotkeys {

constexpr size_t most = 8;

struct Entry
{
    WORD key = 0;
    std::wstring scene;
    bool operator==(const Entry&) const = default;
};

inline bool Same(const std::wstring& a, const std::wstring& b)
{
    return scene_names::Same(a, b); // (as the scenes' names compare)
}

inline std::vector<std::wstring> ToStored(const std::vector<Entry>& entries)
{
    std::vector<std::wstring> texts;
    for (const Entry& e : entries) {
        if (!LOBYTE(e.key) || e.scene.empty() || texts.size() == most)
            continue;
        wchar_t key[8];
        swprintf(key, std::size(key), L"%04X ", unsigned(e.key));
        texts.push_back(key + e.scene);
    }
    return texts;
}

/// What can't be read is left out
template <typename Clean>
std::vector<Entry> FromStored(const std::vector<std::wstring>& texts, Clean&& clean)
{
    std::vector<Entry> entries;
    for (const std::wstring& text : texts) {
        if (entries.size() == most)
            break;
        if (text.size() < 6 || text[4] != L' ' || !std::all_of(text.begin(), text.begin() + 4, [](wchar_t c) { return iswxdigit(c) && c < 128; }))
            continue;
        Entry e;
        e.key = WORD(wcstoul(text.substr(0, 4).c_str(), nullptr, 16));
        e.scene = lighting::ready_scenes::FromStored(text.substr(5), clean);
        if (LOBYTE(e.key) && !e.scene.empty())
            entries.push_back(std::move(e));
    }
    return entries;
}

/// A scene has another name now; true when it had a shortcut
inline bool Rename(std::vector<Entry>& entries, const std::wstring& from, const std::wstring& to)
{
    bool changed = false;
    for (Entry& e : entries)
        if (Same(e.scene, from) && e.scene != to) {
            e.scene = to;
            changed = true;
        }
    return changed;
}

/// A scene is gone: its shortcuts are free; true when it had any
inline bool Forget(std::vector<Entry>& entries, const std::wstring& scene)
{
    return std::erase_if(entries, [&](const Entry& e) { return Same(e.scene, scene); }) > 0;
}

} // namespace scene_hotkeys

#endif // SCENEHOTKEYS_HPP_
