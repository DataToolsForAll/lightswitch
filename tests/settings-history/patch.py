# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Lightswitch contributors
"""patch.py <Lightswitch source folder> <out folder>

Copies of a version's Settings.cpp, Lighting.cpp and SettingsFile.cpp for the settings test:
the settings come from the hive file named by LS_HIVE, the lighting engine starts no thread (so
it looks for no device), and main.cpp can see what the engine holds. Everything else in them is
the version's own. Stops when a place it changes isn't found exactly once.
"""
import os
import re
import sys

src, out = sys.argv[1:]


def read(name):
    return open(os.path.join(src, name), encoding='utf-8').read()


def write(name, text):
    open(os.path.join(out, os.path.basename(name)), 'w', encoding='utf-8', newline='\n').write(text)


def once(text, old, new):
    if text.count(old) != 1:
        sys.exit(f'patch.py: found {text.count(old)} times, not once: {old!r}')
    return text.replace(old, new)


t = read('Settings.cpp')
a = '    static HKEY hive = [] {\n'
t = once(t, a, a + '''        { wchar_t file[MAX_PATH] = {}; HKEY key = nullptr; // (the settings test: never the user's own hive)
          GetEnvironmentVariableW(L"LS_HIVE", file, MAX_PATH);
          if (!file[0] || RegLoadAppKeyW(file, &key, KEY_ALL_ACCESS, 0, 0) != ERROR_SUCCESS) ExitProcess(77);
          return key; }
''')
write('Settings.cpp', t)

t = read('lighting/Lighting.cpp')
# (up to 0.11.1 the constructor starts them; since then the last of two does, with Impl::Start)
start = t.rindex('\nEngine::Engine(HWND')
end = t.index('\n}\n', start)
threads = 0
if '\n    void Start()\n' in t[:start]:
    t, threads = re.subn(r'\n        (?:orgb_)?thread = std::thread\(\[this\]\(\) \{ [^\n]*\}\);', '', t)
    start = t.rindex('\nEngine::Engine(HWND')
    end = t.index('\n}\n', start)
body = t[start:end]
body, more = re.subn(r'\n    impl->\w*thread\w* = std::thread\(\[this\]\(\) \{ [^\n]*\}\);', '', body)
if threads + more != 2 or 'std::thread' in body:
    sys.exit("patch.py: the engine's threads are started in another way now")
if 'options.look_only = !drive;' in t: # nothing may go to a smart light, whatever is stored
    t = once(t, 'options.look_only = !drive;', 'options.look_only = true;')
    start, end = t.rindex('\nEngine::Engine(HWND'), 0
    end = t.index('\n}\n', start)
