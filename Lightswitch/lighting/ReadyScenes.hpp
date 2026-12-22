// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef READYSCENES_HPP_
#define READYSCENES_HPP_

/**
 * The scenes that come with Lightswitch: colors, effect, speed and brightness, and nothing else.
 * None of them switches a device or zone on or off. They are known by an id that starts with a
 * control character: Engine::CleanPresetName takes those out of every name a person gives, so no
 * saved scene can have a ready one's id, and no ready one can stand in a saved scene's place.
 *
 * Also what goes with applying one: which scene a stored name means, and the look to go back to.
 */
#include "../Lang.hpp"
#include "Lighting.hpp"

#include <array>
#include <cwchar>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lighting::ready_scenes {

constexpr wchar_t kMark = L'\x01';
constexpr wchar_t kWord[] = L"ready:";

struct Scene
{
    const wchar_t* id; ///< never changes: rules by time and event keep it
    std::wstring name; ///< in the language in use
    Look look;
};

/// All of them, in the menu's order
inline std::vector<Scene> All()
{
    auto look = [](int brightness, uint32_t color, Effect effect = Effect::Static, uint32_t color2 = 0xFF0000, int speed = 50) {
        Look l;
        l.brightness = brightness;
        l.color = color;
        l.effect = effect;
        l.speed = speed;
        l.color2 = color2;
        return l;
    };
    return {
        { L"warm-white", T(L"Warm white"), look(85, 0xFFB066) },
        { L"focus", T(L"Focus (cool white)"), look(100, 0xE6F0FF) },
        { L"evening", T(L"Evening"), look(45, 0xFF7A1E) },
        { L"night", T(L"Night (dim red)"), look(18, 0xFF0800) },
        { L"ocean", T(L"Ocean"), look(75, 0x0038FF, Effect::Gradient, 0x00E6C8) },
        { L"forest", T(L"Forest"), look(65, 0x0A9A28, Effect::Gradient, 0xB4DC00) },
        { L"sunset", T(L"Sunset"), look(80, 0xFF6A00, Effect::Gradient, 0xC8006E) },
        { L"neon", T(L"Neon"), look(100, 0xFF0096, Effect::Gradient, 0x00C8FF) },
        { L"rainbow", T(L"Rainbow"), look(80, 0xFFFFFF, Effect::Rainbow, 0xFF0000, 35) },
    };
}

/// What stands for a ready scene where a saved scene's name would be
inline std::wstring Reference(const Scene& scene)
{
    return kMark + std::wstring(kWord) + scene.id;
}

inline bool IsReference(const std::wstring& text)
{
    return !text.empty() && text[0] == kMark;
}

inline std::optional<Scene> Find(const std::wstring& reference)
{
    if (IsReference(reference))
        for (const Scene& s : All())
            if (reference == Reference(s))
                return s;
    return std::nullopt;
}

/* A scene as a rule by time or event stores it: a saved scene's name (which is cleaned) or a
 * reference to a ready one. 0.11.1 cleans everything, so it takes a reference for the name of a
 * scene that isn't there, and applies nothing. */
template<typename Clean>
std::wstring FromStored(const std::wstring& text, Clean&& clean)
{
    size_t start = text.find_first_not_of(L' ');
    if (start != std::wstring::npos && text[start] == kMark)
        return text.substr(start);
    return clean(text);
}

/// Which scene a stored one is now: the saved scene's own spelling (names compare without case), a
/// ready scene's reference, or empty when there is none. A reference that 0.11.1 has rewritten
/// without its mark is understood too, unless a saved scene has that very name.
inline std::wstring Resolve(const std::vector<std::wstring>& saved, const std::wstring& stored)
{
    if (stored.empty())
        return {};
    if (IsReference(stored))
        return Find(stored) ? stored : std::wstring();
    for (const auto& s : saved)
        if (_wcsicmp(s.c_str(), stored.c_str()) == 0)
            return s;
    return Find(kMark + stored) ? kMark + stored : std::wstring();
}

/// The scene a person means by a name typed in: a saved one first, then a ready one by its name
/// ("Ocean"), its id ("ocean") or its English name whatever the language in use
inline std::wstring ByName(const std::vector<std::wstring>& saved, const std::wstring& typed)
{
    for (const auto& s : saved)
        if (_wcsicmp(s.c_str(), typed.c_str()) == 0)
            return s;
    for (const Scene& s : All())
        if (_wcsicmp(s.name.c_str(), typed.c_str()) == 0 || _wcsicmp(s.id, typed.c_str()) == 0)
            return Reference(s);
    return {};
}

/// How a scene is written where saved and ready ones stand in one list
inline std::wstring Shown(const std::wstring& scene)
{
    if (auto ready = Find(scene))
        return lang::Fill(T(L"%1 (ready-made)"), { ready->name });
    return scene;
}

/// The scenes the next/previous scene hotkeys go through: the saved ones, or the ready ones while
/// nothing is saved
inline std::vector<std::wstring> ForStepping(const std::vector<std::wstring>& saved)
{
    if (!saved.empty())
        return saved;
    std::vector<std::wstring> ready;
    for (const Scene& s : All())
        ready.push_back(Reference(s));
    return ready;
}

//---------------------------------------------------------------------------------------------
// The way back

/// Every look there is: the main one, the groups' and the zones' own
struct Looks
{
    Look main;
    std::array<std::optional<Look>, GroupCount> groups;
    std::map<std::string, Look> zones;
    bool operator==(const Looks&) const = default;
};

/// What a scene that sets only looks replaced. Trying several in a row keeps the look from before
/// the first; a look changed by hand in between is one to come back to, and is taken instead.
struct Undo
{
    std::wstring scene; ///< the one applied last, for the menu
    Looks before;
    std::array<bool, GroupCount> adopted {}; ///< (of `before`: see LookAdoption.hpp)
    Looks after;                             ///< what that scene set
    bool turned_on = false;                  ///< the lights were off, and it switched them on
};

inline Undo Taken(const std::optional<Undo>& earlier, const Looks& now, const std::array<bool, GroupCount>& adopted, const std::wstring& scene,
                  const Looks& after, bool turns_on)
{
    if (earlier && earlier->after == now) {
        Undo u = *earlier;
        u.scene = scene;
        u.after = after;
        u.turned_on = u.turned_on || turns_on;
        return u;
    }
    return { scene, now, adopted, after, turns_on };
}

} // namespace lighting::ready_scenes

#endif // READYSCENES_HPP_
