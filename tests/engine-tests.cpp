// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Where the parts of the lighting engine meet: key colors with smart lights and scenes, and looks
 * that an earlier version changed (Lightswitch/lighting/Lighting.hpp, ReadyScenes.hpp,
 * LookAdoption.hpp). */

#include "lighting/LookAdoption.hpp"
#include "lighting/ReadyScenes.hpp"
#include "lighting/SameNames.hpp"

#include <cstdio>

namespace {

using namespace lighting;

int failed = 0;

void Check(bool ok, const char* what)
{
    if (!ok) {
        failed++;
        std::printf("FAIL: engine: %s\n", what);
    }
}

void WhereKeyColorsAre()
{
    DeviceView d;
    ZoneView z;
    z.leds = 60;
    d.backend = Backend::OpenRGB;
    Check(HasKeyColors(d, z), "a strip");
    d.backend = Backend::RazerSdk;
    Check(!HasKeyColors(d, z), "Synapse colors its devices as a whole");
    d.backend = Backend::Network;
    Check(HasKeyColors(d, z), "a smart strip");
    z.rows = 4;
    Check(!HasKeyColors(d, z), "a smart matrix shows one row in all of them");
    d.backend = Backend::Razer;
    Check(HasKeyColors(d, z), "a keyboard's rows are its own");
    d.backend = Backend::Network;
    z.rows = 1;
    z.leds = most_smart_places + 1;
    Check(!HasKeyColors(d, z), "a smart strip that is sent fewer colors than it has LEDs");
    z.leds = 1;
    Check(!HasKeyColors(d, z), "one lamp");
}

void BackFromAScene()
{
    using namespace ready_scenes;
    const keycolors::ByZone old { { "k|led", { 0xFF0000 } } }, painted { { "k|led", { 0x00FF00 } } };
    Looks before, colors, with_keys;
    before.keys = colors.keys = old;
    before.main.color = 0x123456;
    with_keys.keys = { { "k|led", { 0x0000FF } } };
    Undo u = Taken(std::nullopt, before, {}, L"Ocean", colors, false);
    Check(Back(u, old) == before, "back to the look before");
    Looks back = Back(u, painted);
    Check(back.keys == painted && back.main == before.main, "keys painted after a scene that left them alone stay");
    u = Taken(std::nullopt, before, {}, L"Mine", with_keys, false);
    Check(Back(u, painted) == before, "a scene that changed them: the ones before it");
    u = Taken(u, with_keys, {}, L"Ocean", with_keys, false);
    Check(Back(u, with_keys.keys) == before, "also with a ready scene after that one");
}

void UndoOfADeviceUnderANewKey()
{
    using namespace ready_scenes;
    Look own;
    own.color = 0x445566;
    Looks before, scene;
    before.zones = { { "razer|1|led", own }, { "razer|12|led", Look {} } };
    before.keys = scene.keys = { { "razer|1|led", { 0xFF0000 } } };
    Undo u = Taken(std::nullopt, before, {}, L"Ocean", scene, false);
    MoveKey(u, "razer|1", "razer|2");
    Check(u.before.zones == std::map<std::string, Look> { { "razer|12|led", Look {} }, { "razer|2|led", own } }, "its look before the scene, under its new key");
    Check(u.before.keys == u.after.keys && u.before.keys.count("razer|2|led") && u.before.keys.size() == 1, "and its key colors");
    MoveKey(u, "razer|2", {});
    Check(u.before.zones.size() == 1 && u.before.keys.empty() && u.after.keys.empty(), "one that was forgotten isn't brought back");
}

void LooksFromEarlierVersions()
{
    using adoption::FollowsMain;
    Look main, level = main;
    main.color = level.color = 0x336699;
    level.brightness = 20;
    Check(FollowsMain(main, level) && FollowsMain(main, main), "the main look at the level of the device's own keys");
    Look own = level;
    own.color = 0xFF0000;
    Check(!FollowsMain(main, own), "a color somebody chose in a version that doesn't know the mark is his own");
    own = level;
    own.effect = Effect::Rainbow;
    Check(!FollowsMain(main, own), "and so is an effect");
}

void DevicesOfOneName()
{
    auto device = [](const char* key, const wchar_t* name) {
        DeviceView d;
        d.key = key;
        d.name = name;
        return d;
    };
    std::vector<DeviceView> list { device("m|3", L"Memory"), device("m|1", L"MEMORY"), device("k", L"Keyboard"), device("m|2", L"Memory") };
    TellApart(list);
    Check(list[0].name == L"Memory (3)" && list[1].name == L"MEMORY (1)" && list[2].name == L"Keyboard" && list[3].name == L"Memory (2)",
          "devices of one name are numbered by their keys, in any order found");
    DeviceView board = device("b", L"Board");
    for (auto [whole, name] : { std::pair { "h1", L"Fan 1" }, { "h1", L"Fan 2" }, { "h2", L"Fan 1" }, { "", L"Fan 1" } }) {
        ZoneView z;
        z.name = name;
        z.whole = whole;
        z.whole_name = std::string(whole) == "h1" ? L"Header 1" : L"Header 2";
        board.zones.push_back(z);
    }
    std::vector<DeviceView> split { board };
    TellApart(split);
    const auto& zones = split[0].zones;
    Check(zones[0].name == L"Fan 1 · Header 1" && zones[1].name == L"Fan 2" && zones[2].name == L"Fan 1 · Header 2" && zones[3].name == L"Fan 1",
          "parts of one name on two headers say which header");
    std::vector<DeviceView> nameless { device("a", L""), device("b", L"") };
    TellApart(nameless);
    Check(nameless[0].name.empty(), "no name, no number");
    Check(NumberAt(L"Memory (12)") == 6 && NumberAt(L"Memory") == 6 && NumberAt(L"Desk (left)") == 11 && NumberAt(L"()") == 2 && NumberAt(L"A ()") == 4
              && NumberAt(L"") == 0,
          "where a name's number starts");
}

} // namespace

int EngineTests()
{
    DevicesOfOneName();
    WhereKeyColorsAre();
    BackFromAScene();
    UndoOfADeviceUnderANewKey();
    LooksFromEarlierVersions();
    return failed;
}