body += '''
    auto see = [](auto* m) {
        test_list = [m](const DeviceView& d) {
            m->orgb_devices.push_back(d);
            m->orgb_whole[d.key] = d.zones;
        };
        test_state = [m] {
            TestState s;
            auto look = [](const Look& l) {
                return std::to_string(l.brightness) + " " + std::to_string(l.color) + " effect" + std::to_string(int(l.effect)) + " "
                    + std::to_string(l.speed) + " " + std::to_string(l.color2);
            };
            auto map = [&s](const std::string& kind, const auto& values, auto text) {
                s.has.push_back(kind);
                for (const auto& [k, v] : values)
                    s.values[kind + "/" + k] = text(v);
            };
            auto number = [](auto v) { return std::to_string((long long)(v)); };
            s.has.insert(s.has.end(), { "look", "group-look", "color", "palette", "screen", "razer" });
            s.values["look/main"] = look(m->global);
            for (int g = 0; g < GroupCount; g++)
                if (m->group_look[g])
                    s.values["group-look/" + Narrow(GroupId(Group(g)))] = look(*m->group_look[g]);
            map("look-zone", m->zone_look, look);
            map("switch-device", m->device_on, number);
            map("switch-zone", m->zone_on, number);
            map("leds", m->led_counts, number);
            map("mode", m->device_mode, [](const std::wstring& v) { return Narrow(v); });
            map("split", m->zone_split, [](const std::vector<SplitPart>& parts) {
                std::string t;
                for (const auto& p : parts)
                    t += Narrow(p.name) + ":" + std::to_string(p.leds) + ":" + std::to_string(int(p.group)) + " ";
                return t;
            });
            if constexpr (requires { m->key_colors; }) {
                map("key-colors", m->key_colors, [](const auto& colors) {
                    std::string t;
                    for (uint32_t c : colors)
                        t += std::to_string(c) + " ";
                    return t;
                });
            }
            if constexpr (requires { m->group_adopted; }) {
                s.has.push_back("adopted");
                for (int g = 0; g < GroupCount; g++)
                    if (m->group_adopted[g])
                        s.values["adopted/" + Narrow(GroupId(Group(g)))] = "1";
            }
            for (int i = 0; i < custom_color_count; i++)
                s.values["color/" + std::to_string(i)] = m->custom_colors[i] ? std::to_string(*m->custom_colors[i]) : "none";
            s.values["palette/row"] = std::to_string(m->color_palette);
            s.has.push_back("master");
            s.values["master/on"] = m->master ? "1" : "0";
            s.values["master/lights-out"] = m->lights_out ? "1" : "0";
            s.values["razer/own-driver"] = razer_via_openrgb ? "1" : "0";
            if constexpr (requires { m->heat_range.cool; m->heat_source; }) {
                s.has.push_back("heat");
                s.values["heat/range"] = std::to_string(m->heat_range.cool) + " " + std::to_string(m->heat_range.hot);
                s.values["heat/source"] = std::to_string(int(m->heat_source));
            }
            const auto& p = m->screen_settings;
            s.values["screen/backlight"] = std::to_string(m->screen_backlight);
            s.values["screen/mode"] = std::to_string(int(p.mode)) + " " + std::to_string(int(p.rotation));
            s.values["screen/picture"] = Narrow(p.picture);
            s.values["screen/background"] = Narrow(p.background) + " " + std::to_string(p.background_crop.x) + " "
                + std::to_string(p.background_crop.y) + " " + std::to_string(p.background_crop.w) + " " + std::to_string(p.background_crop.h);
            s.values["screen/stats"] = Narrow(p.stats.EncodeTiles()) + " " + std::to_string(p.stats.fahrenheit) + " "
                + std::to_string(int(p.stats.clock)) + " " + (p.stats.accent ? std::to_string(*p.stats.accent) : "none");
            return s;
        };
    };
    see(impl.get());'''
t = t[:start] + '''
struct TestState
{
    std::map<std::string, std::string> values;
    std::vector<std::string> has;
};
std::function<TestState()> test_state;
std::function<void(const DeviceView&)> test_list;
''' + body + t[end:]
t = once(t, '\n#include <algorithm>\n', '\n#include <algorithm>\n#include <functional>\n') if '#include <functional>' not in t else t
write('Lighting.cpp', t)

t = read('SettingsFile.cpp')
a = '\n} // namespace settings_file'
# (since 0.12.0 a problem is in two languages, and the log's is English)
words = ('Problem', '.logged') if 'struct Problem' in t else ('std::wstring', '')
t = once(t, a, '''
std::string TestExport() { return Text(ReadSettings().contents); }
std::wstring TestImport(const std::string& text)
{
    PROBLEM problem;
    auto contents = Parse(text, problem);
    if (!contents)
        return problemWORDS.empty() ? std::wstring(L"not read") : problemWORDS;
    return Replace(*contents) ? L"" : L"not stored";
}
'''.replace('PROBLEM', words[0]).replace('WORDS', words[1]) + a)
if 'void FinishImport()' in t: # the program ended by force after so many keys of an import were stored
    t = once(t, '    for (const auto& key : contents.keys) {\n        HKEY k = nullptr;\n', '''    for (const auto& key : contents.keys) {
        static int cut = [] { wchar_t n[16]; return GetEnvironmentVariableW(L"LS_CUT", n, 16) ? _wtoi(n) : -1; }();
        if (cut-- == 0)
            TerminateProcess(GetCurrentProcess(), 99);
        HKEY k = nullptr;
''')
write('SettingsFile.cpp', t)
