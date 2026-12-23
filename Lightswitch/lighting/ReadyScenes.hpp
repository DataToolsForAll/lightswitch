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
#include "KeyColors.hpp"
#include "Lighting.hpp"

#include <algorithm>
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
    const wchar_t* english; ///< its name in English: scripts keep working in another language
    std::wstring name;      ///< in the language in use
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
        { L"warm-white", L"Warm white", T(L"Warm white"), look(85, 0xFFB066) },
        { L"focus", L"Focus (cool white)", T(L"Focus (cool white)"), look(100, 0xE6F0FF) },
        { L"evening", L"Evening", T(L"Evening"), look(45, 0xFF7A1E) },
        { L"night", L"Night (dim red)", T(L"Night (dim red)"), look(18, 0xFF0800) },
        { L"ocean", L"Ocean", T(L"Ocean"), look(75, 0x0038FF, Effect::Gradient, 0x00E6C8) },
        { L"forest", L"Forest", T(L"Forest"), look(65, 0x0A9A28, Effect::Gradient, 0xB4DC00) },
        { L"sunset", L"Sunset", T(L"Sunset"), look(80, 0xFF6A00, Effect::Gradient, 0xC8006E) },
        { L"neon", L"Neon", T(L"Neon"), look(100, 0xFF0096, Effect::Gradient, 0x00C8FF) },
        { L"rainbow", L"Rainbow", T(L"Rainbow"), look(80, 0xFFFFFF, Effect::Rainbow, 0xFF0000, 35) },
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
inline std::wstring ByName(const std::vector<std::wstring>& saved, const std::wstring& typed, const std::vector<Scene>& ready = All())
{
    for (const auto& s : saved)
        if (_wcsicmp(s.c_str(), typed.c_str()) == 0)
            return s;
    for (const Scene& s : ready)
        if (_wcsicmp(s.name.c_str(), typed.c_str()) == 0 || _wcsicmp(s.id, typed.c_str()) == 0 || _wcsicmp(s.english, typed.c_str()) == 0)
            return Reference(s);
    return {};
}

