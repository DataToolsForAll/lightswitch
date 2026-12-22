// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// One version's half of the settings test (see run.sh): linked with that version's own settings,
// lighting and scene code, so what it writes and reads is what that version writes and reads. The
// same file is built for every version; what a version doesn't have is left out by the HAS_
// macros that run.sh finds in its headers.
//
// Works on a private registry hive file (the environment's LS_HIVE) and nowhere else. The
// lighting engine is made without its threads (see patch.py), so no device is looked for.
//
//   fill            the settings a user of everything this version has would have
//   change          a few of them changed
//   dump            what this version reads, one "name<Tab>value" a line, "#has<Tab>name" for
//                   each kind it knows
//   load            the engine made and destroyed again, as a run of the program does
//   raw             every stored value: "key\name<Tab>type:hex"
//   put K N T V     stores one value: dword, sz or binary
//   export FILE, import FILE
#include "WinSdk.h"

#include "HdrPrograms.hpp"
#include "SceneTimes.hpp"
#include "Settings.hpp"
#include "lighting/Lighting.hpp"

#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

// Added to Lighting.cpp and SettingsFile.cpp by patch.py
namespace lighting {
struct TestState
{
    std::map<std::string, std::string> values;
    std::vector<std::string> has;
};
extern std::function<TestState()> test_state;
extern std::function<void(const DeviceView&)> test_list;
}
namespace settings_file {
std::string TestExport();
std::wstring TestImport(const std::string& text);
}

HINSTANCE g_module = nullptr; // (Main.cpp, which is left out, has it)

using namespace lighting;

static std::string U8(const std::wstring& s)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    std::string r(size_t(n), 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), r.data(), n, nullptr, nullptr);
    return r;
}

static void Out(const std::string& name, const std::string& value) { printf("%s\t%s\n", name.c_str(), value.c_str()); }
static void Out(const std::string& name, const std::wstring& value) { Out(name, U8(value)); }
static void Out(const std::string& name, long long value) { Out(name, std::to_string(value)); }

/// A PC's devices, as OpenRGB would list them. Nothing here is a real one.
static std::vector<DeviceView> Devices()
{
    std::vector<DeviceView> all;
    auto add = [&](const char* key, const wchar_t* name, Group group, std::vector<std::pair<const char*, unsigned>> zones) {
        DeviceView d;
        d.key = key;
        d.name = name;
        d.group = group;
        d.modes = { L"Direct", L"Rainbow Wave", L"Off" };
        for (auto [zone, leds] : zones) {
            ZoneView z;
            z.key = d.key + "|" + zone;
            z.name = std::wstring(zone, zone + strlen(zone));
            z.group = group;
            z.leds = leds;
            z.resizable = z.splittable = leds > 60;
            d.zones.push_back(z);
        }
        all.push_back(d);
    };
    add("orgb|Made-up Board X|MUB-0001|", L"Made-up Board X", Group::Motherboard, { { "Header 1", 120 }, { "Header 2", 90 }, { "Logo", 1 } });
    add("orgb|Memory \\ 1|DDR5=[0]|", L"Memory \\ 1", Group::Memory, { { "Stick", 8 } });
    add("orgb|Gr\xC3\xA4" "fikkarte|PCI|", L"Gr\u00E4fikkarte", Group::Graphics, { { "Side", 24 } });
    add("orgb|Keyboard|usb\\vid_0001&pid_0002|", L"Keyboard", Group::Keyboard, { { "Keys", 132 } });
    add("orgb|Off one|SN-2|", L"Off one", Group::Mouse, { { "Wheel", 1 } });
    return all;
}

static Look MakeLook(int n, Effect e)
{
    Look l;
    l.brightness = (n * 13) % 101;
    l.color = uint32_t(0x123456 + n * 0x010307) & 0xFFFFFF;
    l.effect = e;
    l.speed = 1 + (n * 17) % 100;
    l.color2 = uint32_t(0xFEDCBA - n * 0x030201) & 0xFFFFFF;
    return l;
}

/// An effect by a running number, never Off (which is stored as brightness 0)
static Effect EffectAt(int n)
{
    int e = n % int(Effect::Count);
    return e == int(Effect::Off) ? Effect::Static : Effect(e);
}

