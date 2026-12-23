// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The ready-made scenes (Lightswitch/lighting/ReadyScenes.hpp): what they set, that no saved scene
 * can be taken for one or the other way round, and the way back. */

#include "SceneTimes.hpp"
#include "lighting/ReadyScenes.hpp"

#include <cstdio>
#include <set>

namespace {

/// An engine with looks and nothing else. It has no switch of a device or zone, so SetLooks wouldn't
/// even build if it touched one.
struct LooksOnly
{
    lighting::Look global;
    std::array<std::optional<lighting::Look>, lighting::GroupCount> group_look;
    std::array<bool, lighting::GroupCount> group_adopted {};
    std::map<std::string, lighting::Look> zone_look;
    lighting::keycolors::ByZone key_colors;
    std::set<std::string> zones_stored;
    int main_stored = 0, groups_stored = 0;
    void SaveLook() { main_stored++; }
    void SaveGroupLook(lighting::Group) { groups_stored++; }
    void SaveAdoptedGroups() {}
    void SaveZoneLook(const std::string& key) { zones_stored.insert(key); }
    void SetKeyColorsLocked(const lighting::keycolors::ByZone& to) { key_colors = to; }
};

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
    // Another language's names, which T would give
    std::vector<Scene> other = all;
    for (Scene& s : other)
        s.name = L"\u4E2D" + s.name;
    for (size_t i = 0; i < all.size(); i++)
        Check(ByName({}, other[i].name, other) == Reference(all[i]) && ByName({}, all[i].english, other) == Reference(all[i]),
              "in another language, by its name there and by the English one a script has");

    // The names offered for copies
    const std::wstring ocean_ref = kMark + std::wstring(L"ready:ocean"), full(60, L'a');
    Check(CopyName({}, ocean_ref) == L"Ocean", "a ready scene's own name while it is free");
    Check(CopyName({ L"OCEAN" }, ocean_ref) == L"Ocean copy", "and not when a saved scene has it");
    Check(CopyName({ L"Movie" }, L"Movie") == L"Movie copy" && CopyName({ L"Movie", L"movie COPY", L"Movie copy 2" }, L"Movie") == L"Movie copy 3", "never a taken one");
    const std::wstring of_full = CopyName({ full }, full);
    Check(of_full.size() <= 60 && Clean(of_full) == of_full && of_full.ends_with(L" copy"), "a longest name's copy isn't cut back to that name");
    Check(CopyName({ full, of_full }, full).ends_with(L" copy 2") && CopyName({ full, of_full }, full).size() <= 60, "nor the second one's");
    const std::wstring emoji = std::wstring(54, L'a') + L"\U0001F4A1" + L"aaaa", of_emoji = CopyName({ emoji }, emoji);
    Check(of_emoji == std::wstring(54, L'a') + L" copy", "no half of an emoji is left");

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

    // Set and taken back, on an engine that has no switches to touch
    LooksOnly engine;
    engine.global = mine.main;
    engine.group_look = mine.groups;
    engine.zone_look = mine.zones;
    engine.group_adopted = adopted;
    SetLooks(engine, ocean, none);
    Check(engine.global == ocean.main && !engine.group_look[2] && engine.zone_look.empty() && !engine.group_adopted[2], "a ready scene's look everywhere");
    Check(engine.main_stored == 1 && engine.groups_stored == 1 && engine.zones_stored == std::set<std::string> { "a|0" }, "and what changed is stored");
    SetLooks(engine, mine, adopted);
    Check(engine.global == mine.main && engine.group_look == mine.groups && engine.zone_look == mine.zones && engine.group_adopted == adopted,
          "Undo brings back every look there was");

    // Colors of single keys: a ready scene leaves them (the engine hands on those there are), a saved
    // scene that has some replaces them, and Undo brings the earlier ones back
    engine.key_colors["razer|k|led"] = { 0, 0xFF0000 };
    Looks with_keys = ocean, before = mine;
    before.keys = engine.key_colors;
    with_keys.keys["razer|k|led"] = { 0x00FF00 };
    Undo keyed = Taken(std::nullopt, before, adopted, L"Mine", with_keys, false);
    SetLooks(engine, with_keys, none);
    Check(engine.key_colors == with_keys.keys, "a scene's key colors");
    SetLooks(engine, keyed.before, keyed.adopted);
    Check(engine.key_colors == before.keys, "Undo brings back the key colors too");

    // The next and the previous scene, from whichever came on last
    const std::vector<std::wstring> own { L"Cinema", L"Gaming", L"Work" };
    Check(StepFrom(own, L"gaming", 1) == 2 && StepFrom(own, L"Work", 1) == 0 && StepFrom(own, L"Cinema", -1) == 2 && StepFrom(own, L"", 1) == 0
              && StepFrom(own, Reference(all[0]), -1) == 2,
          "stepping goes on from the scene that came on last, or starts at an end");

    // A scene that holds the switches too
    const Switches at_first { true, { { "a", true }, { "b", false } }, { { "a|1", true }, { "a|2", false } }, { { "b", L"Wave" } } };
    const Switches in_scene { false, { { "a", false }, { "b", false }, { "new", true } }, { { "a|1", false }, { "a|2", false } }, { { "b", L"Off" } } };
    Undo whole = Taken(std::nullopt, before, adopted, L"Mine", with_keys, false, at_first, &in_scene);
    Check(whole.switched && whole.switched->first.master && !whole.switched->second.master, "the switches of before are kept");
    Check(SwitchesBack(at_first.devices, in_scene.devices) == std::map<std::string, bool> { { "a", true }, { "new", false } },
          "only the switches the scene changed go back");
    Check(SwitchesBack(at_first.zones, in_scene.zones) == std::map<std::string, bool> { { "a|1", true } }, "the zones' too");
    Switches found = in_scene;
    found.devices["later"] = false;
    Undo then = Taken(whole, with_keys, adopted, L"Ocean", before, true, found);
    Check(then.before == before && then.switched && then.switched->first.master && then.switched->second.master && !then.turned_on,
          "a scene of colors after it: still back to before the first, a device found meanwhile or not");
    found.devices["b"] = true;
    Check(!Taken(whole, with_keys, adopted, L"Ocean", before, true, found).switched, "a switch set by hand in between is one to come back to");
    Undo lit = Taken(std::nullopt, before, adopted, L"Ocean", with_keys, true);
    lit = Taken(lit, with_keys, adopted, L"Mine", before, false, at_first, &in_scene);
    Check(lit.switched && !lit.switched->first.master && !lit.turned_on, "the lights were off before the first of the two: off again");
    ready_scenes::MoveKey(whole, "a", "z");
    Check(whole.switched->first.devices.count("z") && whole.switched->first.zones.count("z|1") && !whole.switched->first.devices.count("a")
              && whole.switched->first.devices.count("b"),
          "a device under a new key keeps its place in the way back");
    return failed;
}