/// The name offered for a copy: a ready scene's own while no saved scene has it, else "… copy",
/// "… copy 2" and so on, never one that is taken. A long name is cut so that the ending fits (a
/// name has 60 characters at most; cut at its end it would be the first scene's name again).
inline std::wstring CopyName(const std::vector<std::wstring>& saved, const std::wstring& from)
{
    constexpr size_t kLongest = 60;
    auto taken = [&saved](const std::wstring& name) {
        for (const auto& s : saved)
            if (_wcsicmp(s.c_str(), name.c_str()) == 0)
                return true;
        return false;
    };
    const auto ready = Find(from);
    if (ready && !taken(ready->name))
        return ready->name;
    const std::wstring whole = ready ? ready->name : from;
    std::wstring name;
    for (size_t n = 1; n <= saved.size() + 1; n++) {
        auto of = [n](const std::wstring& base) {
            return n == 1 ? lang::Fill(T(L"%1 copy"), { base }) : lang::Fill(T(L"%1 copy %2"), { base, std::to_wstring(n) });
        };
        std::wstring base = whole;
        name = of(base);
        if (name.size() > kLongest) {
            base.resize(base.size() - std::min(base.size(), name.size() - kLongest));
            // (not between the two halves of a character such as an emoji, nor after a space)
            while (!base.empty() && ((base.back() >= 0xD800 && base.back() < 0xDC00) || base.back() == L' '))
                base.pop_back();
            name = of(base);
        }
        if (!taken(name))
            break;
    }
    return name;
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

/// Which of `names` (not empty) comes after (+1) or before (-1) the scene that came on last
inline size_t StepFrom(const std::vector<std::wstring>& names, const std::wstring& last, int direction)
{
    const size_t n = names.size();
    for (size_t i = 0; i < n; i++)
        if (_wcsicmp(names[i].c_str(), last.c_str()) == 0)
            return direction > 0 ? (i + 1) % n : (i + n - 1) % n;
    // The first step starts at either end of the list
    return direction > 0 ? 0 : n - 1;
}

//---------------------------------------------------------------------------------------------
// The way back

/// Every look there is: the main one, the groups' and the zones' own, and the colors of single keys
struct Looks
{
    Look main;
    std::array<std::optional<Look>, GroupCount> groups;
    std::map<std::string, Look> zones;
    keycolors::ByZone keys;
    bool operator==(const Looks&) const = default;
};

/// The switches a scene that holds them too has replaced
struct Switches
{
    bool master = false;
    std::map<std::string, bool> devices, zones;
    std::map<std::string, std::wstring> modes; ///< built-in modes

    /// Whether they are still as `these` (a device found since doesn't count)
    bool Still(const Switches& these) const
    {
        auto same = [](const auto& a, const auto& b) {
            return std::all_of(b.begin(), b.end(), [&a](const auto& e) {
                auto at = a.find(e.first);
                return at != a.end() && at->second == e.second;
            });
        };
        return master == these.master && same(devices, these.devices) && same(zones, these.zones) && same(modes, these.modes);
    }
};

/// The switches the way back sets: those the scene changed. One the scene named that wasn't there before is off again.
inline std::map<std::string, bool> SwitchesBack(const std::map<std::string, bool>& before, const std::map<std::string, bool>& after)
{
    std::map<std::string, bool> back;
    for (const auto& [k, on] : after) {
        auto at = before.find(k);
        if (const bool was = at != before.end() && at->second; was != on)
            back[k] = was;
    }
    return back;
}

/// What a scene replaced. Trying several in a row keeps the look from before
/// the first; a look changed by hand in between is one to come back to, and is taken instead.
struct Undo
{
    std::wstring scene; ///< the one applied last, for the menu
    Looks before;
    std::array<bool, GroupCount> adopted {}; ///< (of `before`: see LookAdoption.hpp)
    Looks after;                             ///< what that scene set
    bool turned_on = false;                  ///< the lights were off, and it switched them on
    std::optional<std::pair<Switches, Switches>> switched; ///< before and after, for a scene with the switches too
};

inline Undo Taken(const std::optional<Undo>& earlier, const Looks& now, const std::array<bool, GroupCount>& adopted, const std::wstring& scene,
                  const Looks& after, bool turns_on, const Switches& switches_now = {}, const Switches* switches_after = nullptr)
{
    if (earlier && earlier->after == now && (!earlier->switched || switches_now.Still(earlier->switched->second))) {
        Undo u = *earlier;
        u.scene = scene;
        u.after = after;
        u.turned_on = u.turned_on || turns_on;
        if (switches_after && u.switched)
            u.switched->second = *switches_after;
        else if (switches_after)
            u.switched.emplace(switches_now, *switches_after);
        if (u.switched) { // (then the master switch is among them)
            if (!earlier->switched && earlier->turned_on)
                u.switched->first.master = false;
            if (turns_on)
                u.switched->second.master = true;
            u.turned_on = false;
        }
        return u;
    }
    Undo u { scene, now, adopted, after, turns_on, std::nullopt };
    if (switches_after)
        u.switched.emplace(switches_now, *switches_after);
    return u;
}

/// What Undo brings back. Key colors only where the scene changed them: those that were painted
/// since stay (`keys`: the ones there are now), as the scene had nothing to do with them.
inline Looks Back(const Undo& undo, const keycolors::ByZone& keys)
{
    Looks to = undo.before;
    if (undo.after.keys == undo.before.keys)
        to.keys = keys;
    return to;
}

/// A device goes by another key now (`to`; empty: it is forgotten): its looks in the way back too, or
/// Undo would take away the ones it has and store those of a key that is gone
inline void MoveKey(Undo& undo, const std::string& from, const std::string& to)
{
    const std::string prefix = from + "|";
    for (Looks* looks : { &undo.before, &undo.after }) {
        std::map<std::string, Look> moved;
        for (auto it = looks->zones.lower_bound(prefix); it != looks->zones.end() && it->first.compare(0, prefix.size(), prefix) == 0;) {
            if (!to.empty())
                moved.emplace(to + it->first.substr(from.size()), it->second);
            it = looks->zones.erase(it);
        }
        looks->zones.insert(moved.begin(), moved.end());
        keycolors::MoveKey(looks->keys, from, to);
    }
    if (!undo.switched)
        return;
    auto move = [&](auto& map) {
        for (const auto& [key, value] : std::exchange(map, {}))
            if (key != from && key.compare(0, prefix.size(), prefix) != 0)
                map.emplace(key, value);
            else if (!to.empty())
                map[to + key.substr(from.size())] = value;
    };
    for (Switches* s : { &undo.switched->first, &undo.switched->second }) {
        move(s->devices);
        move(s->zones);
        move(s->modes);
    }
}

/// Every look of the engine `m` set to these and stored, with its mutex held. It takes the engine as
/// it comes, and names no switch of a device or zone: a test applies it to one that has none.
void SetLooks(auto& m, const Looks& to, const std::array<bool, GroupCount>& adopted)
{
    m.global = to.main;
    m.SaveLook();
    for (int g = 0; g < GroupCount; g++) {
        if (m.group_look[g] != to.groups[g]) {
            m.group_look[g] = to.groups[g];
            m.SaveGroupLook(Group(g));
        }
    }
    for (int g = 0; g < GroupCount; g++)
        m.group_adopted[g] = adopted[g] && to.groups[g];
    m.SaveAdoptedGroups();
    std::vector<std::string> dropped;
    for (const auto& [k, l] : m.zone_look)
        if (!to.zones.count(k))
            dropped.push_back(k);
    for (const auto& k : dropped) {
        m.zone_look.erase(k);
        m.SaveZoneLook(k);
    }
    for (const auto& [k, l] : to.zones) {
        m.zone_look[k] = l;
        m.SaveZoneLook(k);
    }
    if (m.key_colors != to.keys)
        m.SetKeyColorsLocked(to.keys);
}

} // namespace lighting::ready_scenes

#endif // READYSCENES_HPP_