static void Dword(const wchar_t* key, const wchar_t* name, DWORD v)
{
    RegSetKeyValueW(settings::UserHive(), key, name, REG_DWORD, &v, sizeof(v));
}

static const wchar_t* const kHotkeys[] = { L"HotkeyLightingOnOff", L"HotkeyHdrOnOff",  L"HotkeyNextScene", L"HotkeyPreviousScene",
                                           L"HotkeyBrighter",      L"HotkeyDimmer",    L"HotkeyMicMute" };
static const wchar_t kRoot[] = L"Software\\Lightswitch";

/// The program's own settings; `n` makes one set differ from the next
static void FillProgram(int n)
{
    using namespace settings;
    bool odd = n % 2 != 0;
    SetLinkDisplays(odd);
    SetBacklightInHdr(odd);
    SetAutoDark(!odd);
    SetGuideShown();
#ifdef HAS_SetAudioTray
    SetAudioTray(odd);
    SetAudioRemember(!odd);
    SetMicMuteLight(3 + n);
    for (int flow = 0; flow < 2; flow++)
        for (int role = 0; role < 2; role++)
            SetAudioChoices(flow, role, { L"{0.0." + std::to_wstring(flow) + L".00000000}.{made-up-" + std::to_wstring(role * 10 + n) + L"}",
                                          L"{0.0.0.00000000}.{second one, \u6E2C\u8A66}" });
    SetAudioVolumes({ { L"{0.0.0.00000000}.{made-up-1}", 10 + n }, { L"{0.0.0.00000000}.{made-up-2}", 100 } });
    SetAudioFolded(unsigned(n) & 7u);
    SetLightingTray(odd);
#endif
#ifdef HAS_SetAudioPicked
    const std::wstring picked[2][2] = { { L"{0.0.0.00000000}.{made-up-1" + std::to_wstring(n) + L"}", L"" },
                                        { L"", L"{0.0.1.00000000}.{made-up-3}" } };
    SetAudioPicked(picked);
#endif
    for (size_t i = 0; i < std::size(kHotkeys); i++)
        Dword(kRoot, kHotkeys[i], DWORD(0x0600 + 0x41 + i + size_t(n)));
    hdr_programs::Save({ L"game" + std::to_wstring(n) + L".exe", L"Spiel \u00E4 \u6E2C.exe" });

    std::vector<scene_times::Rule> rules(3);
    rules[0].minute = 0;
    rules[0].scene = L"Evening \u6E2C\u8A66";
    rules[1].minute = 1439;
    rules[1].scene = L"A scene, with = and | and \\";
    rules[2].minute = 600 + n;
    rules[2].scene = L"Evening \u6E2C\u8A66";
#ifdef HAS_Trigger
    using scene_times::Trigger;
    rules[1].output = L"{0.0.0.00000000}.{made-up-1}";
    rules[1].input = L"{0.0.1.00000000}.{made-up-3}";
    for (Trigger t : { Trigger::ProgramStarts, Trigger::ProgramCloses, Trigger::Locked, Trigger::Unlocked, Trigger::DeviceConnects }) {
        scene_times::Rule r;
        r.trigger = t;
        r.scene = L"Evening \u6E2C\u8A66";
        if (t == Trigger::ProgramStarts || t == Trigger::ProgramCloses)
            r.what = L"game" + std::to_wstring(n) + L".exe";
        if (t == Trigger::DeviceConnects)
            r.what = L"{0.0.0.00000000}.{made-up-2}";
        if (t == Trigger::Unlocked)
            r.output = L"{0.0.0.00000000}.{made-up-2}";
        rules.push_back(r);
    }
#endif
    scene_times::Save(rules);
}

static void ListDevices()
{
    for (const auto& d : Devices())
        test_list(d);
}

