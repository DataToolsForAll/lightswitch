// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The ready-made scenes (Lightswitch/lighting/ReadyScenes.hpp): what they set, that no saved scene
 * can be taken for one or the other way round, and the way back. */

#include "SceneTimes.hpp"
#include "lighting/ReadyScenes.hpp"

#include <cstdio>
#include <set>

namespace {

int failed = 0;

void Check(bool ok, const char* what)
{
    if (!ok) {
        failed++;
        std::printf("FAIL: ready scenes: %s\n", what);
    }
}

/// What Engine::CleanPresetName does to a name a person gives
std::wstring Clean(const std::wstring& name)
{
    std::wstring n;
    for (wchar_t c : name)
        if (c >= 0x20 && c != 0x7F)
            n += c;
    size_t a = n.find_first_not_of(L' '), b = n.find_last_not_of(L' ');
    return a == std::wstring::npos ? std::wstring() : n.substr(a, b - a + 1).substr(0, 60);
}

} // namespace

int ReadyScenesTests()
{
    using namespace lighting;
    using namespace lighting::ready_scenes;
    const auto all = All();

    Check(all.size() >= 8 && all.size() <= 0x20, "about eight, and no more than the menu has numbers for");
    std::set<std::wstring> ids, names;
    for (const Scene& s : all) {
        ids.insert(s.id);
        names.insert(s.name);
        Check(s.look.brightness > 0 && s.look.brightness <= 100 && s.look.speed >= 1 && s.look.speed <= 100 && s.look.color <= 0xFFFFFF
                  && s.look.color2 <= 0xFFFFFF,
              "looks an engine takes as they are");
        Check(s.look.effect != Effect::Off && s.look.effect != Effect::Screen && s.look.effect != Effect::Heat,
              "none dark, and none that needs a sensor or the screen's colors");
        const std::wstring ref = Reference(s);
        Check(IsReference(ref) && Find(ref) && Find(ref)->look == s.look, "found by its reference");
        Check(Clean(ref) != ref && !IsReference(Clean(ref)), "no name a person gives is a reference");
        Check(FromStored(ref, Clean) == ref && FromStored(L" " + ref, Clean) == ref, "a rule keeps the reference");
        Check(ref.find(L'\t') == std::wstring::npos && ref.size() <= 60, "and it fits a rule's line");
        // 0.11.1 writes the rule back without the mark
        Check(Resolve({}, Clean(ref)) == ref, "understood after an earlier version wrote it");
        Check(Resolve({ Clean(ref) }, Clean(ref)) == Clean(ref), "but a saved scene of that very name comes first");
        Check(Resolve({ s.name }, ref) == ref && ByName({}, s.name) == ref && ByName({}, s.id) == ref, "a saved scene of the same name doesn't hide it");
        Check(Shown(ref) != s.name && Shown(ref).find(s.name) == 0, "told apart from a saved one of the same name");
    }
    Check(ids.size() == all.size() && names.size() == all.size(), "no id or name twice");
    Check(!Find(std::wstring(1, kMark) + L"ready:gone") && Resolve({}, std::wstring(1, kMark) + L"ready:gone").empty(),
          "one from a later version: none, and no other in its place");
    Check(FromStored(L"  Day ", Clean) == L"Day" && FromStored(L"", Clean).empty() && FromStored(L"   ", Clean).empty(), "a saved scene's name as before");
    Check(Resolve({ L"Day", L"Night" }, L"NIGHT") == L"Night" && Resolve({ L"Day" }, L"Dusk").empty() && Resolve({ L"Day" }, L"").empty(),
          "saved scenes compare without case");
    Check(ByName({ L"ocean" }, L"Ocean") == L"ocean" && ByName({}, L"OCEAN") == kMark + std::wstring(L"ready:ocean") && ByName({}, L"nothing").empty(),
          "by name: the user's own comes first");
    Check(Shown(L"Day") == L"Day", "a saved scene is shown as it is");
    Check(ForStepping({ L"Day" }).size() == 1 && ForStepping({}).size() == all.size() && IsReference(ForStepping({})[0]),
          "next and previous: the user's own, or the ready ones when there are none");

    // Renaming a saved scene leaves the rules with a ready one of that name alone
    std::vector<scene_times::Rule> rules(1);
    rules[0].scene = kMark + std::wstring(L"ready:ocean");
    Check(!scene_times::RenameIn(rules, L"Ocean", L"Sea") && !scene_times::RenameIn(rules, L"ready:ocean", L"Sea"), "rules on a ready scene stay");

    // The way back
    std::array<bool, GroupCount> none {}, adopted {};
    adopted[2] = true;
    Looks mine, ocean, neon, edited;
    mine.main.color = 0x123456;
    mine.groups[2] = Look {};
    mine.zones["a|0"] = Look {};
    ocean.main = all[4].look;
    neon.main = all[7].look;
    auto u = Taken(std::nullopt, mine, adopted, L"Ocean", ocean, true);
    Check(u.before == mine && u.adopted == adopted && u.scene == L"Ocean" && u.turned_on, "the look before the scene");
    u = Taken(u, ocean, none, L"Neon", neon, false);
    Check(u.before == mine && u.adopted == adopted && u.scene == L"Neon" && u.turned_on, "trying several in a row still leads back to it");
    edited = neon;
    edited.main.brightness = 20;
    u = Taken(u, edited, none, L"Ocean", ocean, false);
    Check(u.before == edited && !u.turned_on, "a look changed by hand in between is the one to go back to");
    return failed;
}