static void FillLighting(int n)
{
    Engine e(nullptr, 0, true);
    ListDevices();
    auto devices = Devices();
    // The first look differs from every group's: a group look equal to it may be dropped as doubled
    e.SetLook(MakeLook(1 + n, Effect::Gradient));
    for (int g = 0; g < GroupCount; g++)
        if (g % 4 != 3)
            e.SetGroupLook(Group(g), MakeLook(2 + n + g, EffectAt(g)));
    for (int s = 0; s < custom_color_count; s++)
        e.SetCustomColor(s, s % 3 == 2 ? std::nullopt : std::optional<uint32_t>(0x102030u * unsigned(s + 1) + unsigned(n)));
    e.SetColorPalette(2);
#ifdef HAS_SetHeatRange
    e.SetHeatRange({ 35 + n, 81 + n });
    e.SetHeatSource(HeatSource::Cpu);
#endif
    for (size_t i = 0; i < devices.size(); i++)
        e.SetDeviceOn(devices[i].key, i + 1 != devices.size());
    e.SetZoneOn(devices[0].zones[2].key, false);
    e.SetDeviceMode(devices[2].key, 1);
    e.ResizeZone(devices[0].zones[0].key, 100 + unsigned(n));
    e.SetZoneSplit(devices[0].zones[1].key,
                   { { L"Front fan", 20, Group::FansStrips }, { L"Pump, \u6E2C;|", 16 + unsigned(n), Group::Cooling } });
    int look = 30 + n;
    for (const auto& d : devices)
        for (const auto& z : d.zones)
            e.SetZoneLook(z.key, MakeLook(look, EffectAt(look))), look++;
    e.SetRazerViaOpenRGB(n % 2 == 0);
    e.SetScreenBacklight(40 + n);
    screen::Settings s = e.GetScreen();
    s.mode = screen::Mode::Stats;
    s.rotation = screen::Rotation::UpsideDown;
    s.picture = L"C:\\Pictures\\made up \u6E2C.gif";
    s.background = L"C:\\Pictures\\back.png";
    s.background_crop = { 10.5, 20.25, 300.0 + n, 1200.0 };
    s.stats.tiles = { screen::StatsTile::Gpu, screen::StatsTile::Clock, screen::StatsTile::Network };
    s.stats.fahrenheit = true;
    s.stats.clock = screen::ClockFormat::Hours24;
    s.stats.accent = 0x33AAFFu + unsigned(n);
    e.SetScreen(s);
    e.SetMaster(true);
    e.SavePreset(L"Evening \u6E2C\u8A66");
    e.SetGroupLook(Group::Memory, std::nullopt);
    e.SetDeviceOn(devices[1].key, false);
    e.SavePreset(L"A scene, with = and | and \\");
    e.ApplyPreset(L"Evening \u6E2C\u8A66");
    e.SetMaster(n % 2 == 0);
}

static void Dump()
{
    for (const char* kind : { "program", "hotkey", "hdr-programs", "scene-times" })
        Out("#has", std::string(kind));
    using namespace settings;
    Out("program/LinkDisplays", GetLinkDisplays());
    Out("program/BacklightInHdr", GetBacklightInHdr());
    Out("program/AutoDark", GetAutoDark());
    Out("program/GuideShown", GetGuideShown());
#ifdef HAS_SetAudioTray
    Out("#has", std::string("audio"));
    Out("audio/Tray", GetAudioTray());
    Out("audio/Remember", GetAudioRemember());
    Out("audio/MicMuteLight", GetMicMuteLight());
    for (int flow = 0; flow < 2; flow++)
        for (int role = 0; role < 2; role++) {
            int i = 0;
            for (const auto& id : GetAudioChoices(flow, role))
                Out("audio/Choice " + std::to_string(flow) + std::to_string(role) + " " + std::to_string(i++), id);
        }
    for (const auto& [id, volume] : GetAudioVolumes())
        Out("audio/Volume " + U8(id), volume);
    Out("audio/Folded", GetAudioFolded());
    Out("audio/LightingTray", GetLightingTray());
#endif
#ifdef HAS_SetAudioPicked
    Out("#has", std::string("audio-picked"));
    std::wstring picked[2][2];
    Out("audio-picked/stored", GetAudioPicked(picked));
    for (int i = 0; i < 4; i++)
        Out("audio-picked/" + std::to_string(i), picked[i / 2][i % 2]);
#endif
    for (const wchar_t* name : kHotkeys) {
        DWORD v = 0, size = sizeof(v);
        if (RegGetValueW(UserHive(), kRoot, name, RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS)
            Out("hotkey/" + U8(name), (long long)(v));
    }
    int i = 0;
    for (const auto& name : hdr_programs::Load())
        Out("hdr-programs/" + std::to_string(i++), name);
#ifdef HAS_Trigger
    Out("#has", std::string("scene-events"));
#endif
    for (const auto& r : scene_times::Load()) {
#ifdef HAS_Trigger
        if (r.trigger != scene_times::Trigger::Time) {
            Out("scene-events/" + std::to_string(int(r.trigger)) + " " + U8(r.what), r.scene + L" > " + r.output + L" > " + r.input);
            continue;
        }
        if (!r.output.empty() || !r.input.empty())
            Out("scene-events/devices at " + std::to_string(r.minute), r.output + L" > " + r.input);
#endif
        Out("scene-times/" + std::to_string(r.minute), r.scene);
    }

    Engine e(nullptr, 0, true);
    auto state = test_state();
    for (const auto& kind : state.has)
        Out("#has", kind);
    for (const auto& [name, value] : state.values)
        Out(name, value);
    Out("#has", std::string("scene"));
    // Each scene applied as this version understands it (the private hive is a copy: see run.sh)
    ListDevices();
    for (const auto& name : e.ListPresets()) {
        Out("scene/" + U8(name), e.ApplyPreset(name));
        for (const auto& [k, v] : test_state().values)
            if (k.rfind("look", 0) == 0 || k.rfind("switch", 0) == 0 || k.rfind("mode", 0) == 0)
                Out("scene/" + U8(name) + "/" + k, v);
    }
}

static void Raw(HKEY key, const std::wstring& path)
{
    std::vector<wchar_t> name(16400);
    std::vector<BYTE> data(1 << 20);
    for (DWORD i = 0;; i++) {
        DWORD n = DWORD(name.size()), size = DWORD(data.size()), type = 0;
        if (RegEnumValueW(key, i, name.data(), &n, nullptr, &type, data.data(), &size) != ERROR_SUCCESS)
            break;
        std::string hex = std::to_string(type) + ":";
        for (DWORD b = 0; b < size; b++) {
            char t[3];
            snprintf(t, 3, "%02x", data[b]);
            hex += t;
        }
        Out(U8(path + L"\\" + std::wstring(name.data(), n)), hex);
    }
    for (DWORD i = 0;; i++) {
        DWORD n = DWORD(name.size());
        if (RegEnumKeyExW(key, i, name.data(), &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        std::wstring child(name.data(), n);
        HKEY sub;
        if (RegOpenKeyExW(key, child.c_str(), 0, KEY_READ, &sub) == ERROR_SUCCESS) {
            Raw(sub, path + L"\\" + child);
            RegCloseKey(sub);
        }
    }
}

int wmain(int argc, wchar_t** argv)
{
    std::wstring what = argc > 1 ? argv[1] : L"";
    if (what == L"fill") {
        FillProgram(1);
        FillLighting(0);
    } else if (what == L"change") {
        FillProgram(2);
        FillLighting(3);
    } else if (what == L"load") {
        Engine e(nullptr, 0, true);
    } else if (what == L"dump") {
        Dump();
    } else if (what == L"raw") {
        HKEY key;
        if (RegOpenKeyExW(settings::UserHive(), kRoot, 0, KEY_READ, &key) == ERROR_SUCCESS)
            Raw(key, L"");
    } else if (what == L"put" && argc == 6) {
        std::wstring key = std::wstring(kRoot) + argv[2], type = argv[4], v = argv[5];
        if (type == L"dword")
            Dword(key.c_str(), argv[3], DWORD(wcstoul(v.c_str(), nullptr, 0)));
        else
            RegSetKeyValueW(settings::UserHive(), key.c_str(), argv[3], type == L"sz" ? REG_SZ : REG_BINARY, v.c_str(),
                            DWORD((v.size() + (type == L"sz")) * sizeof(wchar_t)));
    } else if (what == L"export" && argc == 3) {
        std::string text = settings_file::TestExport();
        FILE* f = _wfopen(argv[2], L"wb");
        fwrite(text.data(), 1, text.size(), f);
        fclose(f);
    } else if (what == L"import" && argc == 3) {
        std::string text;
        FILE* f = _wfopen(argv[2], L"rb");
        for (int c; (c = fgetc(f)) != EOF;)
            text += char(c);
        fclose(f);
        std::wstring problem = settings_file::TestImport(text);
        if (!problem.empty()) {
            printf("%s\n", U8(problem).c_str());
            return 1;
        }
    } else {
        return 2;
    }
    fflush(stdout);
    return 0;
}
