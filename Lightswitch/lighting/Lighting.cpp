// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The lighting engine.
 *
 * Devices and zones are found at run time and filed under groups by the type their protocol
 * reports. Each device and zone has a switch, kept per user under a key made from something
 * stable (OpenRGB: controller name, serial or location, zone name; USB: VID, PID and serial or
 * port). A device never seen before is off, and nothing is written to a device that was never
 * switched on. Off means dark: with the master switch off, everything that is switched on is
 * driven black (and stays so across a restart); a device or zone switched off by itself is made
 * dark, and one whose own software would light it again (Razer, LampArray, Alienware) is held
 * dark for as long as Lightswitch runs. Quitting hands every device back to its own software.
 *
 * Effects are rendered here and sent as plain colors, so they look the same on every backend.
 * Devices without direct control (OpenRGB controllers with no direct or custom mode) get their
 * own built-in modes instead. */
#include "Lighting.hpp"
#include "LookAdoption.hpp"
#include "ReadyScenes.hpp"
#include "SameNames.hpp"
#include "SceneKeys.hpp"
#include "SlowBus.hpp"
#include "IdlePace.hpp"
#include "SwitchOn.hpp"
#include "../Lang.hpp"
#include "../Settings.hpp"
#include "../ShellRun.hpp"

#include "AlienwareMonitor.hpp"
#include "AlienwareKey.hpp"
#include "Environment.hpp"
#include "LianLi.hpp"
#include "NvidiaDdc.hpp"
#include "AmdGpu.hpp"
#include "RazerDock.hpp"
#include "LampArray.hpp"
#include "ScreenPanel.hpp"
#include "Log.hpp"
#include "OpenRGBClient.hpp"
#include "RazerChroma.hpp"
#include "VendorPrograms.hpp"
#include "KnownPaths.hpp"
#include "Timing.hpp"
#include "ScreenColors.hpp"
#include "MusicSampler.hpp"
#include "net/SmartLights.hpp"
#include "net/SmartStore.hpp"
#include "../Lang.hpp"
#include "SceneNames.hpp"

#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <winsock2.h>
#include <iphlpapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <condition_variable>
#include <map>
#include <set>
#include <mutex>
#include <thread>

namespace lighting {

static const wchar_t registry_path[] = L"Software\\Lightswitch\\Lighting";
// Subkeys of the Lighting key
static const wchar_t key_device_switches[] = L"DeviceSwitches"; // device key -> DWORD 0/1
static const wchar_t key_zone_switches[] = L"ZoneSwitches";     // zone key -> DWORD 0/1
static const wchar_t key_zone_looks[] = L"ZoneLooks";           // zone key -> look (binary)
static const wchar_t key_key_colors[] = L"KeyColors";           // zone key -> colors of single LEDs (text)
static const wchar_t key_led_counts[] = L"LedCounts";           // zone key -> DWORD
static const wchar_t key_zone_splits[] = L"ZoneSplits";         // zone key -> its parts (text)
static const wchar_t key_device_modes[] = L"DeviceModes";       // device key -> built-in mode name
static const wchar_t key_groups[] = L"Groups";                  // group id -> look (binary)
// Scheme 3 tracks AdoptedGroups and drops stale Groups\<id> entries equal to global left by 0.11.0's AdoptLevel
static constexpr DWORD scheme_version = 3;
/* At most this many device switches, and as many zone switches, are stored and loaded. A PC
 * has tens of devices and some hundreds of zones; the names come from devices and from
 * whatever answers on OpenRGB's port, so without a limit a program posing as OpenRGB could
 * have the user's registry fill up with names it makes up. */
static constexpr size_t max_switches = 4096;
/// Values an earlier run left in a switch key are read only this far (once: see LoadSwitches)
static constexpr DWORD max_switch_scan = 65536;
/// OpenRGB's server port (OpenRGB's own default), on this PC
static constexpr uint16_t openrgb_port = 6742;

/// A device or zone as the log names it. A smart light by the four characters its device line has: its key
/// holds its hardware address (MAC), which could be worked out from a longer hash.
static std::string LogHash(const std::string& key)
{
    return key.starts_with("net|") ? net::Tag(key) : environment::ShortHash(key);
}

/* A device key with the part Windows makes up from the USB port path left out ("*" in its
 * place), or "" when the key has no such part. Windows names a USB device it has no serial
 * number for after where it sits: the "7&1a2b3c4d&0&2" in "usb\vid_1532&pid_xxxx\7&1a2b3c4d&0&2"
 * and in a HID path. That part changes when the device goes into another port, and for every
 * device behind a hub when the hub comes up on another port or a filter driver above it is added
 * or removed; the rest of the key stays. Only the devices Lightswitch lists itself (Razer,
 * Alienware, LampArray) are looked at: OpenRGB's names are its own. */
static std::string PortFreeKey(const std::string& key)
{
    if (key.rfind("razer|", 0) != 0 && key.rfind("aw|", 0) != 0 && key.rfind("lamp|", 0) != 0)
        return {};
    for (size_t i = key.find('|') + 1; i <= key.size();) {
        size_t end = key.find_first_of("\\#/", i);
        if (end == std::string::npos)
            end = key.size();
        bool made_up = end > i && key.find('&', i) < end
            && std::all_of(key.begin() + i, key.begin() + end, [](char c) { return isxdigit(uint8_t(c)) || c == '&'; });
        if (made_up)
            return key.substr(0, i) + "*" + key.substr(end);
        i = end + 1;
    }
    return {};
}

/* Razer devices driven by Lightswitch's own driver (stored as RazerViaOpenRGB). On unless
 * switched off in Lighting setup: Synapse 4 accepts Chroma SDK effects and then shows nothing of
 * them, so the SDK alone leaves the devices on whatever Synapse had. */
static std::atomic<bool> razer_via_openrgb { true };

//---------------------------------------------------------------------------
// Names

const wchar_t* GroupName(Group group)
{
    switch (group) {
    case Group::Motherboard: return TLater(L"Motherboard"); // lang: max 30
    case Group::Memory: return TLater(L"Memory"); // lang: the memory modules (RAM); max 30
    case Group::Graphics: return TLater(L"Graphics card"); // lang: max 30
    case Group::Cooling: return TLater(L"Cooling"); // lang: coolers and pumps; max 30
    case Group::FansStrips: return TLater(L"Fans and strips"); // lang: max 30
    case Group::Case: return TLater(L"Case"); // lang: the PC's case; max 30
    case Group::Keyboard: return TLater(L"Keyboard"); // lang: max 30
    case Group::Mouse: return TLater(L"Mouse"); // lang: max 30
    case Group::Mousemat: return TLater(L"Mouse mat"); // lang: max 30
    case Group::Headset: return TLater(L"Headset"); // lang: max 30
    case Group::Monitor: return TLater(L"Monitor"); // lang: max 30
    case Group::Screen: return TLater(L"Screen"); // lang: the group of small USB screens (Universal Screen); max 30
    case Group::Other: return TLater(L"Other"); // lang: devices of no other group; max 30
    case Group::Smart: return TLater(L"Smart lights"); // lang: max 30
    default: return L"";
    }
}

const wchar_t* GroupId(Group group)
{
    switch (group) {
    case Group::Motherboard: return L"motherboard";
    case Group::Memory: return L"memory";
    case Group::Graphics: return L"graphics";
    case Group::Cooling: return L"cooling";
    case Group::FansStrips: return L"fans-strips";
    case Group::Case: return L"case";
    case Group::Keyboard: return L"keyboard";
    case Group::Mouse: return L"mouse";
    case Group::Mousemat: return L"mousemat";
    case Group::Headset: return L"headset";
    case Group::Monitor: return L"monitor";
    case Group::Screen: return L"screen";
    case Group::Other: return L"other";
    case Group::Smart: return L"smart";
    default: return L"";
    }
}

const wchar_t* EffectName(Effect effect)
{
    switch (effect) {
    case Effect::Off: return L"Off";
    case Effect::Static: return L"Static color";
    case Effect::Breathing: return L"Breathing";
    case Effect::ColorCycle: return L"Color cycle";
    case Effect::Rainbow: return L"Rainbow wave";
    case Effect::Gradient: return L"Gradient";
    case Effect::Heat: return L"Heat";
    case Effect::Screen: return L"Screen colors";
    case Effect::Beat: return T(L"Beat of the music");
    case Effect::Spectrum: return T(L"Music spectrum");
    default: return L"";
    }
}

const wchar_t* EffectShortName(Effect effect)
{
    switch (effect) {
    case Effect::Off: return T(L"Off"); // lang: an effect: no light; max 14
    case Effect::Static: return T(L"Static"); // lang: an effect: one color that stays; max 14
    case Effect::Breathing: return T(L"Breathe"); // lang: an effect: gets brighter and darker; max 14
    case Effect::ColorCycle: return T(L"Cycle"); // lang: an effect: one color after the other; max 14
    case Effect::Rainbow: return T(L"Rainbow"); // lang: an effect: the colors of the rainbow run along; max 14
    case Effect::Gradient: return T(L"Gradient"); // lang: an effect: from one color to another; max 14
    case Effect::Heat: return T(L"Heat"); // lang: an effect: the color follows a temperature; max 14
    case Effect::Screen: return TC(L"effect", L"Screen"); // lang: an effect: the colors on the display; max 14
    case Effect::Beat: return T(L"Beat"); // lang: an effect: the lights pulse with the beat of the music; max 14
    case Effect::Spectrum: return T(L"Spectrum"); // lang: an effect: the lights show how loud the low and high tones are; max 14
    default: return L"";
    }
}

const wchar_t* BackendName(Backend backend)
{
    switch (backend) {
    case Backend::OpenRGB: return L"OpenRGB";
    case Backend::Razer: return L"Razer";
    case Backend::RazerSdk: return L"Razer Synapse";
    case Backend::LampArray: return TLater(L"Windows Dynamic Lighting device");
    case Backend::LianLi: return L"Lian Li";
    case Backend::Alienware: return L"Alienware";
    case Backend::Network: return TLater(L"Home network");
    }
    return L"";
}

//---------------------------------------------------------------------------
// Strings and the registry

static std::wstring Widen(const std::string& s)
{
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

static std::string Narrow(const std::wstring& s)
{
    if (s.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    std::string r(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), r.data(), n, nullptr, nullptr);
    return r;
}

static std::wstring Lower(std::wstring s)
{
    for (auto& c : s)
        c = static_cast<wchar_t>(towlower(c));
    return s;
}

static bool ContainsI(const std::string& haystack, const char* needle)
{
    std::string h = haystack, n = needle;
    std::transform(h.begin(), h.end(), h.begin(), ::tolower);
    std::transform(n.begin(), n.end(), n.begin(), ::tolower);
    return h.find(n) != std::string::npos;
}

static std::wstring SubPath(const wchar_t* sub)
{
    return std::wstring(registry_path) + L"\\" + sub;
}

namespace reg {

struct Value
{
    std::string name; ///< UTF-8
    DWORD type = 0;
    std::vector<BYTE> data;
};

/// Every value of a key (wide API: names are UTF-8 in memory, UTF-16 in the registry), or the
/// first `max_count` of them; `total` gets how many the key has
static std::vector<Value> ReadAll(const std::wstring& path, DWORD max_count = MAXDWORD, DWORD* total = nullptr)
{
    std::vector<Value> out;
    if (total)
        *total = 0;
    HKEY key;
    if (RegOpenKeyExW(settings::UserHive(), path.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
        return out;
    DWORD count = 0, max_name = 0, max_data = 0;
    if (RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &count, &max_name, &max_data, nullptr,
                         nullptr)
        == ERROR_SUCCESS) {
        if (total)
            *total = count;
        std::vector<wchar_t> name(max_name + 2);
        std::vector<BYTE> data(max_data + 2);
        for (DWORD i = 0; i < count && i < max_count; i++) {
            DWORD name_len = DWORD(name.size()), size = DWORD(data.size()), type = 0;
            if (RegEnumValueW(key, i, name.data(), &name_len, nullptr, &type, data.data(), &size) != ERROR_SUCCESS)
                continue;
            Value v;
            v.name = Narrow(std::wstring(name.data(), name_len));
            v.type = type;
            v.data.assign(data.begin(), data.begin() + size);
            out.push_back(std::move(v));
        }
    }
    RegCloseKey(key);
    return out;
}

static void Write(const std::wstring& path, const std::string& name, DWORD type, const void* data, DWORD size)
{
    HKEY key;
    if (RegCreateKeyExW(settings::UserHive(), path.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, Widen(name).c_str(), 0, type, static_cast<const BYTE*>(data), size);
    RegCloseKey(key);
}

static void Delete(const std::wstring& path, const std::string& name)
{
    HKEY key;
    if (RegOpenKeyExW(settings::UserHive(), path.c_str(), 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return;
    RegDeleteValueW(key, Widen(name).c_str());
    RegCloseKey(key);
}

/// A subkey with all its values (it has no subkeys of its own). False if it is still there.
static bool DeleteKey(const std::wstring& path)
{
    LSTATUS st = RegDeleteKeyW(settings::UserHive(), path.c_str());
    return st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND;
}

static void WriteDword(const std::wstring& path, const std::string& name, DWORD v)
{
    Write(path, name, REG_DWORD, &v, sizeof(v));
}

static void WriteString(const std::wstring& path, const std::string& name, const std::wstring& s)
{
    Write(path, name, REG_SZ, s.c_str(), DWORD((s.size() + 1) * sizeof(wchar_t)));
}

static bool ReadDword(const std::wstring& path, const wchar_t* name, DWORD& out)
{
    DWORD size = sizeof(out);
    return RegGetValueW(settings::UserHive(), path.c_str(), name, RRF_RT_REG_DWORD, nullptr, &out, &size) == ERROR_SUCCESS;
}

static DWORD AsDword(const Value& v, DWORD fallback = 0)
{
    if (v.type != REG_DWORD || v.data.size() != 4)
        return fallback;
    DWORD d;
    memcpy(&d, v.data.data(), 4);
    return d;
}

static std::wstring AsString(const Value& v)
{
    if (v.type != REG_SZ || v.data.size() < 2)
        return {};
    std::wstring s(reinterpret_cast<const wchar_t*>(v.data.data()), v.data.size() / sizeof(wchar_t));
    while (!s.empty() && s.back() == 0)
        s.pop_back();
    return s;
}

} // namespace reg

//---------------------------------------------------------------------------
// Looks and their storage

struct LookData
{
    DWORD brightness, color, effect, speed, color2;
};

static Look Sanitize(Look l)
{
    l.brightness = std::clamp(l.brightness, 0, 100);
    if (l.effect == Effect::Off) { // (from before the Off choice went: dark, as it was)
        l.effect = Effect::Static;
        l.brightness = 0;
    }
    l.color &= 0xFFFFFF;
    l.color2 &= 0xFFFFFF;
    if (int(l.effect) < 0 || int(l.effect) >= int(Effect::Count))
        l.effect = Effect::Static;
    l.speed = std::clamp(l.speed, 1, 100);
    return l;
}

/// Look::level_only as it is stored, above the second color: earlier versions take only the color
/// from there, and show the look with the colors it had
constexpr uint32_t kLevelOnly = 0x01000000;

static bool DecodeLook(const std::vector<BYTE>& data, Look& out)
{
    // (a look stored before there was a second color is four numbers long)
    if (data.size() != sizeof(LookData) && data.size() != 4 * sizeof(DWORD))
        return false;
    LookData d {};
    d.color2 = Look {}.color2;
    memcpy(&d, data.data(), data.size());
    // (an effect this version doesn't know becomes Static: none that listens or copies the display is taken for it)
    Look l { int(std::min<DWORD>(d.brightness, 100)), d.color, Effect(std::min<DWORD>(d.effect, DWORD(Effect::Count))),
             int(std::clamp<DWORD>(d.speed, 1, 100)) };
    l.color2 = d.color2;
    l.level_only = (d.color2 & kLevelOnly) != 0;
    out = Sanitize(l);
    return true;
}

static LookData EncodeLook(const Look& l)
{
    return { DWORD(l.brightness), DWORD(l.color), DWORD(l.effect), DWORD(l.speed), DWORD(l.color2 | (l.level_only ? kLevelOnly : 0)) };
}

//---------------------------------------------------------------------------
// Effects

static float Period(const Look& s)
{
    float k = std::clamp(s.speed, 1, 100) / 100.f;
    switch (s.effect) {
    case Effect::Breathing:
        return 8.f - 6.5f * k;
    case Effect::ColorCycle:
        return 30.f - 27.f * k;
    case Effect::Rainbow:
        return 20.f - 18.f * k;
    default:
        return 5.f;
    }
}

static uint32_t HueToRGB(float hue)
{
    hue = hue - std::floor(hue);
    float h = hue * 6.f;
    float x = 1.f - std::fabs(std::fmod(h, 2.f) - 1.f);
    float r = 0, g = 0, b = 0;
    switch (static_cast<int>(h) % 6) {
    case 0: r = 1, g = x; break;
    case 1: r = x, g = 1; break;
    case 2: g = 1, b = x; break;
    case 3: g = x, b = 1; break;
    case 4: r = x, b = 1; break;
    default: r = 1, b = x; break;
    }
    return (uint32_t(r * 255) << 16) | (uint32_t(g * 255) << 8) | uint32_t(b * 255);
}

static uint32_t Scale(uint32_t rgb, float factor)
{
    factor = std::clamp(factor, 0.f, 1.f);
    uint32_t r = uint32_t(((rgb >> 16) & 0xFF) * factor + 0.5f);
    uint32_t g = uint32_t(((rgb >> 8) & 0xFF) * factor + 0.5f);
    uint32_t b = uint32_t((rgb & 0xFF) * factor + 0.5f);
    return (r << 16) | (g << 8) | b;
}

/// A color between two (0: the first, 1: the second)
static uint32_t Blend(uint32_t a, uint32_t b, float t)
{
    t = std::clamp(t, 0.f, 1.f);
    uint32_t out = 0;
    for (int shift = 16; shift >= 0; shift -= 8) {
        float ca = float((a >> shift) & 0xFF), cb = float((b >> shift) & 0xFF);
        out |= uint32_t(ca + (cb - ca) * t + 0.5f) << shift;
    }
    return out;
}

/// Color of a look at time t (seconds) and position x (0-1 along the zone); `heat` is where
/// the temperature Heat follows is between cool (0) and hot (1)
static uint32_t Render(const Look& s, double t, float x, float heat)
{
    // Perceptual brightness curve: LEDs are linear, eyes are not
    float b = s.brightness / 100.f;
    float level = b * b;
    if (level <= 0.f || s.effect == Effect::Off)
        return 0;
    switch (s.effect) {
    case Effect::Static:
        return Scale(s.color, level);
    case Effect::Breathing:
        {
            float phase = static_cast<float>(std::fmod(t, Period(s)) / Period(s));
            float wave = 0.5f - 0.5f * std::cos(phase * 6.2831853f);
            return Scale(s.color, level * (0.06f + 0.94f * wave * wave));
        }
    case Effect::ColorCycle:
        return Scale(HueToRGB(static_cast<float>(t / Period(s))), level);
    case Effect::Rainbow:
        return Scale(HueToRGB(x - static_cast<float>(t / Period(s))), level);
    case Effect::Gradient:
        return Scale(Blend(s.color, s.color2, x), level);
    case Effect::Heat:
        return Scale(Blend(s.color, s.color2, heat), level);
    default:
        return 0;
    }
}

//---------------------------------------------------------------------------
// Type mapping

static Group OpenRGBGroup(const orgb::Controller& c, const orgb::Zone& z)
{
    switch (c.type) {
    case orgb::DEVICE_TYPE_MOTHERBOARD:
        // A board's addressable headers drive fans and strips; the rest is the board's own lighting
        if (ContainsI(z.name, "d_led") || ContainsI(z.name, "argb") || ContainsI(z.name, "header") || ContainsI(z.name, "digital")
            || z.IsResizable())
            return Group::FansStrips;
        return Group::Motherboard;
    case orgb::DEVICE_TYPE_DRAM: return Group::Memory;
    case orgb::DEVICE_TYPE_GPU: return Group::Graphics;
    case orgb::DEVICE_TYPE_COOLER: return Group::Cooling;
    case orgb::DEVICE_TYPE_LEDSTRIP: return Group::FansStrips;
    case orgb::DEVICE_TYPE_KEYBOARD: return Group::Keyboard;
    case orgb::DEVICE_TYPE_MOUSE: return Group::Mouse;
    case orgb::DEVICE_TYPE_MOUSEMAT: return Group::Mousemat;
    case orgb::DEVICE_TYPE_HEADSET: return Group::Headset;
    case orgb::DEVICE_TYPE_HEADSET_STAND: return Group::Headset;
    case orgb::DEVICE_TYPE_CASE: return Group::Case;
    case orgb::DEVICE_TYPE_KEYPAD: return Group::Keyboard;
    case orgb::DEVICE_TYPE_MONITOR: return Group::Monitor;
    // Gamepad, light, speaker, virtual, storage, microphone, accessory, laptop, unknown, and
    // anything a newer OpenRGB adds
    default: return Group::Other;
    }
}

/// (the kinds: compared and logged, so in English here)
static const wchar_t* OpenRGBTypeName(int type)
{
    // lang: kinds of devices, in the list of Lighting setup
    static const wchar_t* names[] = { TLater(L"Motherboard"), TLater(L"DRAM"), TLater(L"GPU"), TLater(L"Cooler"), TLater(L"LED strip"),
                                      TLater(L"Keyboard"), TLater(L"Mouse"), TLater(L"Mouse mat"), TLater(L"Headset"),
                                      TLater(L"Headset stand"), TLater(L"Gamepad"),
                                      TLater(L"Light"), // lang: a lamp; a kind of device
                                      TLater(L"Speaker"),
                                      TLater(L"Virtual"), // lang: a kind of device: one that only exists in software
                                      TLater(L"Storage"), // lang: a kind of device: a drive
                                      TLater(L"Case"), TLater(L"Microphone"), TLater(L"Accessory"), TLater(L"Keypad"),
                                      TLater(L"Laptop"), TLater(L"Monitor"),
                                      TLater(L"Unknown") }; // lang: a kind of device
    return type >= 0 && type < int(std::size(names)) ? names[type] : L"Unknown";
}

static Group RazerGroup(razer_direct::Kind kind, const std::wstring& name)
{
    std::wstring n = Lower(name);
    auto has = [&](const wchar_t* w) { return n.find(w) != std::wstring::npos; };
    switch (kind) {
    case razer_direct::Kind::Keyboard: return Group::Keyboard;
    case razer_direct::Kind::Mouse: return Group::Mouse;
    case razer_direct::Kind::Mousepad: return Group::Mousemat;
    default: break;
    }
    if (has(L"dock"))
        return Group::Mouse;
    if (has(L"headset") || has(L"kraken") || has(L"barracuda") || has(L"blackshark") || has(L"nari") || has(L"base station"))
        return Group::Headset;
    if (has(L"keypad") || has(L"tartarus") || has(L"orbweaver"))
        return Group::Keyboard;
    return Group::Other;
}

/// The Chroma SDK categories (bits, see RazerChroma::Apply) Synapse may list a Razer device of
/// Lightswitch's own driver under: by its kind, and every category when that says nothing sure
/// (a dock, a stand, a speaker or any other accessory)
static unsigned RazerChromaCategories(razer_direct::Kind kind, const std::wstring& name)
{
    std::wstring n = Lower(name);
    for (const wchar_t* w : { L"dock", L"station", L"stand" })
        if (n.find(w) != std::wstring::npos)
            return RazerChroma::AllCategories;
    switch (kind) {
    case razer_direct::Kind::Keyboard: return (1u << RazerChroma::Keyboard) | (1u << RazerChroma::Keypad);
    case razer_direct::Kind::Mouse: return 1u << RazerChroma::Mouse;
    case razer_direct::Kind::Mousepad: return 1u << RazerChroma::Mousepad;
    default: return RazerChroma::AllCategories;
    }
}

static const wchar_t* RazerKindName(razer_direct::Kind kind)
{
    switch (kind) {
    case razer_direct::Kind::Keyboard: return TLater(L"Keyboard");
    case razer_direct::Kind::Mouse: return TLater(L"Mouse");
    case razer_direct::Kind::Mousepad: return TLater(L"Mouse mat");
    default: return TLater(L"Accessory");
    }
}

static Group LampArrayGroup(lamparray::Kind kind)
{
    switch (kind) {
    case lamparray::Kind::Keyboard: return Group::Keyboard;
    case lamparray::Kind::Mouse: return Group::Mouse;
    case lamparray::Kind::Chassis: return Group::Case;
    default: return Group::Other;
    }
}

/// How LEDs lie, in rows and columns
static std::wstring MatrixText(unsigned rows, unsigned cols)
{
    return lang::Fill(T(L"matrix %1 x %2"), { std::to_wstring(rows), std::to_wstring(cols) }); // lang: how LEDs lie: rows x columns
}

static std::wstring LayoutText(unsigned rows, unsigned cols)
{
    if (rows > 1 && cols > 1)
        return MatrixText(rows, cols);
    if (rows * cols > 1)
        return TLater(L"linear"); // lang: how LEDs lie: in a line
    if (rows * cols == 1)
        return TLater(L"single"); // lang: how LEDs lie: only one
    return L"";
}

/// The names we give to devices of ours, in English (every other name is the device's own):
/// T() where they are listed, as they are in the log
static const wchar_t* OwnName(const std::string& key)
{
    if (key == "razersdk|synapse")
        return TLater(L"Razer devices (through Synapse)");
    if (key == "lianli|dongle")
        return TLater(L"Lian Li wireless receiver");
    if (key == "lianli|fans")
        return TLater(L"Lian Li wireless fans and coolers");
    if (key == "lianli|vision")
        return TLater(L"Lian Li Vision 9.2 screen");
    return nullptr;
}

/// A device's name for the log. (A smart light's is the user's own, "Anna's room": not for a log
/// that is passed on.)
static std::wstring LoggedName(const DeviceView& d)
{
    const wchar_t* own = OwnName(d.key);
    return own ? std::wstring(own) : d.backend == Backend::Network ? d.kind : d.name;
}

/// A kind of LampArray device, as the list has it
static const wchar_t* LampKindName(lamparray::Kind kind)
{
    using lamparray::Kind;
    switch (kind) {
    case Kind::Keyboard: return TLater(L"Keyboard");
    case Kind::Mouse: return TLater(L"Mouse");
    case Kind::GameController: return TLater(L"Game controller");
    case Kind::Peripheral: return TLater(L"Peripheral");
    case Kind::Scene: return TLater(L"Scene"); // lang: a kind of device: lights for a room or a desk
    case Kind::Notification: return TLater(L"Notification light");
    case Kind::Chassis: return TLater(L"Chassis"); // lang: a kind of device: lights in a PC's case
    case Kind::Wearable: return TLater(L"Wearable"); // lang: a kind of device: clothes, a watch
    case Kind::Furniture: return TLater(L"Furniture");
    case Kind::Art: return TLater(L"Art"); // lang: a kind of device: a lit picture
    default: return TLater(L"Device");
    }
}

/// How the Lian Li receiver is, in the language in use (GetStatus is in English: it is compared)
static std::wstring LianLiStatusText(const std::string& status)
{
    for (const wchar_t* text : { TLater(L"Starting"), TLater(L"Released"), // lang: Released: Lightswitch has let go of the device
                                 TLater(L"Connected"), TLater(L"USB unavailable"),
                                 TLater(L"Wireless dongle busy or missing (close L-Connect)"),
                                 TLater(L"Wireless dongle error, reconnecting") })
        if (Widen(status) == text)
            return T(text);
    return Widen(status);
}

/// The USB vendor and product id in a Windows device path ("...VID_048D&PID_5711..."), as
/// vendor << 16 | product; 0 when it has none
static uint32_t UsbIdIn(const std::string& location)
{
    std::string s = location;
    std::transform(s.begin(), s.end(), s.begin(), ::tolower);
    auto hex4 = [&](const char* tag, uint32_t& out) {
        size_t at = s.find(tag);
        if (at == std::string::npos || at + 8 > s.size())
            return false;
        out = 0;
        for (size_t i = at + 4; i < at + 8; i++) {
            if (!isxdigit(static_cast<unsigned char>(s[i])))
                return false;
            out = out * 16 + uint32_t(s[i] <= '9' ? s[i] - '0' : s[i] - 'a' + 10);
        }
        return true;
    };
    uint32_t vid = 0, pid = 0;
    return hex4("vid_", vid) && hex4("pid_", pid) ? vid << 16 | pid : 0;
}

//---------------------------------------------------------------------------
// Split zones: an addressable zone's LED chain as parts with a row each

static std::wstring CleanPartName(std::wstring name)
{
    std::erase_if(name, [](wchar_t c) { return c < 0x20 || c == 0x7F; });
    while (!name.empty() && iswspace(name.front()))
        name.erase(name.begin());
    while (!name.empty() && iswspace(name.back()))
        name.pop_back();
    if (name.size() > 40)
        name.resize(40);
    return name;
}

/// As stored: one line per part, "LEDs|group id|name"
static std::wstring EncodeSplit(const std::vector<SplitPart>& parts)
{
    std::wstring s;
    for (const auto& p : parts)
        s += std::to_wstring(p.leds) + L"|" + GroupId(p.group) + L"|" + p.name + L"\n";
    return s;
}

static std::vector<SplitPart> DecodeSplit(const std::wstring& text)
{
    std::vector<SplitPart> parts;
    for (size_t at = 0; at < text.size() && parts.size() < max_split_parts;) {
        size_t end = text.find(L'\n', at);
        if (end == std::wstring::npos)
            end = text.size();
        std::wstring line = text.substr(at, end - at);
        at = end + 1;
        size_t a = line.find(L'|');
        size_t b = a == std::wstring::npos ? a : line.find(L'|', a + 1);
        if (b == std::wstring::npos)
            continue;
        unsigned long leds = wcstoul(line.c_str(), nullptr, 10);
        if (leds == 0 || leds > 4096)
            continue;
        SplitPart p;
        p.leds = unsigned(leds);
        std::wstring group = line.substr(a + 1, b - a - 1);
        for (int g = 0; g < GroupCount; g++)
            if (group == GroupId(Group(g)))
                p.group = Group(g);
        p.name = CleanPartName(line.substr(b + 1));
        parts.push_back(std::move(p));
    }
    return parts;
}

using scene_keys::PartKey;

//---------------------------------------------------------------------------

namespace {

/**
 * Synapse's Chroma SDK on its own thread. Its calls can block for a long time (or for good)
 * when Synapse is in a bad state, and that must not stop the other peripherals or Quit.
 * The lighting thread hands over colors; this thread talks to the SDK and publishes status.
 */
class RazerSdkWorker
{
public:
    static constexpr int Categories = RazerChroma::CategoryCount;
    static constexpr unsigned Samples = 64; // colors per category, by position 0..1

    RazerSdkWorker() : thread([this] { Run(); }) { }
    /// Tell the thread to hand the devices back and finish, without waiting
    void AskStop()
    {
        {
            std::lock_guard lock(mutex);
            quit = true;
        }
        cond.notify_all();
    }
    /// Ends the thread; false when it didn't stop in time and was left behind, in which case
    /// this object is still in use by it and must not be destroyed (leak it instead)
    bool Stop(DWORD ms)
    {
        AskStop();
        if (!thread.joinable())
            return true;
        if (WaitForSingleObject(static_cast<HANDLE>(thread.native_handle()), ms) == WAIT_OBJECT_0) {
            thread.join();
            return true;
        }
        hdrlog::Write("Razer: the Chroma SDK thread didn't stop in %lu s; leaving it behind", ms / 1000);
        thread.detach();
        return false;
    }
    ~RazerSdkWorker()
    {
        if (thread.joinable())
            thread.join();
    }

    /// Colors for every category, Samples per category, sent to the `categories` given (bits,
    /// see RazerChroma::Apply)
    void Submit(const std::array<std::array<uint32_t, Samples>, Categories>& colors, unsigned categories = RazerChroma::AllCategories)
    {
        {
            std::lock_guard lock(mutex);
            wanted = colors;
            wanted_categories = categories;
            pending = true;
        }
        cond.notify_all();
    }

    /// Let go of the devices (Synapse shows its own lighting again)
    void RequestShutdown()
    {
        {
            std::lock_guard lock(mutex);
            shutdown_wanted = true;
            pending = false;
        }
        cond.notify_all();
    }

    bool IsActive() const { return active; }
    /* Whether the SDK call under way has been blocked for 5 s or more. Worked out when asked:
     * the lighting thread asks on every pass, at least once a second. */
    bool IsStuck() const
    {
        bool now_stuck = false;
        {
            std::lock_guard l(stuck_mutex);
            if (call_started && GetTickCount64() - call_started >= 5000 && !stuck)
                now_stuck = stuck = true;
        }
        if (now_stuck)
            hdrlog::Write("Razer: a Chroma SDK call has been blocked for 5 s; other devices carry on without it");
        return stuck;
    }
    std::wstring Status() const
    {
        bool blocked = IsStuck();
        std::lock_guard lock(mutex);
        return blocked ? T(L"Synapse's Chroma SDK stopped responding. Restart Synapse, or drive Razer devices directly.")
                       : status.Text();
    }
    long LastResult(int c) const { return results[c]; }

private:
    mutable std::mutex mutex;
    std::condition_variable cond;
    std::unique_ptr<RazerChroma> chroma = std::make_unique<RazerChroma>();
    std::array<std::array<uint32_t, Samples>, Categories> wanted {};
    unsigned wanted_categories = RazerChroma::AllCategories;
    bool pending = false, shutdown_wanted = false, quit = false;
    RazerChroma::Said status;
    std::atomic<bool> active { false };
    // When the SDK call under way began (0: none), and whether it counts as blocked
    mutable std::mutex stuck_mutex;
    uint64_t call_started = 0;          // stuck_mutex
    mutable std::atomic<bool> stuck { false }; // set under stuck_mutex
    std::atomic<long> results[Categories];
    std::thread thread; // last: it uses everything above

    void Run()
    {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch Razer SDK");
        for (auto& r : results)
            r = -1;
        std::unique_lock lock(mutex);
        while (!quit) {
            cond.wait(lock, [this] { return quit || pending || shutdown_wanted; });
            if (quit)
                break;
            if (shutdown_wanted) {
                shutdown_wanted = false;
                lock.unlock();
                if (chroma->IsActive())
                    chroma->Shutdown();
                lock.lock();
                active = chroma->IsActive();
                continue;
            }
            pending = false;
            auto colors = wanted;
            unsigned categories = wanted_categories;
            lock.unlock();
            {
                std::lock_guard l(stuck_mutex);
                call_started = GetTickCount64(); // (IsStuck measures from here)
            }
            chroma->Apply([&](int c, float x) {
                unsigned i = std::min<unsigned>(Samples - 1, unsigned(std::lround(x * (Samples - 1))));
                return colors[c][i];
            }, categories);
            bool was_stuck;
            {
                std::lock_guard l(stuck_mutex);
                call_started = 0;
                was_stuck = stuck.exchange(false);
            }
            if (was_stuck)
                hdrlog::Write("Razer: the Chroma SDK answers again");
            for (int c = 0; c < Categories; c++)
                results[c] = chroma->LastResult(c);
            active = chroma->IsActive();
            lock.lock();
            status = chroma->Status();
        }
        lock.unlock();
        chroma->Shutdown();
    }
};

/// Whether a process with this exe name runs (any user's that we can see)
static bool ProcessRunning(const wchar_t* exe_name)
{
    bool found = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return false;
    PROCESSENTRY32W pe = { sizeof(pe) };
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe))
        found = _wcsicmp(pe.szExeFile, exe_name) == 0;
    CloseHandle(snap);
    return found;
}

} // namespace

static void MoveKeyInPresets(const std::string& from, const std::string& to);

//---------------------------------------------------------------------------

/// A stored or asked-for range made valid: both in range, the second at least heat_min_gap above
static HeatRange ValidHeatRange(HeatRange r)
{
    r.cool = std::clamp(r.cool, heat_min_celsius, heat_max_celsius - heat_min_gap);
    r.hot = std::clamp(r.hot, r.cool + heat_min_gap, heat_max_celsius);
    return r;
}

struct Engine::Impl
{
    HWND notify_wnd;
    UINT notify_msg;
    bool drive_outputs = true;
    bool persist = true; // settings are stored (not in diagnostics)

    mutable std::mutex mutex;
    std::condition_variable cond;
    bool quit = false;
    bool dirty = true;
    bool dirty_orgb = true;
    /// The music effects' lights began to move or came to rest. (Not `dirty`: that also looks for devices
    /// and gives every wireless device its content again, which is too much for each pause in a song.)
    bool music_turned = false;
    bool reconnect = false;
    bool devices_changed = false;
    bool switches_changed = true;   // allow lists and modes need a fresh look
    bool resize = false;            // LED counts changed
    uint64_t resize_at = 0;
    bool openrgb_restarting = false;
    // How far a restart is (mutex): when it was asked for, whether OpenRGB has been seen to go
    // down since, when it ended and how
    uint64_t restart_started = 0, restart_ended = 0;
    bool restart_saw_down = false, restart_failed = false;
    // ... and the device count it came back with, and since when that count has not moved
    size_t restart_count = 0;
    /// How many devices OpenRGB had before the restart (the most seen since Lightswitch started)
    size_t restart_expected = 0, orgb_count_peak = 0;
    uint64_t restart_count_since = 0;
    bool conflicts_wanted = true;   // look for vendor programs now
    SlowBus slow_bus;                            // the turns of the zones on SMBus controllers (OpenRGB thread)
    std::set<std::string> orgb_owed;             // zones whose newest colors that pace held back (OpenRGB thread)

    // ---- Settings (mutex)
    Look global;
    CustomColors custom_colors;
    int color_palette = 0;
    HeatSource heat_source = HeatSource::Gpu;
    HeatRange heat_range;
    screen::CpuTemperatureReader cpu_temperature; // (Heat on the CPU)
    std::array<std::optional<Look>, GroupCount> group_look;
    std::array<bool, GroupCount> group_adopted {};
    std::map<std::string, Look> zone_look;
    /* Colors of single LEDs, by whole zone: what is stored, what the open "Key colors" window
     * tries out instead for one zone, and the two put together for the render threads. That one
     * is null while there are none, so that a PC without them pays one test per zone. */
    keycolors::ByZone key_colors;
    std::optional<std::pair<std::string, keycolors::Colors>> key_preview;
    std::shared_ptr<const keycolors::ByZone> key_shown;
    std::optional<ready_scenes::Undo> undo; ///< what a scene replaced (mutex)
    std::wstring last_preset; ///< see LastPreset (mutex)
    /* A look dragged on a slider changes with every mouse move: what SetLook, SetGroupLook and
     * SetZoneLook changed is written to the registry by the lighting thread once the looks have
     * rested for half a second, and as the engine ends (SaveLooksLocked) */
    bool look_unsaved = false;
    std::set<int> group_looks_unsaved;
    std::set<std::string> zone_looks_unsaved;
    uint64_t look_changed_at = 0;
    bool device_levels = false;   ///< a level was turned on a Razer device (see AdoptLevel); under mutex
    std::map<std::string, bool> device_on, zone_on;
    // The keys of device_on and zone_on that are stored (the others are defaults of devices as
    // they were found, and are forgotten when the device goes)
    std::set<std::string> saved_device_switches, saved_zone_switches;
    std::set<std::string> listed_native; // the keys of the devices Lightswitch lists itself, as last found
    bool switch_cap_logged = false;
    std::map<std::string, std::wstring> device_mode; // device -> built-in mode name
    std::map<std::string, unsigned> led_counts;
    std::map<std::string, std::vector<SplitPart>> zone_split; // whole zone -> its parts
    std::atomic<bool> master { false };
    /// The master switch was switched off by hand: what is switched on is driven black, and
    /// nothing is handed back, until it is on again. False where the master was never on.
    std::atomic<bool> lights_out { false };
    bool running = false;                   // mutex; the threads run (not: let go for another session)
    bool moving = false, moving_orgb = false; // mutex; an effect moves, on the native devices and through OpenRGB
    std::atomic<bool> away { false };       // nobody is looking: dark for the time being (SetAway)
    std::atomic<bool> pc_gone { false };    // the PC sleeps or the session ends (SetPcGone)
    std::atomic<bool> smart_rested { false }; // ... and the smart lights have been told (lighting thread)
    uint64_t dark_since = 0;                // when the lights last went from lit to dark (mutex)
    /* The Windows session ends with the lights out (EndSession; mutex): nothing is handed back
     * from then on. Each of the two threads makes one pass with the dark and says so (the
     * lighting thread once its device threads have had time to send it, the LCD has taken its
     * backlight 0 and the wireless devices show their dark upload), until leave_until at most. */
    bool leaving = false, left_native = false, left_orgb = false;
    bool lcd_left_dark = false;             // ... the LCD took backlight 0 (or isn't driven)
    bool wireless_left_dark = false;        // ... the driven wireless devices show their dark upload
    uint64_t leave_until = 0;
    /* Heat: the graphics card's temperature, read every two seconds while a look uses the
     * effect, in a few steps between cool and hot so that the lights change now and then and
     * not with every degree (some devices take an upload per change). */
    static constexpr int heat_steps = 15;
    std::atomic<int> heat_step { 0 };
    std::atomic<int> heat_celsius { heat_not_read };
    uint64_t heat_resumed = 0; // when Heat was first read after a pause (lighting thread)
    std::atomic<uint64_t> next_heat { 0 }; // (SetHeatSource clears it from the UI thread)
    /// Screen: the main display's colors, copied while a look uses the effect and somebody looks
    screen_colors::Sampler screen_sampler;
    /// Beat and Spectrum: the sound the PC plays, listened to while a look uses one and somebody looks.
    /// (The frames stop while nothing plays: the sampler says when the lights move and when they rest.)
    music::Sampler music_sampler { [this] {
        std::lock_guard lock(mutex);
        music_turned = dirty_orgb = true;
        cond.notify_all();
    } };
    /// SetAlert: a group shown in one color over its look (mutex)
    std::optional<Group> alert_group;
    uint32_t alert_color = 0;
    // The card it reads: the one the stats page reads (looked up once, lighting thread)
    bool heat_gpu_known = false;
    unsigned heat_gpu_vendor = 0, heat_gpu_device = 0;
    /// Zones of the devices whose own software lights them again when they are let go (Razer,
    /// LampArray, Alienware) that were driven in this run -> their device: switched off, they
    /// are held dark instead of handed back
    std::map<std::string, std::string> native_lit;
    int screen_backlight = 80;
    screen::Settings screen_settings;
    std::map<std::string, uint64_t> identify; // key -> until (tick)

    /// Devices are driven: the master is on, or it was switched off and they are held dark
    bool Outputs() const { return drive_outputs && (master || lights_out); }

    // ---- What was found (mutex)
    std::vector<DeviceView> orgb_devices;    // OpenRGB thread
    std::map<std::string, std::vector<ZoneView>> orgb_whole; // device -> its zones before any split
    const lang::Table* orgb_language = nullptr; // the language of the names in orgb_devices (mutex)
    /// Where a zone's LEDs are, for the zones OpenRGB says it of
    struct Grid
    {
        unsigned width = 0, height = 0;
        std::vector<uint32_t> leds;
        std::vector<std::string> names;
    };
    std::map<std::string, Grid> orgb_grids;  // whole zone -> its grid
    std::map<std::string, std::shared_ptr<const lamparray::Layout>> lamp_layouts; // zone -> its lamps
    std::set<uint32_t> orgb_usb_ids;         // USB ids of OpenRGB's controllers (a LampArray twin is left alone)
    bool orgb_reassert = false;              // direct mode and colors once more (a twin was handed back)
    std::vector<DeviceView> native_devices;  // lighting thread
    std::map<std::string, std::string> vendor_of; // device -> vendor text, for matching vendor programs
    std::optional<Status> preview;
    Status status;
    std::vector<environment::VendorApp> vendor_apps; // lighting thread
    bool trouble = false;                    // something refuses or keeps losing control
    std::wstring openrgb_hint;               // lighting thread
    environment::DynamicLighting dynamic_lighting = environment::DynamicLighting::Unavailable;

    // ---- OpenRGB thread
    orgb::Client openrgb;
    std::vector<orgb::Controller> controllers;
    std::vector<std::string> controller_keys; // device key of controllers[i]
    std::map<std::string, std::vector<uint32_t>> last_zone_colors;
    std::set<std::string> custom_mode_set;    // devices put in direct mode on this connection
    std::set<std::string> orgb_lit;           // zones Lightswitch has lit (to darken them when switched off)
    uint64_t orgb_reassert_again = 0;
    std::map<std::string, std::pair<int, orgb::Mode>> orgb_original; // device -> mode it had before us
    std::map<std::string, std::string> orgb_mode_sent; // device -> built-in mode settings last sent
    std::atomic<bool> orgb_connected { false }, orgb_unresponsive { false };
    std::atomic<bool> orgb_all_networks { false }; // the server connected to listens on every network
    std::atomic<bool> orgb_losing { false }; // devices are going missing from OpenRGB's list
    std::atomic<size_t> orgb_count { 0 };
    std::thread orgb_thread;
    uint64_t last_connect_tick = 0;
    uint64_t next_connect = 0;
    // The status: when it was made last, when somebody last read it, and whether one is waited for
    std::atomic<uint64_t> status_at = 0;
    uint64_t status_asked = 0;        // mutex
    bool status_wanted = false;       // mutex
    int connect_failures = 0;
    bool orgb_missing = false;   // OpenRGB was not on this PC at an earlier try (OpenRGB thread, as the next)
    uint64_t orgb_found_at = 0;  // when it was first seen after that
    std::atomic<bool> auto_started { false };
    uint64_t last_controller_refresh = 0;
    size_t orgb_peak = 0;
    uint64_t orgb_short_since = 0, orgb_rescan_at = 0, orgb_unresponsive_since = 0, next_auto_restart = 0;
    bool orgb_unresponsive_handled = false;
    uint64_t orgb_settle_at = 0;
    bool orgb_log_sends = false;
    bool orgb_moves = false;     // an effect moves (not only: colors a slow controller is still owed)
    uint64_t rescan_due = 0;          // mutex
    std::string rescan_why;           // mutex
    uint64_t last_device_change = 0;  // mutex
    bool lianli_reconnect = false;    // mutex
    bool razer_reassert = false;      // mutex; somebody is back (SomebodyBack)
    // The OpenRGB copy Lightswitch started itself (stopped again on quit)
    HANDLE orgb_child = nullptr;
    bool orgb_child_checked = false; // child_mutex; whether that copy ended at once was looked at
    std::wstring orgb_child_exe;     // child_mutex; the OpenRGB.exe it was started from
    bool orgb_too_old = false;       // child_mutex; it did: this OpenRGB is not started again (see OpenRGBTooOld)
    std::wstring orgb_too_old_exe;   // child_mutex; which OpenRGB.exe that was,
    FILETIME orgb_too_old_time {};   // and when that file was last written
    std::mutex child_mutex;
    /* A restart of OpenRGB's service runs on a thread of its own: it waits for Windows' consent
     * prompt, which the window that asked must not wait for. One at a time (restart_mutex). */
    std::thread restart_thread;
    std::atomic<bool> restarting_service { false };
    std::mutex restart_mutex;

    // ---- Lighting thread
    std::unique_ptr<RazerSdkWorker> razer;
    std::unique_ptr<lianli::Manager> lianli;
    std::unique_ptr<alienware::Monitors> monitors;
    std::unique_ptr<razer_direct::Devices> razer_direct_devs;
    std::unique_ptr<lamparray::Devices> lamp_devs;
    std::unique_ptr<screen::Panel> panel;
    std::vector<razer_direct::UsbDevice> razer_usb;
    lianli::Presence lianli_presence;
    std::wstring screen_hub;               // the hub inside the Universal Screen, by device instance id (mutex)
    std::atomic<uint64_t> screen_reconnect_until { 0 }; // its hub is being restarted: the ring and LCD are let go meanwhile
    /* ... and after that, Reconnect is still under way until the ring or LCD is seen on USB again,
     * half a minute at most (the status says so, and the Screen tab stays meanwhile) */
    std::atomic<uint64_t> screen_back_until { 0 };
    uint64_t screen_seen_at = 0;           // when the ring or LCD was last seen on USB (lighting thread)
    /* The restart runs on a thread of its own: it waits a moment and then for Windows' consent
     * prompt, which the window that asked must not wait for. One at a time. */
    std::thread reconnect_thread;
    std::atomic<bool> reconnecting { false };
    /* "Close them" runs on a thread of its own too (Windows' prompt, the waits). One at a time;
     * what it did is shown for a few minutes (close_result and close_result_at: mutex). */
    std::thread close_thread;
    std::atomic<bool> closing { false };
    std::wstring close_result;
    uint64_t close_result_at = 0;
    uint64_t lcd_dropped_since = 0;        // the Universal Screen's LCD is off USB while its ring is on (lighting thread)
    bool lcd_dropped_said = false;         // ... for half a minute: logged, and the screen's status says so
    std::string screen_missing_said;       // the whole screen is off USB: what was logged about it (lighting thread)
    uint64_t screen_missing_since = 0;     // ... since when (0: it is on USB)
    uint64_t next_screen_missing_look = 0; // ... and when to look again (lighting thread)
    /// The sensor helper's reset of the screen's USB port: 0 when no helper does it (the setting is
    /// off, or the helper is older), 1 while resets are still to come, 2 when it gave up
    std::atomic<int> screen_port_reset { 0 };
    memsensors::PortReading port_said;     // what the log last said about it (lighting thread)
    bool port_read_once = false;
    bool port_found_said = false;          // the log said this outage was found
    /// A Universal Screen belongs to this PC: on USB now, or seen or set up before (stored as
    /// ScreenKnown, or its settings are there). Its Screen tab stays while it is off or off USB.
    std::atomic<bool> screen_known { false };
    std::map<std::string, lianli::DeviceInfo> lianli_seen; // wireless devices seen this session
    std::set<std::string> was_driven;      // native zones driven on the last pass (to hand back once)
    std::shared_ptr<net::Manager> smart;   // set once, before the threads start; does nothing without a light
    unsigned lamp_hand_backs = 0;
    bool razer_lock_was_stuck = false;
    int razer_lock_busy_count = 0;
    uint64_t next_razer_lock_check = 0;
    bool sdk_session = false;
    /// The Chroma SDK categories the session's effect goes to in direct mode (bits, see
    /// RazerChroma::Apply), and those it last went to (0: not sent since the session opened)
    unsigned sdk_categories = RazerChroma::AllCategories, sdk_categories_sent = 0;
    bool sdk_colors_sent = false; ///< ... and whether that was the look (SDK mode) or black (direct mode)
    /// The Razer option was changed while Razer devices were on: the way they are driven now (true:
    /// directly), whose devices come on in their place when they are listed (mutex)
    std::optional<bool> razer_carry;

    std::thread thread;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

    Impl(HWND wnd, UINT msg, bool drive) : notify_wnd(wnd), notify_msg(msg), drive_outputs(drive), persist(drive)
    {
        Load();
        net::Options options;
        options.look_only = !drive;
        options.finder = net::WindowsFinder();
        options.log = [](const std::string& line) { hdrlog::Write("%s", line.c_str()); };
        smart = net::Manager::Make(net::RegistryStore(drive), options);
        // The 1 ms timer only while lighting is on (Init took it: kept from the start then)
        if (drive_outputs)
            timing::Hold(master && !timing::FineWaits());
    }

    //------------------------------------------------------------------
    // Persistence

    void Load()
    {
        DWORD scheme = 0;
        reg::ReadDword(registry_path, L"Scheme", scheme);
        DWORD via = 1;
        if (reg::ReadDword(registry_path, L"RazerViaOpenRGB", via))
            razer_via_openrgb = via != 0;

        DWORD adopted_mask = 0;
        for (const auto& v : reg::ReadAll(registry_path)) {
            if (v.name == "ScreenKnown" || v.name == "ScreenMode" || v.name == "ScreenBacklight")
                screen_known = true; // (the screen's settings are written only from its own controls)
            if (v.name == "Look")
                DecodeLook(v.data, global), global.level_only = false;
            else if (v.name == "AdoptedGroups")
                adopted_mask = reg::AsDword(v);
            else if (v.name == "OutputsEnabled")
                master = reg::AsDword(v) == 1;
            else if (v.name == "LightsOut")
                lights_out = reg::AsDword(v) == 1;
            else if (v.name == "ScreenBacklight")
                screen_backlight = int(std::min<DWORD>(reg::AsDword(v, 80), 100));
            else if (v.name == "ColorPalette")
                color_palette = int(std::min<DWORD>(reg::AsDword(v), 64));
            else if (v.name == "HeatSource")
                heat_source = reg::AsDword(v) == 1 ? HeatSource::Cpu : HeatSource::Gpu;
            else if (v.name == "HeatCool")
                heat_range.cool = int(reg::AsDword(v, heat_cool_celsius));
            else if (v.name == "HeatHot")
                heat_range.hot = int(reg::AsDword(v, heat_hot_celsius));
            else if (v.name == "CustomColors" && v.data.size() == custom_color_count * sizeof(DWORD)) {
                // One DWORD a slot: 0x00RRGGBB, anything above that is an empty slot
                for (int i = 0; i < custom_color_count; i++) {
                    DWORD c;
                    memcpy(&c, v.data.data() + i * sizeof(DWORD), sizeof(c));
                    custom_colors[i] = c <= 0xFFFFFF ? std::optional<uint32_t>(c) : std::nullopt;
                }
            }
        }
        if (master)
            lights_out = false;
        for (const auto& v : reg::ReadAll(SubPath(key_groups))) {
            for (int g = 0; g < GroupCount; g++) {
                Look l;
                if (Widen(v.name) == GroupId(Group(g)) && DecodeLook(v.data, l))
                    group_look[g] = l;
            }
        }
        DWORD clean_mask = 0;
        bool cleaned = false;
        for (int g = 0; g < GroupCount; g++) {
            group_adopted[g] = group_look[g].has_value() && ((adopted_mask & (1u << g)) != 0) && adoption::FollowsMain(global, *group_look[g]);
            if (((scheme < 3 && adoption::CanBeAdopted(Group(g))) || group_adopted[g]) && adoption::DropIfMatchesGlobal(global, group_look[g], group_adopted[g])) {
                SaveGroupLook(Group(g));
                hdrlog::Write("Lighting: cleared redundant group look for %ls (matched the main colors)", GroupName(Group(g)));
                cleaned = true;
            }
            if (group_adopted[g] && group_look[g])
                clean_mask |= (1u << g);
        }
        if (cleaned || clean_mask != adopted_mask)
            SaveAdoptedGroups();
        // The layout these settings are in, so a later version can tell what it reads
        if (scheme < scheme_version && persist)
            reg::WriteDword(registry_path, "Scheme", scheme_version);
        LoadSwitches();
        for (const auto& v : reg::ReadAll(SubPath(key_zone_looks))) {
            Look l;
            if (DecodeLook(v.data, l))
                zone_look[v.name] = l;
        }
        for (const auto& v : reg::ReadAll(SubPath(key_key_colors), DWORD(keycolors::max_zones))) {
            auto c = keycolors::Decode(reg::AsString(v));
            if (!c.empty())
                key_colors[v.name] = std::move(c);
        }
        ShowKeyColorsLocked();
        for (const auto& v : reg::ReadAll(SubPath(key_led_counts))) {
            DWORD n = reg::AsDword(v);
            if (n > 0 && n <= 4096)
                led_counts[v.name] = n;
        }
        for (const auto& v : reg::ReadAll(SubPath(key_device_modes)))
            device_mode[v.name] = reg::AsString(v);
        for (const auto& v : reg::ReadAll(SubPath(key_zone_splits), 256)) {
            auto parts = DecodeSplit(reg::AsString(v));
            if (!parts.empty())
                zone_split[v.name] = std::move(parts);
        }

        // The screen's picture settings
        HKEY key;
        if (RegOpenKeyExW(settings::UserHive(), registry_path, 0, KEY_READ, &key) == ERROR_SUCCESS) {
            DWORD mode = 0, rotation = 0, size = sizeof(mode);
            if (RegQueryValueExW(key, L"ScreenMode", nullptr, nullptr, reinterpret_cast<BYTE*>(&mode), &size) == ERROR_SUCCESS)
                screen_settings.mode = static_cast<screen::Mode>(std::min<DWORD>(mode, DWORD(screen::Mode::Stats)));
            size = sizeof(rotation);
            if (RegQueryValueExW(key, L"ScreenRotation", nullptr, nullptr, reinterpret_cast<BYTE*>(&rotation), &size)
                == ERROR_SUCCESS)
                screen_settings.rotation = static_cast<screen::Rotation>(std::min<DWORD>(rotation, DWORD(screen::Rotation::UpsideDown)));
            wchar_t path[1024] = {};
            size = sizeof(path) - sizeof(wchar_t);
            DWORD type = 0;
            if (RegQueryValueExW(key, L"ScreenPicture", nullptr, &type, reinterpret_cast<BYTE*>(path), &size) == ERROR_SUCCESS
                && type == REG_SZ)
                screen_settings.picture = path;
            memset(path, 0, sizeof(path));
            size = sizeof(path) - sizeof(wchar_t);
            if (RegQueryValueExW(key, L"ScreenBackground", nullptr, &type, reinterpret_cast<BYTE*>(path), &size) == ERROR_SUCCESS
                && type == REG_SZ)
                screen_settings.background = path;
            // The crop, in picture pixels: finite, within a picture's possible size, at least one
            // pixel wide and high; anything else means the whole picture
            double crop[4] = {};
            size = sizeof(crop);
            if (RegQueryValueExW(key, L"ScreenBackgroundCrop", nullptr, &type, reinterpret_cast<BYTE*>(crop), &size) == ERROR_SUCCESS
                && type == REG_BINARY && size == sizeof(crop)
                && std::all_of(std::begin(crop), std::end(crop), [](double v) { return std::isfinite(v) && std::fabs(v) <= 65536; })
                && crop[2] >= 1 && crop[3] >= 1)
                screen_settings.background_crop = { crop[0], crop[1], crop[2], crop[3] };
            // Stats page options (absent: the page as it always was)
            memset(path, 0, sizeof(path));
            size = sizeof(path) - sizeof(wchar_t);
            if (RegQueryValueExW(key, L"StatsTiles", nullptr, &type, reinterpret_cast<BYTE*>(path), &size) == ERROR_SUCCESS
                && type == REG_SZ)
                screen_settings.stats.tiles = screen::StatsOptions::DecodeTiles(path);
            DWORD dw = 0;
            size = sizeof(dw);
            if (RegQueryValueExW(key, L"StatsFahrenheit", nullptr, &type, reinterpret_cast<BYTE*>(&dw), &size) == ERROR_SUCCESS
                && type == REG_DWORD)
                screen_settings.stats.fahrenheit = dw == 1;
            size = sizeof(dw);
            if (RegQueryValueExW(key, L"StatsClock", nullptr, &type, reinterpret_cast<BYTE*>(&dw), &size) == ERROR_SUCCESS
                && type == REG_DWORD && dw <= DWORD(screen::ClockFormat::Hours24))
                screen_settings.stats.clock = screen::ClockFormat(dw);
            size = sizeof(dw);
            if (RegQueryValueExW(key, L"StatsAccent", nullptr, &type, reinterpret_cast<BYTE*>(&dw), &size) == ERROR_SUCCESS
                && type == REG_DWORD && dw <= 0xFFFFFF)
                screen_settings.stats.accent = uint32_t(dw);
            RegCloseKey(key);
        }
        hdrlog::Write("Lighting: master %s, %zu device and %zu zone switches stored", master ? "on" : "off", device_on.size(),
                      zone_on.size());
    }

    void SaveLook()
    {
        if (!persist)
            return;
        auto d = EncodeLook(global);
        reg::Write(registry_path, "Look", REG_BINARY, &d, sizeof(d));
    }

    void SaveCustomColors()
    {
        if (!persist)
            return;
        DWORD d[custom_color_count];
        for (int i = 0; i < custom_color_count; i++)
            d[i] = custom_colors[i] ? DWORD(*custom_colors[i] & 0xFFFFFF) : 0xFFFFFFFF;
        reg::Write(registry_path, "CustomColors", REG_BINARY, d, sizeof(d));
    }

    void SaveGroupLook(Group g)
    {
        if (!persist)
            return;
        std::string name = Narrow(GroupId(g));
        if (!group_look[int(g)]) {
            reg::Delete(SubPath(key_groups), name);
            return;
        }
        auto d = EncodeLook(GroupLookLocked(g));
        reg::Write(SubPath(key_groups), name, REG_BINARY, &d, sizeof(d));
    }

    void SaveAdoptedGroups()
    {
        static_assert(GroupCount <= 32);
        if (!persist)
            return;
        DWORD mask = 0;
        for (int g = 0; g < GroupCount; g++)
            if (group_adopted[g] && group_look[g])
                mask |= (1u << g);
        if (mask)
            reg::WriteDword(registry_path, "AdoptedGroups", mask);
        else
            reg::Delete(registry_path, "AdoptedGroups");
    }

    void SaveSwitch(bool device, const std::string& key, bool on)
    {
        auto& saved = device ? saved_device_switches : saved_zone_switches;
        if (!saved.count(key)) {
            if (saved.size() >= max_switches)
                PruneUnlistedSaved(device);
            if (saved.size() >= max_switches) {
                if (!std::exchange(switch_cap_logged, true))
                    hdrlog::Write("Lighting: %zu %s switches are stored already; no more are kept", max_switches,
                                  device ? "device" : "zone");
                return;
            }
            saved.insert(key);
        }
        if (persist)
            reg::WriteDword(SubPath(device ? key_device_switches : key_zone_switches), key, on ? 1 : 0);
    }

    /* At the cap: forgets the stored switches of OpenRGB devices and zones that are not listed
     * now (mutex held). Without this, a server that keeps making up devices fills the cap for
     * good and no switch the user sets later is kept. What is listed always fits, since one
     * fetch is at most 128 controllers and 2048 zones; what is given up is the stored switch of
     * a real OpenRGB device that happens to be unplugged when the cap is reached. Only stored
     * entries other than the key being saved are erased, so a caller's iterator to that key,
     * or its range-for over device_on or zone_on, stays valid. */
    void PruneUnlistedSaved(bool device)
    {
        std::set<std::string> listed;
        for (const auto* list : { &orgb_devices, &native_devices })
            for (const auto& d : *list) {
                listed.insert(d.key);
                for (const auto& z : d.zones)
                    listed.insert(z.key);
            }
        auto& saved = device ? saved_device_switches : saved_zone_switches;
        auto& now = device ? device_on : zone_on;
        for (auto it = saved.begin(); it != saved.end();) {
            if (it->rfind("orgb|", 0) == 0 && !listed.count(*it)) {
                if (persist)
                    reg::Delete(SubPath(device ? key_device_switches : key_zone_switches), *it);
                now.erase(*it);
                it = saved.erase(it);
            } else {
                ++it;
            }
        }
    }

    /* Stores the switch of every zone of a device as it is now. Called wherever the device's
     * own switch is stored: a zone with nothing stored takes its device's switch when it is
     * found, so without this, the other zones of a device that came on with one of its zones
     * would come on too at the next start. (mutex held) */
    void SaveZoneSwitches(const DeviceView& d)
    {
        for (const auto& z : d.zones) {
            auto it = zone_on.find(z.key);
            SaveSwitch(false, z.key, it != zone_on.end() && it->second);
        }
    }

    void SaveZoneSwitches(const std::string& device_key)
    {
        for (const auto* list : { &orgb_devices, &native_devices })
            for (const auto& d : *list)
                if (d.key == device_key)
                    SaveZoneSwitches(d);
    }

    /* The device and zone switches. Only what the user set is stored (with the zones of a device
     * whose switch is stored), at most max_switches of each. A key that holds more anyway (one
     * value for every device and zone ever seen, which a program posing as OpenRGB could make
     * tens of thousands of long names, read back at every start and copied with every frame)
     * is read at most max_switch_scan values far and cut down, once, to the switches that change
     * anything: an off device, or an off zone of a device that is not on, is what a missing
     * switch means anyway. */
    void LoadSwitches()
    {
        DWORD device_total = 0, zone_total = 0;
        auto devices = reg::ReadAll(SubPath(key_device_switches), max_switch_scan, &device_total);
        auto zones = reg::ReadAll(SubPath(key_zone_switches), max_switch_scan, &zone_total);
        if (device_total <= max_switches && zone_total <= max_switches) {
            for (const auto& v : devices) {
                device_on[v.name] = reg::AsDword(v) != 0;
                saved_device_switches.insert(v.name);
            }
            for (const auto& v : zones) {
                zone_on[v.name] = reg::AsDword(v) != 0;
                saved_zone_switches.insert(v.name);
            }
            return;
        }
        for (const auto& v : devices) {
            bool on = reg::AsDword(v) != 0;
            if (on && device_on.size() < max_switches)
                device_on[v.name] = on;
        }
        auto device_is_on = [&](const std::string& zone) { // a zone's key is its device's key + "|..."
            for (size_t bar = zone.find('|'); bar != std::string::npos; bar = zone.find('|', bar + 1)) {
                auto it = device_on.find(zone.substr(0, bar));
                if (it != device_on.end())
                    return it->second;
            }
            return false;
        };
        for (const auto& v : zones) {
            bool on = reg::AsDword(v) != 0;
            if ((on || device_is_on(v.name)) && zone_on.size() < max_switches)
                zone_on[v.name] = on;
        }
        for (const auto& [k, on] : device_on)
            saved_device_switches.insert(k);
        for (const auto& [k, on] : zone_on)
            saved_zone_switches.insert(k);
        hdrlog::Write("Lighting: %lu device and %lu zone switches were stored; keeping the %zu and %zu that change anything",
                      device_total, zone_total, device_on.size(), zone_on.size());
        if (!persist)
            return;
        auto store = [&](const wchar_t* sub, const std::vector<reg::Value>& read, const std::map<std::string, bool>& kept) {
            std::wstring path = SubPath(sub);
            if (!reg::DeleteKey(path))
                for (const auto& v : read) // the key can't go: the values that aren't kept, one by one
                    if (!kept.count(v.name))
                        reg::Delete(path, v.name);
            for (const auto& [k, on] : kept)
                reg::WriteDword(path, k, on ? 1 : 0);
        };
        store(key_device_switches, devices, device_on);
        store(key_zone_switches, zones, zone_on);
    }

    /// Forgets the switches of OpenRGB devices and zones that are no longer listed and were
    /// never stored (mutex held): a server that keeps making up devices would otherwise grow
    /// these for as long as the tray runs
    void ForgetUnlistedOpenRGBSwitches()
    {
        std::set<std::string> listed;
        for (const auto& d : orgb_devices) {
            listed.insert(d.key);
            for (const auto& z : d.zones)
                listed.insert(z.key);
        }
        auto unlisted = [&](const std::string& key) { return key.rfind("orgb|", 0) == 0 && !listed.count(key); };
        std::erase_if(device_on, [&](const auto& e) { return unlisted(e.first) && !saved_device_switches.count(e.first); });
        std::erase_if(zone_on, [&](const auto& e) { return unlisted(e.first) && !saved_zone_switches.count(e.first); });
    }

    void SaveZoneLook(const std::string& key)
    {
        if (!persist)
            return;
        auto it = zone_look.find(key);
        if (it == zone_look.end()) {
            reg::Delete(SubPath(key_zone_looks), key);
            return;
        }
        auto d = EncodeLook(it->second);
        reg::Write(SubPath(key_zone_looks), key, REG_BINARY, &d, sizeof(d));
    }

    void SaveKeyColors(const std::string& key)
    {
        if (!persist)
            return;
        auto it = key_colors.find(key);
        if (it == key_colors.end())
            reg::Delete(SubPath(key_key_colors), key);
        else
            reg::WriteString(SubPath(key_key_colors), key, keycolors::Encode(it->second));
    }

    /// Stores (or, with none left, forgets) a zone's key colors; ShowKeyColorsLocked comes after
    /// (mutex held)
    void StoreKeyColorsLocked(const std::string& key, keycolors::Colors colors)
    {
        keycolors::Trim(colors);
        auto it = key_colors.find(key);
        if (it == key_colors.end() ? colors.empty() : it->second == colors)
            return;
        if (colors.empty()) {
            key_colors.erase(it);
        } else if (it != key_colors.end()) {
            it->second = std::move(colors);
        } else if (key_colors.size() < keycolors::max_zones) {
            key_colors.emplace(key, std::move(colors));
        } else {
            hdrlog::Write("Lighting: key colors of zone %s not stored: %zu zones have some already",
                          LogHash(key).c_str(), key_colors.size());
            return;
        }
        SaveKeyColors(key);
    }

    /// Every zone's key colors set to these, stored and shown (mutex held)
    void SetKeyColorsLocked(const keycolors::ByZone& to)
    {
        std::vector<std::string> gone;
        for (const auto& [k, c] : key_colors)
            if (!to.count(k))
                gone.push_back(k);
        for (const auto& k : gone)
            StoreKeyColorsLocked(k, {});
        for (const auto& [k, c] : to)
            StoreKeyColorsLocked(k, c);
        ShowKeyColorsLocked();
    }

    /// What the render threads show, after key_colors or key_preview changed (mutex held)
    void ShowKeyColorsLocked()
    {
        auto shown = std::make_shared<keycolors::ByZone>(key_colors);
        if (key_preview) {
            if (key_preview->second.empty())
                shown->erase(key_preview->first);
            else
                (*shown)[key_preview->first] = key_preview->second;
        }
        if (shown->empty())
            key_shown.reset();
        else
            key_shown = std::move(shown);
        // The rows' marks, at once
        for (auto* list : { &orgb_devices, &native_devices })
            for (auto& d : *list)
                for (auto& z : d.zones)
                    z.key_colors = HasKeyColorsLocked(z);
    }

    bool HasKeyColorsLocked(const ZoneView& z) const
    {
        if (key_colors.empty())
            return false;
        auto it = key_colors.find(z.whole.empty() ? z.key : z.whole);
        if (it == key_colors.end())
            return false;
        const auto& c = it->second;
        size_t from = std::min<size_t>(z.first, c.size());
        size_t to = z.whole.empty() ? c.size() : std::min<size_t>(size_t(z.first) + z.leds, c.size());
        return std::any_of(c.begin() + ptrdiff_t(from), c.begin() + ptrdiff_t(to), [](uint32_t v) { return v != keycolors::none; });
    }

    /// The looks changed and not written yet, written now (mutex held)
    void SaveLooksLocked()
    {
        if (std::exchange(look_unsaved, false))
            SaveLook();
        for (int g : group_looks_unsaved)
            SaveGroupLook(Group(g));
        for (const auto& key : zone_looks_unsaved)
            SaveZoneLook(key);
        if (!group_looks_unsaved.empty())
            SaveAdoptedGroups();
        group_looks_unsaved.clear();
        zone_looks_unsaved.clear();
    }

    void SaveMaster()
    {
        if (persist) {
            reg::WriteDword(registry_path, "OutputsEnabled", master ? 1 : 0);
            reg::WriteDword(registry_path, "LightsOut", lights_out ? 1 : 0);
        }
        // (the master changed: the 1 ms timer goes with it, before a thread sees the change)
        HoldTimer();
    }

    /* The 1 ms timer while an effect moves: a still color needs none, and it keeps the processor
     * from its deeper sleep. Where short waits are coarse without it, for as long as lights may be
     * lit: the master on, and somebody looking or an Identify flash still running (it shows in the
     * dark too; the timer is then kept until somebody is back). Mutex held, or before the threads
     * start; called before the threads are woken, so none paces a lit frame without it. */
    void HoldTimer()
    {
        if (!drive_outputs)
            return;
        uint64_t now = GetTickCount64();
        bool flashing = std::any_of(identify.begin(), identify.end(), [now](const auto& i) { return i.second > now; });
        timing::Hold(running && master && (!away || flashing) && (moving || moving_orgb || !timing::FineWaits()));
    }

    /// An effect started or stopped moving on this thread's devices (`which`: its member below)
    void Moves(bool& which, bool now)
    {
        if (std::exchange(which, now) != now)
            HoldTimer();
    }

    /* A header switched on gets its saved LED count now: one that was off when the count was set
     * was skipped then (mutex held; headers already at their count are left alone) */
    void ResizeOwedLocked()
    {
        if (!led_counts.empty() && !resize) {
            resize = true;
            resize_at = 0;
        }
    }

    /// Something was switched on: the master too (mutex held)
    void MasterOnLocked()
    {
        ResizeOwedLocked();
        if (master || !drive_outputs)
            return;
        master = true;
        lights_out = false;
        SaveMaster();
        hdrlog::Write("Lighting: master switch on");
        reconnect = true;
    }

    //------------------------------------------------------------------
    // Switches and looks (mutex held)

    Look GroupLookLocked(Group g) const
    {
        return group_look[int(g)] ? adoption::Over(*group_look[int(g)], global) : global;
    }

    Look ZoneLookLocked(const std::string& key, Group g) const
    {
        auto it = zone_look.find(key);
        return it != zone_look.end() ? adoption::Over(it->second, GroupLookLocked(g)) : GroupLookLocked(g);
    }

    /* A device (and its zones) as found: the stored switches, or for one never seen before the
     * default (off; a new zone of a device that is on follows the device). A default is not
     * stored: it is what a missing switch means, and the names come from the devices and from
     * whatever answers on OpenRGB's port (one value per made-up name would fill the user's
     * registry). */
    void Resolve(DeviceView& d)
    {
        auto dev = device_on.find(d.key);
        if (dev == device_on.end() && CarryOverSwitches(d))
            dev = device_on.find(d.key);
        if (dev == device_on.end()) {
            dev = device_on.emplace(d.key, false).first;
            hdrlog::Write("Lighting: new device %ls (%ls, %s): off until switched on",
                          LoggedName(d).c_str(), BackendName(d.backend), d.id_hash.c_str());
        }
        d.on = dev->second && d.supported;
        for (auto& z : d.zones) {
            auto zs = zone_on.find(z.key);
            if (zs == zone_on.end())
                zs = zone_on.emplace(z.key, dev->second).first;
            z.on = zs->second;
            auto lk = zone_look.find(z.key);
            z.look = lk != zone_look.end() ? std::optional<Look>(ZoneLookLocked(z.key, z.group)) : std::nullopt;
            z.driven = Outputs() && d.on && z.on;
            z.key_colors = HasKeyColorsLocked(z);
        }
    }

    /* Directly or through Synapse, the Razer devices are listed under other keys. The option
     * changes the way there, not what is lit: Synapse's one entry comes on when a Razer device was
     * on, and a device never seen before when that entry was. One with a switch of its own from
     * before keeps it. (mutex held) */
    void CarryRazer(const DeviceView& d)
    {
        if (d.backend == Backend::Razer && saved_device_switches.count(d.key))
            return;
        device_on[d.key] = true;
        SaveSwitch(true, d.key, true);
        for (const auto& z : d.zones)
            zone_on[z.key] = true;
        SaveZoneSwitches(d);
        hdrlog::Write("Lighting: %ls (%s) comes on: the Razer devices were on before the way to them changed", LoggedName(d).c_str(),
                      d.id_hash.c_str());
    }

    /* A device found under a key nothing is stored for: are its switches stored under an older
     * key of the same device (PortFreeKey), one that is not a device listed now? Then they are
     * moved to this key, with its zones' switches and looks, so a device that was on stays on
     * after Windows numbered it anew. When it was stored under several older keys (numbered anew
     * more than once), one that was on wins: nothing stored says which was switched last, and a
     * device left dark that was on is what this is here to prevent. Those
     * older keys are dropped when this is the only device of its kind listed; with two of the
     * same kind each takes one. (mutex held) */
    bool CarryOverSwitches(const DeviceView& d)
    {
        std::string kind = PortFreeKey(d.key);
        if (kind.empty())
            return false;
        std::vector<std::string> older;
        for (const auto& k : saved_device_switches)
            if (k != d.key && !listed_native.count(k) && PortFreeKey(k) == kind)
                older.push_back(k);
        if (older.empty())
            return false;
        std::string from = older.front();
        for (const auto& k : older)
            if (auto it = device_on.find(k); it != device_on.end() && it->second) {
                from = k;
                break;
            }
        bool on = device_on.count(from) && device_on.at(from);
        MoveStoredKey(from, d.key);
        size_t listed_alike = std::count_if(listed_native.begin(), listed_native.end(),
                                            [&](const std::string& k) { return PortFreeKey(k) == kind; });
        size_t dropped = 0;
        if (listed_alike <= 1)
            for (const auto& k : older)
                if (k != from) {
                    MoveStoredKey(k, {});
                    if (persist)
                        MoveKeyInPresets(k, d.key);
                    dropped++;
                }
        hdrlog::Write("Lighting: %ls (%s) is on USB under a new number; its switches carried over (%s)%s", LoggedName(d).c_str(),
                      d.id_hash.c_str(), on ? "on" : "off", dropped ? ", older numbers of it forgotten" : "");
        return true;
    }

    /// Moves a stored device key, its zones' switches and looks to another key, in the presets
    /// too, or forgets them when `to` is empty (mutex held)
    void MoveStoredKey(const std::string& from, const std::string& to)
    {
        auto move_switch = [&](bool device, const std::string& old_key, const std::string& new_key) {
            auto& now = device ? device_on : zone_on;
            auto& saved = device ? saved_device_switches : saved_zone_switches;
            const wchar_t* sub = device ? key_device_switches : key_zone_switches;
            auto it = now.find(old_key);
            bool on = it != now.end() && it->second;
            if (it != now.end())
                now.erase(it);
            saved.erase(old_key);
            if (persist)
                reg::Delete(SubPath(sub), old_key);
            if (!new_key.empty()) {
                now[new_key] = on;
                SaveSwitch(device, new_key, on);
            }
        };
        std::string zone_prefix = from + "|";
        std::vector<std::string> zones;
        for (const auto& k : saved_zone_switches)
            if (k.rfind(zone_prefix, 0) == 0)
                zones.push_back(k);
        for (const auto& k : zones)
            move_switch(false, k, to.empty() ? std::string() : to + k.substr(from.size()));
        std::vector<std::string> looks;
        for (const auto& [k, look] : zone_look)
            if (k.rfind(zone_prefix, 0) == 0)
                looks.push_back(k);
        for (const auto& k : looks) {
            Look l = zone_look[k];
            zone_look.erase(k);
            SaveZoneLook(k);
            if (!to.empty()) {
                std::string nk = to + k.substr(from.size());
                zone_look[nk] = l;
                SaveZoneLook(nk);
            }
        }
        if (auto moved = keycolors::MoveKey(key_colors, from, to); !moved.empty()) {
            for (const auto& k : moved)
                SaveKeyColors(k);
            ShowKeyColorsLocked();
        }
        if (undo)
            ready_scenes::MoveKey(*undo, from, to);
        move_switch(true, from, to);
        if (persist && !to.empty())
            MoveKeyInPresets(from, to);
    }

    /// The device's and the zone's own switches are both on
    bool OnLocked(const std::string& device, const std::string& zone) const
    {
        auto d = device_on.find(device);
        auto z = zone_on.find(zone);
        return d != device_on.end() && d->second && z != zone_on.end() && z->second;
    }

    /// Written to: switched on, or switched off after having been lit and held dark (native_lit)
    bool DrivenLocked(const std::string& device, const std::string& zone) const
    {
        return Outputs() && (OnLocked(device, zone) || native_lit.count(zone));
    }

    /// The name of an OpenRGB zone, or ours for one without a name (in the language in use)
    static std::wstring ZoneName(const ZoneView& z)
    {
        if (!z.name.empty())
            return z.name;
        if (z.key.ends_with("|device"))
            return T(L"Whole device"); // lang: the only row of a device that has no zones
        return lang::Fill(T(L"zone %1"), { std::to_wstring(z.index + 1) }); // lang: a row of LEDs that has no name, by its number
    }

    /* The zones of an OpenRGB device as they are listed: each zone whole, or as the parts it is
     * split into (mutex held). The parts follow the stored split in chain order, cut to the
     * LEDs the zone has now; LEDs left over after the last part form one more part. */
    std::vector<ZoneView> SplitZonesLocked(const std::vector<ZoneView>& whole) const
    {
        std::vector<ZoneView> out;
        for (const auto& z : whole) {
            auto sp = zone_split.find(z.key);
            if (sp == zone_split.end() || sp->second.empty() || !z.splittable) {
                out.push_back(z);
                out.back().name = ZoneName(z);
                continue;
            }
            const std::wstring zone_name = ZoneName(z);
            unsigned at = 0;
            size_t number = 0;
            auto add = [&](const std::wstring& name, unsigned leds, Group group) {
                number++;
                ZoneView p;
                p.key = PartKey(z.key, number);
                // lang: a part of a zone, by its number
                p.name = name.empty() ? lang::Fill(T(L"Part %1"), { std::to_wstring(number) }) : name;
                p.group = group;
                p.leds = leds;
                // lang: which LEDs of a zone: "13–24 of Channel 1"
                p.layout = lang::Fill(T(L"%1–%2 of %3"), { std::to_wstring(at + 1), std::to_wstring(at + leds), zone_name });
                p.index = z.index;
                p.whole = z.key;
                p.whole_name = zone_name;
                p.whole_leds = z.leds;
                p.first = at;
                at += leds;
                out.push_back(std::move(p));
            };
            for (const auto& part : sp->second) {
                if (at >= z.leds)
                    break;
                add(part.name, std::min(part.leds, z.leds - at), part.group);
            }
            if (at < z.leds)
                add(T(L"Rest"), z.leds - at, z.group); // lang: the LEDs that are in no part
        }
        return out;
    }

    //------------------------------------------------------------------
    // A frame's worth of settings, copied for the render threads

    struct Snapshot
    {
        bool outputs = false;
        Look global;
        std::array<std::optional<Look>, GroupCount> groups;
        std::map<std::string, Look> zone_look;
        std::map<std::string, bool> device_on, zone_on;
        std::map<std::string, uint64_t> identify;
        std::map<std::string, std::wstring> device_mode;
        int backlight = 80;
        screen::Settings screen;
        bool dark = false;            ///< the master switch is off: everything driven shows black
        bool away = false, gone = false; ///< ... or nobody is looking, or the PC goes to sleep (for the smart lights)
        float heat = 0.f;             ///< where the temperature Heat follows is, from cool (0) to hot (1)
        std::shared_ptr<const screen_colors::Grid> screen_grid; ///< what the Screen effect shows
        bool screen_waiting = false; ///< ... which has no picture yet, and none has failed: dark for that moment
        std::shared_ptr<const music::Levels> sound; ///< what Beat and Spectrum show (none yet: the glow)
        bool no_sound = false;        ///< ... there is no sound to follow: the look's own color
        std::optional<Group> alert_group;
        uint32_t alert_color = 0;
        std::set<std::string> held;   ///< zones switched off and held dark
        std::shared_ptr<const keycolors::ByZone> key_colors; ///< colors of single LEDs; null: none

        /// A zone's key colors as they show now
        struct KeyPaint
        {
            const keycolors::Colors* colors = nullptr;
            float level = 1.f;
            /// The color of an LED (its number in the whole zone) the look makes `under`
            uint32_t operator()(size_t led, uint32_t under) const { return keycolors::Over(colors, level, led, under); }
        };
        /// `whole`: the zone's key, or for a part that of the zone it is part of. `full_level`: as
        /// for Color. An alert and the dark go over them.
        KeyPaint Keys(const std::string& zone, const std::string& whole, Group g, bool full_level = false) const
        {
            if (!key_colors)
                return {};
            auto it = key_colors->find(whole);
            if (it == key_colors->end())
                return {};
            Look look = ZoneLook(zone, g);
            if (look.brightness <= 0 || Alerting(g, look))
                return {};
            float b = full_level ? 1.f : look.brightness / 100.f; // (the curve of Render)
            return { &it->second, b * b };
        }

        bool Driven(const std::string& device, const std::string& zone) const
        {
            if (!outputs)
                return false;
            if (held.count(zone))
                return true;
            auto d = device_on.find(device);
            auto z = zone_on.find(zone);
            return d != device_on.end() && d->second && z != zone_on.end() && z->second;
        }
        Look ZoneLook(const std::string& zone, Group g) const
        {
            if (dark || held.count(zone)) {
                Look off;
                off.brightness = 0;
                off.color = 0x000000; // a built-in mode without a brightness shows black, not the default white
                off.effect = Effect::Off;
                return off;
            }
            const Look parent = groups[int(g)] ? adoption::Over(*groups[int(g)], global) : global;
            auto it = zone_look.find(zone);
            return it != zone_look.end() ? adoption::Over(it->second, parent) : parent;
        }
        bool Identifying(const std::string& device, const std::string& zone, uint64_t now) const
        {
            for (const std::string* k : { &device, &zone }) {
                auto it = identify.find(*k);
                if (it != identify.end() && it->second > now)
                    return true;
            }
            return false;
        }
        bool Animated(const std::string& zone, Group g) const
        {
            Effect effect = ZoneLook(zone, g).effect;
            return IsMusic(effect) ? !no_sound && sound && sound->moving : IsAnimated(effect);
        }
        /// Whether a group's alert shows on a zone with this look (see Engine::SetAlert)
        bool Alerting(Group g, const Look& look) const
        {
            return adoption::AlertShows(alert_group, g, look);
        }
        /// Color of LED i of n in a zone. `full_level`: at full level whatever the look's level
        /// (still black at level 0), for a device that is sent the level apart from its colors.
        /// `slow`: the device takes only a few colors a second (Beat and Spectrum are calmer there)
        uint32_t Color(const std::string& zone, Group g, unsigned i, unsigned n, double t, bool full_level = false,
                       bool slow = false) const
        {
            Look look = ZoneLook(zone, g);
            if (Alerting(g, look))
                return alert_color;
            if (full_level && look.brightness > 0)
                look.brightness = 100;
            float x = n > 1 ? i / float(n - 1) : 0.f;
            if (look.effect == Effect::Screen) {
                // (no picture yet: the look's own color)
                Look shown = look;
                shown.effect = Effect::Static;
                if (screen_grid)
                    shown.color = n > 1 ? screen_grid->At(x) : screen_grid->overall;
                else if (screen_waiting)
                    shown.color = 0;
                return Render(shown, t, x, heat);
            }
            if (IsMusic(look.effect)) {
                Look shown = look;
                shown.effect = Effect::Static;
                if (no_sound)
                    return Render(shown, t, x, heat);
                static const music::Shown at_rest;
                const music::Shown& now = sound ? sound->For(look.speed) : at_rest;
                music::Light light = look.effect == Effect::Beat ? music::BeatLight(now, slow) : music::SpectrumLight(now, x, n <= 1, slow);
                shown.color = Blend(look.color, look.color2, light.mix);
                return Scale(Render(shown, t, x, heat), light.level);
            }
            return Render(look, t, x, heat);
        }
    };

    Snapshot TakeSnapshot()
    {
        std::lock_guard lock(mutex);
        Snapshot s;
        s.outputs = Outputs();
        s.global = global;
        s.groups = group_look;
        s.zone_look = zone_look;
        s.device_on = device_on;
        s.zone_on = zone_on;
        s.identify = identify;
        s.device_mode = device_mode;
        s.key_colors = key_shown;
        s.dark = !master || away;
        s.away = master && away;
        s.gone = pc_gone;
        s.heat = heat_step / float(heat_steps);
        s.screen_grid = screen_sampler.Latest();
        s.screen_waiting = !s.screen_grid && !screen_sampler.Failed();
        s.sound = music_sampler.Latest();
        s.no_sound = music_sampler.Failed();
        s.alert_group = alert_group;
        s.alert_color = alert_color;
        for (const auto& [zone, device] : native_lit)
            if (!OnLocked(device, zone))
                s.held.insert(zone);
        s.backlight = s.dark ? 0 : screen_backlight;
        s.screen = screen_settings;
        return s;
    }

    //------------------------------------------------------------------
    // OpenRGB

    static bool HasDirect(const orgb::Controller& c)
    {
        for (const auto& m : c.modes) {
            std::string n = m.name;
            std::transform(n.begin(), n.end(), n.begin(), ::tolower);
            if (n == "direct" || n == "custom")
                return true;
        }
        return false;
    }

    /// The device list from OpenRGB's controllers (OpenRGB thread)
    void BuildOpenRGBDevices()
    {
        std::vector<DeviceView> list;
        std::vector<std::string> keys;
        std::map<std::string, std::string> vendors;
        std::set<std::string> used;
        std::set<uint32_t> usb_ids;
        std::map<std::string, Grid> grids;
        for (const auto& c : controllers) {
            if (uint32_t usb = UsbIdIn(c.location))
                usb_ids.insert(usb);
            DeviceView d;
            d.backend = Backend::OpenRGB;
            d.name = Widen(c.name);
            while (!d.name.empty() && iswspace(d.name.back()))
                d.name.pop_back();
            d.kind = OpenRGBTypeName(c.type);
            std::string id = c.serial.empty() ? c.location : c.serial;
            d.key = "orgb|" + c.name + "|" + id;
            if (used.count(d.key))
                d.key += "|" + c.location; // two controllers with one serial: the place tells them apart
            used.insert(d.key);
            d.id_hash = environment::ShortHash(id);
            d.direct = HasDirect(c);
            d.can_identify = d.direct;
            if (!d.direct)
                for (const auto& m : c.modes)
                    d.modes.push_back(Widen(m.name));
            if (ContainsI(c.vendor, "razer") || ContainsI(c.name, "razer") || ContainsI(c.name, "lian li")
                || ContainsI(c.vendor, "lian li") || ContainsI(c.vendor, "alienware") || ContainsI(c.name, "alienware"))
                d.note = TLater(L"Lightswitch can also control this device directly. Turn on only one of the two.");
            std::set<std::string> zone_names;
            size_t first_led = 0;
            Group first = Group::Other;
            for (size_t zi = 0; zi < c.zones.size(); zi++) {
                const auto& z = c.zones[zi];
                ZoneView v;
                std::string zname = z.name.empty() ? "zone " + std::to_string(zi + 1) : z.name;
                if (!zone_names.insert(zname).second)
                    zname += " #" + std::to_string(zi + 1);
                v.key = d.key + "|" + zname;
                if (!z.name.empty())
                    v.name = Widen(zname); // (else: see ZoneName)
                v.group = OpenRGBGroup(c, z);
                v.leds = z.leds_count;
                v.layout = z.type == 0 ? TLater(L"single") : z.type == 2 ? TLater(L"matrix") : TLater(L"linear"); // lang: how LEDs lie
                v.resizable = z.IsResizable();
                v.leds_min = z.leds_min;
                v.leds_max = z.leds_max;
                v.index = unsigned(zi);
                v.splittable = z.type == 1 && z.leds_count >= 2 && HasDirect(c); // a line of LEDs
                if (zi == 0)
                    first = v.group;
                if (d.direct && z.leds_count > 1) {
                    // Kept where it says more than the plain order of the chain
                    Grid grid { z.matrix_width, z.matrix_height, z.matrix, c.LedNames(first_led, z.leds_count) };
                    if (!grid.leds.empty()
                        || std::any_of(grid.names.begin(), grid.names.end(), [](const auto& n) { return n.rfind("Key: ", 0) == 0; }))
                        grids[v.key] = std::move(grid);
                }
                first_led += z.leds_count;
                d.zones.push_back(std::move(v));
            }
            // A board's row sits under Motherboard even when its first zone is a header
            d.group = c.type == orgb::DEVICE_TYPE_MOTHERBOARD ? Group::Motherboard : first;
            if (c.zones.empty()) {
                // No zone at all (some controllers have only modes): one for the whole device
                ZoneView v;
                v.key = d.key + "|device";
                v.name.clear(); // (see ZoneName)
                v.group = OpenRGBGroup(c, orgb::Zone {});
                v.leds = c.num_leds;
                d.group = v.group;
                d.zones.push_back(std::move(v));
            }
            if (!d.direct)
                d.state = TLater(L"Built-in modes only"); // lang: max 40
            vendors[d.key] = c.vendor + " " + c.name;
            keys.push_back(d.key);
            list.push_back(std::move(d));
        }
        std::lock_guard lock(mutex);
        orgb_whole.clear();
        for (size_t i = 0; i < list.size(); i++) {
            const auto& c = controllers[i];
            auto& d = list[i];
            orgb_whole[d.key] = d.zones;
            d.zones = SplitZonesLocked(d.zones);
            Resolve(d);
            if (!d.direct) {
                auto m = device_mode.find(d.key);
                d.mode = c.active_mode;
                if (m != device_mode.end())
                    for (size_t k = 0; k < d.modes.size(); k++)
                        if (d.modes[k] == m->second)
                            d.mode = int(k);
            }
        }
        orgb_devices = std::move(list);
        orgb_usb_ids = std::move(usb_ids);
        orgb_grids = std::move(grids);
        controller_keys = std::move(keys);
        ForgetUnlistedOpenRGBSwitches();
        // (Only the devices listed now: the map was only ever looked up for those, and kept
        // every name a server had ever sent)
        vendor_of = std::move(vendors);
    }

    /// Whether OpenRGB is on this PC and complete: one installed in this run gets half a minute, as
    /// its installer writes the program before the files it needs
    bool OpenRGBReady(uint64_t now)
    {
        if (FindOpenRGB().empty()) {
            orgb_missing = true;
            orgb_found_at = 0;
            return false;
        }
        if (!orgb_missing)
            return true;
        if (!orgb_found_at)
            orgb_found_at = now;
        return now - orgb_found_at >= 30000;
    }

    /// The controllers are replaced or gone: nothing is held back for them any more
    void ForgetSlowBus()
    {
        slow_bus = {};
        orgb_owed.clear();
    }

    void RefreshControllers()
    {
        ForgetSlowBus();
        std::vector<orgb::Controller> list;
        if (!openrgb.GetControllers(list)) {
            controllers.clear();
            controller_keys.clear();
            last_zone_colors.clear();
            custom_mode_set.clear();
            orgb_mode_sent.clear();
            return;
        }
        controllers = std::move(list);
        last_zone_colors.clear();
        custom_mode_set.clear();
        orgb_mode_sent.clear();
        last_controller_refresh = GetTickCount64();
        hdrlog::Write("OpenRGB: %zu controllers", controllers.size());
        for (const auto& c : controllers) {
            hdrlog::Write("  [%d] %s | vendor %s | %zu modes, active %d%s", c.type, c.name.c_str(), c.vendor.c_str(), c.modes.size(),
                          c.active_mode, HasDirect(c) ? "" : " | no direct mode");
            for (const auto& z : c.zones)
                hdrlog::Write("      zone '%s' type %d leds %u (%u-%u) flags %x", z.name.c_str(), z.type, z.leds_count, z.leds_min,
                              z.leds_max, z.flags);
        }
        BuildOpenRGBDevices();
        ApplyZoneSizes();
        {
            std::lock_guard lock(mutex);
            switches_changed = true;
        }
    }

    /// Saved LED counts for addressable headers that are driven, then the controller data again
    void ApplyZoneSizes()
    {
        if (!Outputs())
            return;
        std::map<std::string, unsigned> wanted;
        std::vector<DeviceView> devs;
        {
            std::lock_guard lock(mutex);
            wanted = led_counts;
            devs = orgb_devices;
            // (the switches as they are now: the rows' own flags are brought up to date later in the pass)
            for (auto& d : devs)
                for (auto& z : d.zones)
                    z.driven = DrivenLocked(d.key, z.key);
        }
        bool resized = false;
        for (uint32_t ci = 0; ci < controllers.size() && ci < devs.size(); ci++) {
            const auto& c = controllers[ci];
            std::set<uint32_t> done;
            for (const auto& v : devs[ci].zones) { // (the parts of a split zone are rows of one zone)
                uint32_t zi = v.index;
                if (zi >= c.zones.size() || !v.driven || done.count(zi))
                    continue;
                const auto& z = c.zones[zi];
                auto it = wanted.find(v.whole.empty() ? v.key : v.whole);
                if (it != wanted.end() && z.IsResizable() && it->second != z.leds_count && it->second >= z.leds_min
                    && it->second <= z.leds_max) {
                    hdrlog::Write("OpenRGB: resizing %s / %s to %u LEDs", c.name.c_str(), z.name.c_str(), it->second);
                    openrgb.ResizeZone(ci, zi, it->second);
                    done.insert(zi);
                    resized = true;
                }
            }
        }
        if (!resized)
            return;
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        std::vector<orgb::Controller> again;
        if (openrgb.GetControllers(again)) {
            controllers = std::move(again);
            last_zone_colors.clear();
            BuildOpenRGBDevices();
        }
    }

    /// The color, brightness and speed of a built-in mode from a look
    static orgb::Mode ModeWithLook(orgb::Mode m, const Look& look)
    {
        // OpenRGB 1.0 and later refuse a mode whose colors don't fit colors_min..colors_max
        // (RGBController::SetModeValuesFromMode): a list that came empty is filled to the minimum
        if ((m.flags & orgb::MODE_FLAG_HAS_MODE_SPECIFIC_COLOR) && m.colors.size() < m.colors_min && m.colors_min <= 64)
            m.colors.resize(m.colors_min);
        if ((m.flags & orgb::MODE_FLAG_HAS_MODE_SPECIFIC_COLOR) && !m.colors.empty()) {
            uint32_t rgb = look.effect == Effect::Off ? 0 : look.color;
            uint32_t c = orgb::MakeColor(uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb));
            for (auto& col : m.colors)
                col = c;
            m.color_mode = orgb::MODE_COLORS_MODE_SPECIFIC;
        }
        auto range = [](uint32_t lo, uint32_t hi, int percent) {
            double v = double(lo) + (double(hi) - double(lo)) * std::clamp(percent, 0, 100) / 100.0;
            return uint32_t(std::lround(v));
        };
        if (m.flags & orgb::MODE_FLAG_HAS_BRIGHTNESS)
            m.brightness = range(m.brightness_min, m.brightness_max, look.effect == Effect::Off ? 0 : look.brightness);
        if (m.flags & orgb::MODE_FLAG_HAS_SPEED)
            m.speed = range(m.speed_min, m.speed_max, look.speed);
        return m;
    }

    /* Direct mode for the controllers that are driven, the chosen built-in mode for those
     * without direct control, and the mode they had before for those switched off again
     * (OpenRGB thread). Nothing for a controller that was never switched on. */
    void ApplyModes(const Snapshot& s)
    {
        std::vector<DeviceView> devs;
        {
            std::lock_guard lock(mutex);
            devs = orgb_devices;
        }
        for (uint32_t ci = 0; ci < controllers.size() && ci < devs.size(); ci++) {
            const auto& c = controllers[ci];
            const auto& d = devs[ci];
            bool driven = false;
            Group g = d.group;
            for (const auto& z : d.zones)
                if (s.Driven(d.key, z.key)) {
                    driven = true;
                    g = z.group;
                }
            if (driven) {
                if (!orgb_original.count(d.key) && c.active_mode >= 0 && size_t(c.active_mode) < c.modes.size())
                    orgb_original[d.key] = { c.active_mode, c.modes[c.active_mode] };
                if (d.direct) {
                    if (!custom_mode_set.count(d.key)) {
                        openrgb.SetCustomMode(ci);
                        custom_mode_set.insert(d.key);
                        hdrlog::Write("OpenRGB: %s in direct mode", c.name.c_str());
                    }
                } else if (d.mode >= 0 && size_t(d.mode) < c.modes.size()) {
                    orgb::Mode m = ModeWithLook(c.modes[d.mode], s.ZoneLook(d.zones.empty() ? std::string() : d.zones[0].key, g));
                    char sig[160];
                    snprintf(sig, sizeof(sig), "%d|%u|%u|%u|%zu", d.mode, m.speed, m.brightness, m.colors.empty() ? 0 : m.colors[0],
                             m.colors.size());
                    if (orgb_mode_sent[d.key] != sig) {
                        orgb_mode_sent[d.key] = sig;
                        openrgb.UpdateMode(ci, d.mode, m);
                        hdrlog::Write("OpenRGB: %s set to its own mode \"%s\"", c.name.c_str(), c.modes[d.mode].name.c_str());
                    }
                }
            } else if (orgb_original.count(d.key)) {
                HandBack(ci, d.key, true);
            }
        }
    }

    /* Put back the mode a controller had before Lightswitch drove it. `dark`: it was switched
     * off (not: Lightswitch is quitting), so when that mode is the direct one, which shows
     * whatever was sent last, the zones Lightswitch lit are darkened first. */
    void HandBack(uint32_t ci, const std::string& key, bool dark)
    {
        auto it = orgb_original.find(key);
        if (it == orgb_original.end())
            return;
        if (ci < controllers.size() && openrgb.IsConnected()) {
            std::string mode = it->second.second.name;
            std::transform(mode.begin(), mode.end(), mode.begin(), ::tolower);
            if (dark && (mode == "direct" || mode == "custom")) {
                std::vector<DeviceView> devs;
                {
                    std::lock_guard lock(mutex);
                    devs = orgb_devices;
                }
                const auto& c = controllers[ci];
                for (uint32_t zi = 0; ci < devs.size() && zi < c.zones.size(); zi++)
                    for (const auto& v : devs[ci].zones)
                        if (v.index == zi && orgb_lit.count(v.whole.empty() ? v.key : v.whole) && c.zones[zi].leds_count) {
                            openrgb.UpdateZoneLEDs(ci, zi, std::vector<uint32_t>(c.zones[zi].leds_count, 0));
                            break;
                        }
            }
            openrgb.UpdateMode(ci, it->second.first, it->second.second);
            hdrlog::Write("OpenRGB: %s handed back (its mode \"%s\" again)", controllers[ci].name.c_str(), it->second.second.name.c_str());
        }
        orgb_original.erase(it);
        custom_mode_set.erase(key);
        orgb_mode_sent.erase(key);
        std::erase_if(orgb_lit, [&](const std::string& zone) { return zone.rfind(key + "|", 0) == 0; });
        // What its zones show now is not what was sent last: switched on again, they get their
        // colors at once (not only with the next periodic resend, up to ten seconds later)
        std::erase_if(last_zone_colors, [&](const auto& zone) { return zone.first.rfind(key + "|", 0) == 0; });
    }

    void RescanOpenRGB(const char* why)
    {
        if (!Outputs()) {
            std::lock_guard lock(mutex);
            rescan_due = 0;
            rescan_why.clear();
            return;
        }
        bool ok = openrgb.RequestRescan();
        hdrlog::Write("OpenRGB: %s: asking it to look for its devices again%s", why, ok ? "" : " (the request failed)");
        orgb_rescan_at = GetTickCount64();
        std::lock_guard lock(mutex);
        rescan_due = 0;
        rescan_why.clear();
    }

    bool AutoRestartOpenRGB(uint64_t now, const char* why)
    {
        if (now < next_auto_restart) {
            hdrlog::Write("OpenRGB: %s; it was restarted less than an hour ago, so leaving it", why);
            return false;
        }
        if (!Outputs()) {
            hdrlog::Write("OpenRGB: %s; not restarting it (Lightswitch isn't driving lighting)", why);
            return false;
        }
        bool ours = false;
        {
            std::lock_guard lock(child_mutex);
            ours = orgb_child && WaitForSingleObject(orgb_child, 0) == WAIT_TIMEOUT;
        }
        if (!OpenRGBServiceExists() && !ours) {
            hdrlog::Write("OpenRGB: %s; it runs as an app Lightswitch didn't start, so it has to be restarted by hand", why);
            next_auto_restart = now + 60 * 60 * 1000;
            return false;
        }
        if (!ours) {
            // Its service: restarting it takes a UAC prompt, which is only shown when the user asks
            hdrlog::Write("OpenRGB: %s; restarting its service needs administrator rights, so leaving it", why);
            return false;
        }
        next_auto_restart = now + 60 * 60 * 1000;
        hdrlog::Write("OpenRGB: %s; restarting it", why);
        return RestartOpenRGB();
    }

    void WatchOpenRGB(uint64_t now, uint64_t device_change)
    {
        if (!openrgb.IsConnected()) {
            orgb_short_since = orgb_unresponsive_since = 0;
            return;
        }
        if (openrgb.IsUnresponsive()) {
            if (!orgb_unresponsive_since)
                orgb_unresponsive_since = now;
            else if (now - orgb_unresponsive_since >= 30000 && !orgb_unresponsive_handled) {
                orgb_unresponsive_handled = true;
                AutoRestartOpenRGB(now, "OpenRGB stopped answering half a minute ago");
            }
            return;
        }
        orgb_unresponsive_since = 0;
        orgb_unresponsive_handled = false;
        size_t have = controllers.size();
        if (have >= orgb_peak) {
            orgb_peak = have;
            orgb_short_since = 0;
            return;
        }
        if (!orgb_short_since)
            orgb_short_since = now;
        if (orgb_rescan_at && now - orgb_rescan_at < 60000)
            return;
        char why[160];
        snprintf(why, sizeof(why), "%zu of %zu devices gone from OpenRGB's list", orgb_peak - have, orgb_peak);
        if (orgb_rescan_at < orgb_short_since) {
            if (now - orgb_short_since < 20000)
                return;
            RescanOpenRGB(why);
            return;
        }
        bool unplugged = device_change && (orgb_short_since > device_change ? orgb_short_since - device_change
                                                                           : device_change - orgb_short_since) < 30000;
        if (unplugged)
            hdrlog::Write("OpenRGB: %s; a USB device came or went around then, so leaving it", why);
        else if (AutoRestartOpenRGB(now, why)) {
            orgb_short_since = 0;
            return;
        }
        orgb_peak = have;
        orgb_short_since = 0;
    }

    void MaintainOpenRGB(uint64_t now)
    {
        bool force_reconnect = false, do_resize = false;
        uint64_t rescan_at = 0, device_change = 0;
        std::string why;
        {
            std::lock_guard lock(mutex);
            force_reconnect = std::exchange(reconnect, false);
            if (resize && now >= resize_at) {
                resize = false;
                do_resize = true;
            }
            rescan_at = rescan_due;
            device_change = last_device_change;
            why = rescan_why;
            if (rescan_at && now > rescan_at && now - rescan_at > 120000)
                rescan_due = rescan_at = 0;
        }
        if (rescan_at && now >= rescan_at && openrgb.IsConnected() && !force_reconnect)
            RescanOpenRGB(why.empty() ? "asked to" : why.c_str());
        if (!force_reconnect && openrgb.IsConnected() && do_resize)
            ApplyZoneSizes();
        if (force_reconnect && openrgb.IsConnected() && now - last_connect_tick < 3000) {
            std::lock_guard lock(mutex);
            reconnect = true;
            force_reconnect = false;
        }
        if (force_reconnect) {
            openrgb.ResetProtocol();
            openrgb.Disconnect();
            next_connect = 0;
        }
        if (!openrgb.IsConnected()) {
            // (the device rows go too when a failed fetch emptied the controllers before the disconnect)
            bool listed = false;
            {
                std::lock_guard lock(mutex);
                listed = !orgb_devices.empty();
            }
            if (!controllers.empty() || listed) {
                controllers.clear();
                ForgetSlowBus();
                controller_keys.clear();
                last_zone_colors.clear();
                custom_mode_set.clear();
                orgb_mode_sent.clear();
                orgb_lit.clear();
                std::lock_guard lock(mutex);
                orgb_devices.clear();
                orgb_whole.clear();
                orgb_grids.clear();
                orgb_usb_ids.clear();
            }
            CheckOurOpenRGBEndedAtOnce();
            orgb_all_networks = false;
            if (now >= next_connect) {
                // (with OpenRGB nowhere, not installed, a service or running, once a minute is enough;
                // Rescan and switching Lighting on still try at once)
                bool nowhere = FindOpenRGB().empty() && !OpenRGBServiceExists() && !ProcessRunning(L"OpenRGB.exe");
                // (there but not running for a good while, and nobody looking: it may never be started)
                bool calm = false;
                if (!nowhere && connect_failures >= 30) {
                    std::lock_guard lock(mutex);
                    calm = !openrgb_restarting && !Watched(now);
                }
                next_connect = now + (nowhere ? 60000 : calm ? 15000 : 4000);
                if (openrgb.Connect("127.0.0.1", openrgb_port, 300)) {
                    last_connect_tick = now;
                    hdrlog::Write("OpenRGB: connected (after %d failed attempts)", connect_failures);
                    /* A server Lightswitch did not start with "--server-host 127.0.0.1" may listen on
                     * every network: said, and still used (OpenRGB's own setting decides it) */
                    if (!OurOpenRGBRunning()) {
                        int any = ListeningOnAllNetworks(openrgb_port);
                        orgb_all_networks = any != 0;
                        if (any)
                            hdrlog::Write("OpenRGB: this server listens on all networks (port %u on %s), so other devices may "
                                          "reach it unless a firewall blocks the port; OpenRGB's SDK server host setting (or "
                                          "its --server-host option) decides where it listens. Lightswitch still uses it",
                                          unsigned(openrgb_port), any == 3 ? "0.0.0.0 and ::" : any == 1 ? "0.0.0.0" : "::");
                    }
                    connect_failures = 0;
                    orgb_peak = 0;
                    orgb_short_since = orgb_rescan_at = orgb_unresponsive_since = 0;
                    orgb_settle_at = now + 5000;
                    RefreshControllers();
                    std::lock_guard lock(mutex);
                    dirty_orgb = true;
                } else if (++connect_failures == 1) {
                    hdrlog::Write("OpenRGB: can't connect to 127.0.0.1:6742 (service %s, app %s)",
                                  OpenRGBServiceExists() ? "installed" : "not installed",
                                  FindOpenRGB().empty() ? "not found" : "found");
                } else if (connect_failures >= 2 && !auto_started && Outputs() && OpenRGBReady(now)) {
                    // Installed as an app (not a service) and not running: start its server in
                    // the background, once the user has switched lighting on. Once a run, from
                    // when it is there: it may be installed while Lightswitch runs.
                    auto_started = true;
                    if (!OpenRGBServiceExists() && !ProcessRunning(L"OpenRGB.exe"))
                        LaunchOpenRGB();
                }
            }
        } else if (openrgb.CheckDeviceListChanged()) {
            hdrlog::Write("OpenRGB: device list changed");
            orgb_settle_at = now + 5000;
            RefreshControllers();
            std::lock_guard lock(mutex);
            dirty_orgb = true;
        } else if (orgb_settle_at && now >= orgb_settle_at) {
            orgb_settle_at = 0;
            if (!controllers.empty()) {
                hdrlog::Write("OpenRGB: device list settled (%zu devices); direct mode and colors once more", controllers.size());
                custom_mode_set.clear();
                orgb_mode_sent.clear();
                last_zone_colors.clear();
                orgb_log_sends = true;
                std::lock_guard lock(mutex);
                dirty_orgb = true;
            }
        } else if (controllers.empty() && now - last_controller_refresh > 5000) {
            RefreshControllers();
            last_controller_refresh = now;
            if (!controllers.empty()) {
                std::lock_guard lock(mutex);
                dirty_orgb = true;
            }
        }
        if (!openrgb.IsConnected() && !controllers.empty())
            hdrlog::Write("OpenRGB: connection lost");
        WatchOpenRGB(now, device_change);
    }

    /// The OpenRGB part of a frame (OpenRGB thread). Returns whether anything animates.
    bool RenderOpenRGB(const Snapshot& s, bool full, bool resend)
    {
        double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        uint64_t now = GetTickCount64();
        bool animating = false;
        bool log_sends = orgb_log_sends && full;
        std::string sent_log;
        orgb_moves = false;
        if (!openrgb.IsConnected())
            return false;
        std::vector<DeviceView> devs;
        {
            std::lock_guard lock(mutex);
            devs = orgb_devices;
        }
        for (uint32_t ci = 0; ci < controllers.size() && ci < devs.size(); ci++) {
            const auto& c = controllers[ci];
            const auto& d = devs[ci];
            if (!d.direct)
                continue; // its own mode does the work (ApplyModes)
            bool held = custom_mode_set.count(d.key) != 0; // in direct mode: one of its zones is driven
            const bool ready = openrgb.Ready(ci); // (else its colors wait: OpenRGB is still busy with those before)
            bool sent_any = false;
            for (uint32_t zi = 0; zi < c.zones.size(); zi++) {
                const auto& z = c.zones[zi];
                // The zone's row, or the rows of the parts it is split into
                std::vector<const ZoneView*> views;
                for (const auto& v : d.zones)
                    if (v.index == zi)
                        views.push_back(&v);
                if (z.leds_count == 0 || views.empty())
                    continue;
                bool split = !views[0]->whole.empty();
                const std::string& zone_key = split ? views[0]->whole : views[0]->key;
                auto ident = [&](const ZoneView& v) {
                    return s.Identifying(d.key, v.key, now) || (split && s.Identifying(zone_key, zone_key, now));
                };
                bool driven = false, anim = false, identifying = false;
                for (const auto* v : views) {
                    if (!s.Driven(d.key, v->key))
                        continue;
                    driven = true;
                    identifying |= ident(*v);
                    anim |= s.Animated(v->key, v->group);
                }
                anim |= identifying;
                if (!driven) {
                    orgb_owed.erase(zone_key);
                    slow_bus.Leave(ci, zone_key);
                    // Switched off while the rest of its controller stays on: dark, once
                    if (held && orgb_lit.erase(zone_key)) {
                        last_zone_colors.erase(zone_key);
                        openrgb.UpdateZoneLEDs(ci, zi, std::vector<uint32_t>(z.leds_count, 0));
                    }
                    continue;
                }
                animating |= anim;
                orgb_moves |= anim;
                bool owed = orgb_owed.count(zone_key) != 0; // its newest colors are still to go out (see below)
                if (!full && !anim && !owed)
                    continue;
                std::vector<uint32_t> colors(z.leds_count, 0); // (a part that is off stays dark)
                const bool slow = c.location.rfind("I2C", 0) == 0;
                static const uint32_t ident_palette[] = { 0xFF0000, 0xFF8000, 0xFFFF00, 0x00FF00, 0x00FFFF,
                                                          0x0000FF, 0x8000FF, 0xFF00FF, 0xFFFFFF };
                bool ident_on = std::fmod(t, 1.0) < 0.75;
                for (size_t vi = 0; vi < views.size(); vi++) {
                    const ZoneView& v = *views[vi];
                    if (!s.Driven(d.key, v.key))
                        continue;
                    uint32_t first = split ? std::min<uint32_t>(v.first, z.leds_count) : 0;
                    uint32_t n = split ? std::min<uint32_t>(v.leds, z.leds_count - first) : z.leds_count;
                    bool flash = ident(v);
                    auto keys = s.Keys(v.key, zone_key, v.group);
                    for (uint32_t i = 0; i < n; i++) {
                        uint32_t rgb;
                        if (flash) // each part (each 12-LED fan of a whole zone) a color of its own: the order along the chain shows
                            rgb = ident_on ? ident_palette[(split ? vi : n > 12 ? i / 12 : 8) % std::size(ident_palette)] : 0;
                        else
                            rgb = keys(first + i, s.Color(v.key, v.group, i, n, t, false, slow));
                        colors[first + i] = orgb::MakeColor(uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb));
                    }
                }
                // Only what changed: SMBus devices (RAM, board, GPU) are slow
                auto& last = last_zone_colors[zone_key];
                if (!resend && last == colors) {
                    orgb_owed.erase(zone_key);
                    slow_bus.Leave(ci, zone_key);
                    continue;
                }
                if (!ready) {
                    orgb_owed.insert(zone_key);
                    animating = true;
                    continue;
                }
                if (slow) {
                    /* At most four updates a second, the zones taking turns. One that comes sooner is owed, not dropped:
                     * the passes that follow send it as soon as the pause is over. (Dropped, the
                     * last step of a change - the black of "off" right after a brightness
                     * change - waited for the periodic resend, up to ten seconds.) */
                    if (!slow_bus.Turn(ci, zone_key, now, resend || identifying)) {
                        orgb_owed.insert(zone_key);
                        animating = true;
                        continue;
                    }
                }
                orgb_owed.erase(zone_key);
                last = colors;
                orgb_lit.insert(zone_key);
                bool sent = openrgb.UpdateZoneLEDs(ci, zi, colors);
                sent_any = true;
                if (log_sends) {
                    uint32_t c0 = colors.empty() ? 0 : colors[0];
                    char item[96];
                    snprintf(item, sizeof(item), "%s%s #%02X%02X%02X%s", sent_log.empty() ? "" : ", ", z.name.c_str(), c0 & 0xFF,
                             (c0 >> 8) & 0xFF, (c0 >> 16) & 0xFF, sent ? "" : " (failed)");
                    sent_log += item;
                }
            }
            if (sent_any)
                openrgb.FrameSent();
        }
        if (log_sends) {
            orgb_log_sends = false;
            hdrlog::Write("OpenRGB: sent %s", sent_log.empty() ? "nothing (no zone switched on)" : sent_log.c_str());
        }
        return animating;
    }

    void RunOpenRGB()
    {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch OpenRGB");
        uint64_t next_full = 0, last_render = 0, changed_at = GetTickCount64();
        std::unique_lock lock(mutex);
        while (!quit) {
            bool was_dirty = std::exchange(dirty_orgb, false);
            if (was_dirty)
                changed_at = GetTickCount64();
            bool reassert = std::exchange(orgb_reassert, false);
            bool leave = leaving && !left_orgb;
            lock.unlock();
            uint64_t now = GetTickCount64();
            constexpr uint64_t min_frame_ms = 40;
            if (now - last_render < min_frame_ms) {
                Sleep(static_cast<DWORD>(min_frame_ms - (now - last_render)));
                now = GetTickCount64();
            }
            last_render = now;
            /* A LampArray device was handed back. If it is another interface of a controller
             * OpenRGB drives (a motherboard's), that controller is on its own effects now and
             * its headers stay dark until it is put in direct mode and sent its colors again:
             * now, and once more when it has settled. */
            bool again = orgb_reassert_again && now >= orgb_reassert_again;
            if (reassert)
                orgb_reassert_again = now + 2500;
            else if (again)
                orgb_reassert_again = 0;
            if ((reassert || again) && !custom_mode_set.empty()) {
                if (reassert)
                    hdrlog::Write("OpenRGB: a Windows Dynamic Lighting device was handed back; direct mode and colors once more");
                custom_mode_set.clear();
                orgb_mode_sent.clear();
                last_zone_colors.clear();
                orgb_log_sends = reassert;
                was_dirty = true;
            }
            bool animating = false;
            /* What the server sends is untrusted (any program may answer on the port). The client
             * caps every size it reads; should building the device list still run out of memory,
             * that server is dropped, not the whole program (an exception leaving a thread ends
             * the process). */
            try {
                MaintainOpenRGB(now);
                orgb_connected = openrgb.IsConnected();
                orgb_unresponsive = openrgb.IsUnresponsive();
                orgb_count = controllers.size();
                orgb_losing = orgb_short_since != 0;
                if (openrgb.IsConnected() && drive_outputs) {
                    if (was_dirty) {
                        // Switches may have changed: the devices' "driven" flags with them
                        std::lock_guard l(mutex);
                        for (size_t i = 0; i < orgb_devices.size(); i++)
                            for (auto& z : orgb_devices[i].zones)
                                z.driven = DrivenLocked(orgb_devices[i].key, z.key);
                    }
                    Snapshot s = TakeSnapshot();
                    ApplyModes(s);
                    bool resend = now >= next_full;
                    if (resend)
                        next_full = now + 10000;
                    animating = RenderOpenRGB(s, was_dirty || resend, resend);
                }
            } catch (const std::bad_alloc&) {
                hdrlog::Write("OpenRGB: not enough memory for what the server sent; disconnecting");
                openrgb.Disconnect();
                controllers.clear();
                ForgetSlowBus();
                controllers.shrink_to_fit();
                controller_keys.clear();
                {
                    std::lock_guard l(mutex);
                    orgb_devices.clear();
                    orgb_whole.clear();
                    orgb_grids.clear();
                    orgb_usb_ids.clear();
                }
                orgb_connected = false;
                orgb_count = 0;
            }
            lock.lock();
            // The session ends: the dark has gone to the server once nothing is held back by
            // the slow devices' pace any more (the passes go on meanwhile, 33 ms apart)
            if (leave && (orgb_owed.empty() || !openrgb.IsConnected())) {
                left_orgb = true;
                cond.notify_all();
            }
            if (quit)
                break;
            /* Still busy with something: a restart, a rescan or a new list to settle, devices
             * missing, a server that doesn't answer. (`asked` is known already then: only one
             * asked for during the wait ends it.) */
            uint64_t tick = GetTickCount64();
            auto asked = [this] { return reconnect || resize || rescan_due != 0; };
            bool had = asked();
            bool brisk = !animating
                && (had || openrgb_restarting || orgb_settle_at || orgb_reassert_again || orgb_short_since || orgb_unresponsive_since
                    || !orgb_owed.empty() || Watched(tick));
            Moves(moving_orgb, animating && orgb_moves);
            unsigned rest = idle_pace::Rest(animating, brisk, tick, changed_at);
            if (!animating && !had && !openrgb_restarting && !openrgb.IsConnected())
                rest = idle_pace::RestUntil(tick, next_connect);
            cond.wait_for(lock, std::chrono::milliseconds(rest), [&] { return quit || dirty_orgb || (!had && asked()); });
        }
        bool leave = leaving;
        lock.unlock();
        /* The session ends with the lights out: no mode is put back, and the connection is not
         * closed either (a closed socket can lose what the server hasn't read yet). An OpenRGB
         * that Lightswitch started is left running too: Windows ends it after this program. */
        if (leave)
            return;
        // Quitting: the devices go back to the modes they had
        for (uint32_t ci = 0; ci < controller_keys.size(); ci++)
            HandBack(ci, controller_keys[ci], false);
        openrgb.Close(1500); // (the hand-back is applied before the socket closes or OpenRGB is stopped)
        StopOurOpenRGB();
    }

    bool RestartOpenRGB();

    static bool OpenRGBServiceExists()
    {
        static std::mutex cache_mutex;
        static bool cached = false;
        static uint64_t next_lookup = 0;
        std::lock_guard lock(cache_mutex);
        uint64_t now = GetTickCount64();
        if (now >= next_lookup) {
            next_lookup = now + 30000;
            SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
            bool exists = false;
            if (scm) {
                SC_HANDLE svc = OpenServiceW(scm, L"OpenRGB", SERVICE_QUERY_STATUS);
                exists = svc != nullptr;
                if (svc)
                    CloseServiceHandle(svc);
                CloseServiceHandle(scm);
            }
            cached = exists;
        }
        return cached;
    }

    /* OpenRGB's server, headless ("--server" without "--gui": no window, no tray icon), as the
     * signed-in user, listening on this PC only. Lightswitch keeps a handle on the copy it
     * started and stops it on quit; a copy the user started is never touched. Never started
     * without "--server-host 127.0.0.1": OpenRGB's server then listens on every network, and
     * anyone who can reach its port could drive the lighting. */
    bool LaunchOpenRGB()
    {
        auto exe = FindOpenRGB();
        if (exe.empty())
            return false;
        auto dir = exe.substr(0, exe.find_last_of(L'\\'));
        // (held through the start, so two threads asking at once start one copy)
        std::lock_guard lock(child_mutex);
        if (orgb_child && WaitForSingleObject(orgb_child, 0) == WAIT_TIMEOUT)
            return true; // (the copy Lightswitch started is running already)
        if (TooOldStill(exe)) {
            hdrlog::Write("OpenRGB: not started: this OpenRGB is too old to listen on this PC only (update it, or start its server yourself)");
            return false;
        }
        std::wstring cmd = L"\"" + exe + L"\" --server --server-host 127.0.0.1";
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi = {};
        if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
            hdrlog::Write("OpenRGB: couldn't start its server (error %lu)", GetLastError());
            return false;
        }
        CloseHandle(pi.hThread);
        if (orgb_child)
            CloseHandle(orgb_child);
        orgb_child = pi.hProcess;
        orgb_child_exe = exe;
        orgb_child_checked = false;
        hdrlog::Write("OpenRGB: started its server in the background");
        return true;
    }

    /* An OpenRGB that doesn't know "--server-host" shows its help and ends. When the copy
     * Lightswitch started ended within 1.5 s, it is not started again while that OpenRGB.exe stays
     * as it is (TooOldStill): without that option its server would listen on all networks. A
     * server the user starts is still used, and the Lighting page says to update OpenRGB
     * (OpenRGB thread). */
    void CheckOurOpenRGBEndedAtOnce()
    {
        std::lock_guard lock(child_mutex);
        if (!orgb_child || orgb_child_checked || WaitForSingleObject(orgb_child, 0) != WAIT_OBJECT_0)
            return;
        orgb_child_checked = true;
        FILETIME created, exited, kernel, user;
        if (!GetProcessTimes(orgb_child, &created, &exited, &kernel, &user))
            return;
        ULARGE_INTEGER c = { { created.dwLowDateTime, created.dwHighDateTime } };
        ULARGE_INTEGER e = { { exited.dwLowDateTime, exited.dwHighDateTime } };
        if (e.QuadPart - c.QuadPart > 15000000) // (100 ns units)
            return;
        orgb_too_old = true;
        orgb_too_old_exe = orgb_child_exe;
        orgb_too_old_time = {};
        LastWritten(orgb_too_old_exe, orgb_too_old_time);
        hdrlog::Write("OpenRGB: its server ended at once with \"--server-host 127.0.0.1\" (an OpenRGB too old for it); not "
                      "starting it again, as without that option it would listen on all networks. Update OpenRGB, or start "
                      "its server yourself: Lightswitch connects to it");
    }

    /// This OpenRGB ended at once when started for this PC only (see CheckOurOpenRGBEndedAtOnce)
    bool OpenRGBTooOld()
    {
        auto exe = FindOpenRGB();
        std::lock_guard lock(child_mutex);
        return TooOldStill(exe);
    }

    static bool LastWritten(const std::wstring& path, FILETIME& time)
    {
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
            return false;
        time = data.ftLastWriteTime;
        return true;
    }

    /* (child_mutex held) Whether the OpenRGB.exe found now is still the one that ended at once:
     * one found elsewhere, or written since (updated), may be started again without a restart
     * of Lightswitch. Every start still passes "--server-host 127.0.0.1". */
    bool TooOldStill(const std::wstring& exe)
    {
        if (!orgb_too_old || exe.empty())
            return orgb_too_old;
        FILETIME time;
        if (exe == orgb_too_old_exe && (!LastWritten(exe, time) || CompareFileTime(&time, &orgb_too_old_time) == 0))
            return true;
        orgb_too_old = false;
        hdrlog::Write("OpenRGB: OpenRGB.exe is not the file whose server ended at once any more (found elsewhere, or "
                      "written since); it may be started again");
        return false;
    }

    void StopOurOpenRGB()
    {
        std::lock_guard lock(child_mutex);
        if (!orgb_child)
            return;
        if (WaitForSingleObject(orgb_child, 0) == WAIT_TIMEOUT) {
            TerminateProcess(orgb_child, 0);
            hdrlog::Write("OpenRGB: stopped the server Lightswitch had started");
        }
        CloseHandle(orgb_child);
        orgb_child = nullptr;
    }

    bool OurOpenRGBRunning()
    {
        std::lock_guard lock(child_mutex);
        return orgb_child && WaitForSingleObject(orgb_child, 0) == WAIT_TIMEOUT;
    }

    /// One of Windows' TCP tables with owning processes (empty when it can't be read)
    static std::vector<BYTE> TcpTable(ULONG family, TCP_TABLE_CLASS which)
    {
        std::vector<BYTE> table;
        DWORD size = 0, r = ERROR_INSUFFICIENT_BUFFER;
        for (int tries = 0; tries < 3 && r == ERROR_INSUFFICIENT_BUFFER; tries++) {
            table.resize(size + 1024); // (room for a few more that start meanwhile)
            size = DWORD(table.size());
            r = GetExtendedTcpTable(table.data(), &size, FALSE, family, which, 0);
        }
        if (r != NO_ERROR)
            table.clear();
        return table;
    }

    /* Whether the server this process is connected to on 127.0.0.1 at this TCP port listens on
     * every network: 1 on 0.0.0.0, 2 on ::, 3 on both, 0 on neither or when that server's process
     * can't be told (another program's listener on the same port is not counted). Read from
     * Windows' tables of TCP connections and listening ports; nothing is changed. */
    static int ListeningOnAllNetworks(uint16_t port)
    {
        // (ports in network byte order)
        auto port_of = [](DWORD p) { return uint16_t(((p & 0xFF) << 8) | ((p >> 8) & 0xFF)); };
        // The server's process: the other end of this process's connection to the port
        DWORD server_pid = 0;
        auto connections = TcpTable(AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS);
        if (!connections.empty()) {
            auto t = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(connections.data());
            DWORD self = GetCurrentProcessId();
            for (DWORD i = 0; i < t->dwNumEntries && !server_pid; i++) {
                const auto& ours = t->table[i];
                if (ours.dwOwningPid != self || ours.dwState != MIB_TCP_STATE_ESTAB || port_of(ours.dwRemotePort) != port)
                    continue;
                for (DWORD j = 0; j < t->dwNumEntries; j++) {
                    const auto& theirs = t->table[j];
                    if (theirs.dwState == MIB_TCP_STATE_ESTAB && port_of(theirs.dwLocalPort) == port
                        && port_of(theirs.dwRemotePort) == port_of(ours.dwLocalPort)
                        && theirs.dwLocalAddr == ours.dwRemoteAddr && theirs.dwRemoteAddr == ours.dwLocalAddr) {
                        server_pid = theirs.dwOwningPid;
                        break;
                    }
                }
            }
        }
        if (!server_pid)
            return 0;
        int any = 0;
        for (ULONG family : { ULONG(AF_INET), ULONG(AF_INET6) }) {
            auto table = TcpTable(family, TCP_TABLE_OWNER_PID_LISTENER);
            if (table.empty())
                continue;
            if (family == AF_INET) {
                auto t = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(table.data());
                for (DWORD i = 0; i < t->dwNumEntries; i++)
                    if (port_of(t->table[i].dwLocalPort) == port && t->table[i].dwLocalAddr == 0
                        && t->table[i].dwOwningPid == server_pid)
                        any |= 1;
            } else {
                static const UCHAR unspecified[16] = {};
                auto t = reinterpret_cast<const MIB_TCP6TABLE_OWNER_PID*>(table.data());
                for (DWORD i = 0; i < t->dwNumEntries; i++)
                    if (port_of(t->table[i].dwLocalPort) == port
                        && memcmp(t->table[i].ucLocalAddr, unspecified, sizeof(unspecified)) == 0
                        && t->table[i].dwOwningPid == server_pid)
                        any |= 2;
            }
        }
        return any;
    }

    /* OpenRGB.exe, where Lightswitch may start it: only a copy in a folder normal users can't
     * write to (under Program Files, found there directly or through the machine-wide uninstall
     * information). Looked up at most every 30 s, and every five minutes where it isn't and nobody
     * waits for it (see ExpectOpenRGB). */
    static std::wstring FindOpenRGB()
    {
        static std::mutex cache_mutex;
        static std::wstring cached;
        static bool looked = false;
        static uint64_t last_look = 0;
        std::lock_guard lock(cache_mutex);
        uint64_t now = GetTickCount64();
        if (!idle_pace::LookAgain(looked, !cached.empty(), now < openrgb_expected_until, now - last_look))
            return cached;
        looked = true;
        last_look = now;
        cached = LookUpOpenRGB();
        return cached;
    }

    /// OpenRGB may be installed any moment: somebody looks at Lightswitch, or asked for it
    static void ExpectOpenRGB(uint64_t for_ms)
    {
        uint64_t until = GetTickCount64() + for_ms, before = openrgb_expected_until;
        while (before < until && !openrgb_expected_until.compare_exchange_weak(before, until)) { }
    }
    static inline std::atomic<uint64_t> openrgb_expected_until = 0;
    /// winget ended with an error: its window closes at once then, so the page has to say it
    static inline std::atomic<bool> openrgb_install_failed = false;

    static bool UnderProgramFiles(const std::wstring& path)
    {
        wchar_t full[MAX_PATH] = {};
        DWORD n = GetFullPathNameW(path.c_str(), MAX_PATH, full, nullptr);
        if (!n || n >= MAX_PATH)
            return false;
        std::wstring p = full;
        for (const std::wstring& root : { paths::ProgramFiles(), paths::ProgramFilesX86() }) {
            if (root.empty() || p.size() <= root.size() + 1)
                continue;
            if (_wcsnicmp(p.c_str(), root.c_str(), root.size()) == 0 && p[root.size()] == L'\\')
                return true;
        }
        return false;
    }

    static std::wstring LookUpOpenRGB()
    {
        for (const std::wstring& root : { paths::ProgramFiles(), paths::ProgramFilesX86() }) {
            if (root.empty())
                continue;
            std::wstring c = root + L"\\OpenRGB\\OpenRGB.exe";
            if (GetFileAttributesW(c.c_str()) != INVALID_FILE_ATTRIBUTES)
                return c;
        }
        const wchar_t* roots[] = { L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
                                   L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall" };
        for (auto* root : roots) {
            HKEY key;
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, root, 0, KEY_READ, &key) != ERROR_SUCCESS)
                continue;
            for (DWORD i = 0;; i++) {
                wchar_t sub[256];
                DWORD len = 256;
                if (RegEnumKeyExW(key, i, sub, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                    break;
                wchar_t name[256] = {}, location[MAX_PATH] = {};
                DWORD size = sizeof(name);
                RegGetValueW(key, sub, L"DisplayName", RRF_RT_REG_SZ, nullptr, name, &size);
                if (!wcsstr(name, L"OpenRGB"))
                    continue;
                size = sizeof(location);
                if (RegGetValueW(key, sub, L"InstallLocation", RRF_RT_REG_SZ, nullptr, location, &size) == ERROR_SUCCESS
                    && location[0]) {
                    std::wstring exe = location;
                    if (exe.back() != L'\\')
                        exe += L'\\';
                    exe += L"OpenRGB.exe";
                    if (UnderProgramFiles(exe) && GetFileAttributesW(exe.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        RegCloseKey(key);
                        return exe;
                    }
                }
            }
            RegCloseKey(key);
        }
        return {};
    }

    //------------------------------------------------------------------
    // The devices Lightswitch drives itself (lighting thread)

    /// What was found on USB, with each device's switches; then the drivers' allow lists
    static std::string Ordinal(unsigned n)
    {
        const char* end = n % 100 >= 11 && n % 100 <= 13 ? "th" : n % 10 == 1 ? "st" : n % 10 == 2 ? "nd" : n % 10 == 3 ? "rd" : "th";
        return std::to_string(n) + end;
    }

    /* What the sensor helper does about the screen's USB port (it finds the port and resets it
     * on its own; nothing is asked of it from here), in the log as it changes */
    void FollowScreenPort()
    {
        bool helper = false;
        memsensors::PortReading p = settings::ReadScreenPort(helper);
        screen_port_reset = p.Resetting() ? 1 : p.valid && p.state == memsensors::PortState::GaveUp ? 2 : 0;
        if (!p.valid)
            return; // no helper, an older one, or none fresh: the log keeps what it said
        const memsensors::PortReading was = port_said;
        bool first = !std::exchange(port_read_once, true);
        port_said = p;
        std::string where = "port " + std::to_string(p.port)
            + (p.hub == memsensors::PortHub::RootHub ? " of its USB controller" : p.hub == memsensors::PortHub::ScreenHub ? " of its own hub" : "");
        if (first) {
            // Started in the middle of an outage: say once where it stands (a wait goes on below)
            if (p.state == memsensors::PortState::Cycling)
                hdrlog::Write("Lian Li: the sensor helper is resetting the screen's USB port (%s): %u of %u resets made",
                              where.c_str(), unsigned(p.cycles), unsigned(p.max));
            else if (p.state == memsensors::PortState::GaveUp)
                hdrlog::Write("Lian Li: %u resets of the screen's USB port did not bring it back; switch the PC's power supply off for "
                              "a minute", unsigned(p.cycles));
            port_found_said = p.state != memsensors::PortState::None;
            if (p.state != memsensors::PortState::Waiting)
                return;
        }
        /* Found: said when an outage is open, and for a dropped LCD only after half its minute's
         * hold, so a short drop (a slow start after Reconnect or a wake) stays out of the log */
        if (p.Resetting() && !port_found_said
            && (p.kind != memsensors::PortCase::LcdGone || p.cycles || GetTickCount64() - p.since >= 30000)) {
            port_found_said = true;
            hdrlog::Write("Lian Li: the sensor helper found the Universal Screen off USB (%s); it resets that port shortly",
                          p.kind == memsensors::PortCase::LcdGone ? "its LCD dropped off its hub" : where.c_str());
        }
        if (p.last_at && p.last_at != was.last_at && p.cycles) {
            std::string result = p.last == 1 ? "ok" : "refused (error " + std::to_string(p.error) + ")";
            hdrlog::Write("Lian Li: the sensor helper reset the screen's USB port (%s, %s time this outage): %s", where.c_str(),
                          Ordinal(p.cycles).c_str(), result.c_str());
        }
        if (p.back_at && p.back_at != was.back_at && !first && port_found_said) {
            if (p.cycles && p.last_at && p.back_at >= p.last_at)
                hdrlog::Write("Lian Li: the Universal Screen is back on USB, %llu s after the helper's reset",
                              static_cast<unsigned long long>((p.back_at - p.last_at + 500) / 1000));
            else
                hdrlog::Write("Lian Li: the Universal Screen is back on USB before the helper reset its port");
        }
        if (p.state == memsensors::PortState::GaveUp && was.state != memsensors::PortState::GaveUp)
            hdrlog::Write("Lian Li: %u resets of the screen's USB port did not bring it back; switch the PC's power supply off for a "
                          "minute", unsigned(p.cycles));
        if (p.state == memsensors::PortState::None && !p.since)
            port_found_said = false; // over: the next outage is said afresh
    }

    uint64_t next_razer = 0, next_lianli = 0, next_vendor_check = 0; // (lighting thread)

    void DiscoverNative(uint64_t now, bool force)
    {
        if (force || now >= next_razer) {
            razer_usb = razer_direct::List();
            next_razer = now + idle_pace::kUsbListMs;
        }
        if (force || now >= next_lianli) {
            lianli_presence = lianli::Detect();
            // (the Universal Screen's parts drop off USB by themselves: looked at more often)
            next_lianli = now + (screen_known || lianli_presence.ring || lianli_presence.lcd ? 5000 : idle_pace::kUsbListMs);
            {
                // Looked for only where a Universal Screen is or was seen: the look walks every USB
                // device Windows remembers, not only those plugged in
                std::wstring hub;
                if (screen_known || lianli_presence.ring || lianli_presence.lcd)
                    hub = lianli::ScreenHubInstanceId();
                std::lock_guard lock(mutex);
                screen_hub = std::move(hub);
            }
            FollowScreenPort();
            /* The whole screen gone from USB (no LCD, no ring) while it is switched on: it is not
             * listed then, so nothing else would say a word about it. Said once for each thing
             * Windows shows where it was, and once when it is back. Looked at once a minute, the
             * first time half a minute after it went: it is off USB for a while during Reconnect,
             * and after wake or at sign-in it can arrive later than the first look. */
            if (lianli_presence.ring || lianli_presence.lcd) {
                screen_seen_at = now;
                // (a look taken once the hub has been restarted: Reconnect has brought it back)
                if (now >= screen_reconnect_until)
                    screen_back_until = 0;
                if (!screen_known.exchange(true) && persist)
                    reg::WriteDword(registry_path, "ScreenKnown", 1);
                if (!screen_missing_said.empty())
                    hdrlog::Write("Lian Li: the Universal Screen is on USB again");
                screen_missing_said.clear();
                screen_missing_since = 0;
            } else if (!screen_missing_since || now < screen_reconnect_until) {
                screen_missing_since = now;
                next_screen_missing_look = now + 30000;
            } else if (now >= next_screen_missing_look) {
                next_screen_missing_look = now + 60000;
                bool wanted = false;
                {
                    std::lock_guard lock(mutex);
                    auto it = device_on.find("lianli|screen");
                    wanted = it != device_on.end() && it->second;
                }
                std::string why = wanted ? lianli::DescribeMissingScreen(screen_port_reset == 1) : std::string();
                if (!why.empty() && why != screen_missing_said)
                    hdrlog::Write("Lian Li: the Universal Screen is switched on but not on USB: %s", why.c_str());
                screen_missing_said = why;
            }
            /* The screen's LCD gone from USB while its ring is there: it shows its last picture
             * and nothing new reaches it. No program can bring it back (that takes a replug),
             * so the user is told - after half a minute, since the two also arrive apart. */
            if (!lianli_presence.lcd_dropped) {
                if (lcd_dropped_said)
                    hdrlog::Write("Lian Li: the Universal Screen LCD is back on USB");
                lcd_dropped_since = 0;
                lcd_dropped_said = false;
            } else if (!lcd_dropped_since) {
                lcd_dropped_since = now;
            } else if (!lcd_dropped_said && now - lcd_dropped_since >= 30000) {
                lcd_dropped_said = true;
                if (screen_port_reset == 1)
                    hdrlog::Write("Lian Li: the Universal Screen LCD is not on USB while its ring is: it dropped off and shows "
                                  "its last picture. The sensor helper resets its USB port");
                else
                    hdrlog::Write("Lian Li: the Universal Screen LCD is not on USB while its ring is: it dropped off and shows "
                                  "its last picture. Reconnect (the Screen tab) restarts its USB hub; else its USB cable has to "
                                  "be unplugged and plugged in again");
            }
        }
        {
            auto dl = environment::GetDynamicLighting(); // (read on other threads under the mutex)
            std::lock_guard lock(mutex);
            dynamic_lighting = dl;
        }
        bool direct = razer_via_openrgb;
        std::vector<DeviceView> list;

        // Razer
        auto probed = razer_direct_devs->Get();
        std::vector<DeviceView> razer_list;
        if (direct) {
            for (const auto& u : razer_usb) {
                DeviceView d;
                d.key = "razer|" + u.key;
                d.backend = Backend::Razer;
                d.name = environment::WithMaker(L"Razer", u.name);
                d.kind = RazerKindName(u.kind);
                d.group = RazerGroup(u.kind, u.name);
                d.id_hash = environment::ShortHash(u.key);
                d.can_identify = true;
                ZoneView z;
                z.key = d.key + "|led";
                z.name = T(L"Lighting");
                z.group = d.group;
                z.leds = u.rows * u.cols;
                z.rows = u.rows;
                z.layout = LayoutText(u.rows, u.cols);
                if (u.probe_needed)
                    d.state = T(L"LED layout is read when turned on"); // lang: max 44
                if (u.no_protocol_interface) {
                    d.state = T(L"Can’t be reached on this USB connection"); // lang: max 44
                    d.note = T(L"Windows lists the device but not its lighting interface. Plug it into another USB port, then Rescan.");
                }
                // (A dock opened only for its mouse is not probed until it is switched on itself:
                // its layout is then still what the USB listing knows)
                for (const auto& p : probed)
                    if (p.id == u.key && p.probed) {
                        z.leds = p.rows * p.cols;
                        z.rows = p.rows;
                        z.layout = LayoutText(p.rows, p.cols);
                        d.state.clear();
                    }
                d.zones.push_back(z);
                razer_list.push_back(std::move(d));
                // What is reached through it (the mouse paired with a dock)
                for (const auto& p : probed) {
                    if (p.id.rfind(u.key + "/", 0) != 0)
                        continue;
                    DeviceView s;
                    s.key = "razer|" + p.id;
                    s.backend = Backend::Razer;
                    s.name = environment::WithMaker(L"Razer", p.name);
                    s.kind = RazerKindName(p.kind);
                    s.group = RazerGroup(p.kind, p.name);
                    s.id_hash = environment::ShortHash(p.id);
                    s.can_identify = true;
                    s.note = lang::Fill(T(L"Connected through the Razer %1"), { u.name }); // lang: a wireless mouse through its dock
                    ZoneView sz;
                    sz.key = s.key + "|led";
                    sz.name = T(L"Lighting");
                    sz.group = s.group;
                    sz.leds = p.rows * p.cols;
                    sz.rows = p.rows;
                    sz.layout = LayoutText(p.rows, p.cols);
                    s.zones.push_back(sz);
                    razer_list.push_back(std::move(s));
                }
            }
        } else if (!razer_usb.empty()) {
            // Synapse's SDK reaches every Razer device at once: one entry for all of them
            DeviceView d;
            d.key = "razersdk|synapse";
            d.backend = Backend::RazerSdk;
            d.name = T(OwnName(d.key));
            d.kind = L"Chroma SDK";
            d.group = Group::Other;
            d.can_identify = true;
            d.note = T(L"Synapse decides which devices show the lighting");
            ZoneView z;
            z.key = d.key + "|all";
            z.name = T(L"All Razer devices");
            z.group = d.group;
            d.zones.push_back(z);
            razer_list.push_back(std::move(d));
        }

        // LampArray (not the controllers OpenRGB lists as well: one controller, one driver)
        std::set<uint32_t> claimed;
        {
            std::lock_guard lock(mutex);
            claimed = orgb_usb_ids;
        }
        lamp_devs->SetClaimed(claimed);
        auto lamps = lamp_devs->Get();
        bool dl_on = dynamic_lighting == environment::DynamicLighting::On;
        // Alienware, in a fixed order
        auto mons = monitors->Get();
        std::sort(mons.begin(), mons.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
        // Lian Li
        auto lianli_devs = lianli->GetDevices();
        for (const auto& w : lianli_devs)
            if (w.wireless)
                lianli_seen[w.id] = w;
        std::string lianli_status = lianli->GetStatus();

        std::lock_guard lock(mutex);
        // What is listed now, so no stored switch of a device that is here is carried over to another
        listed_native.clear();
        for (const auto& d : razer_list)
            listed_native.insert(d.key);
        for (const auto& l : lamps)
            if (!l.claimed)
                listed_native.insert("lamp|" + l.id);
        for (const auto& m : mons)
            listed_native.insert("aw|" + m.id);
        bool carry = razer_carry == direct && !razer_list.empty();
        for (auto& d : razer_list) {
            if (carry)
                CarryRazer(d);
            Resolve(d);
            list.push_back(std::move(d));
        }
        if (carry)
            razer_carry.reset();
        lamp_layouts.clear();
        for (const auto& l : lamps) {
            if (l.claimed)
                continue;
            if (l.layout)
                lamp_layouts["lamp|" + l.id + "|lamps"] = l.layout;
            DeviceView d;
            d.key = "lamp|" + l.id;
            d.backend = Backend::LampArray;
            d.name = l.name;
            while (!d.name.empty() && iswspace(d.name.back()))
                d.name.pop_back();
            d.kind = LampKindName(l.kind);
            if (l.kind == lamparray::Kind::Chassis || l.kind == lamparray::Kind::Scene)
                d.note = T(L"Often the same lighting as a motherboard in OpenRGB. Turn on only one of the two.");
            d.group = LampArrayGroup(l.kind);
            d.id_hash = environment::ShortHash(l.id);
            d.can_identify = true;
            ZoneView z;
            z.key = d.key + "|lamps";
            z.name = T(L"Lamps"); // lang: the only zone of a device: its LEDs
            z.group = d.group;
            z.leds = l.lamps;
            z.layout = TLater(L"lamps, left to right");
            z.placed = l.layout != nullptr;
            d.zones.push_back(z);
            Resolve(d);
            if (dl_on) {
                d.state = T(L"Windows Dynamic Lighting controls it"); // lang: max 44
                // lang: the names of Windows' own settings, as Windows has them in the language
                d.note = T(L"Windows controls this device. To control it from here, turn off "
                           L"“Use Dynamic Lighting on my devices” in Settings > Personalization > Dynamic Lighting.");
                for (auto& z2 : d.zones)
                    z2.driven = false;
            } else if (dynamic_lighting == environment::DynamicLighting::Unknown) {
                // lang: the names of Windows' own settings, as Windows has them in the language
                d.note = T(L"If its colors flicker, turn Dynamic Lighting off for it in Settings > Personalization > Dynamic Lighting.");
            }
            list.push_back(std::move(d));
        }
        for (const auto& m : mons) {
            DeviceView d;
            d.key = "aw|" + m.id;
            d.backend = Backend::Alienware;
            d.name = environment::WithMaker(L"Alienware", m.name);
            d.kind = TLater(L"Monitor");
            d.group = Group::Monitor;
            d.id_hash = environment::ShortHash(m.id);
            d.supported = m.supported;
            d.can_identify = m.supported;
            if (m.needs_key) {
                d.state = T(L"Needs Alienware Command Center’s key file"); // lang: max 44
                d.note = (m.key_problem.empty() ? std::wstring() : m.key_problem + L" ")
                    // lang: %1: a file's path
                    + lang::Fill(T(L"Install Alienware Command Center, or copy its AW2725QF_ODMKey.bin to %1, then Rescan."),
                                 { alienware::UserKeyPath() });
            } else if (!m.supported) {
                d.state = T(L"Not supported in this version"); // lang: max 44
                d.note = T(L"Its lighting needs an authentication step this version doesn't support");
            }
            ZoneView z;
            z.key = d.key + "|leds";
            z.name = T(L"Logo, number and power button"); // lang: the parts of a monitor that are lit
            z.group = d.group;
            z.leds = alienware::LedCount;
            d.zones.push_back(z);
            Resolve(d);
            list.push_back(std::move(d));
        }
        if (lianli_presence.dongle || !lianli_seen.empty()) {
            DeviceView d;
            d.key = "lianli|dongle";
            d.backend = Backend::LianLi;
            d.name = T(OwnName(d.key));
            d.kind = TLater(L"Wireless receiver");
            d.group = Group::FansStrips;
            d.id_hash = environment::ShortHash("dongle");
            bool others = false;
            std::map<std::string, unsigned> alike;
            for (const auto& [id, w] : lianli_seen) {
                if (w.untested) {
                    others = true; // (a device of their own, below)
                    continue;
                }
                ZoneView z;
                z.key = d.key + "|" + id;
                unsigned nth = ++alike[w.model];
                z.name = Widen(w.model) + (nth > 1 ? L" " + std::to_wstring(nth) : L"");
                z.group = WirelessGroup(w);
                z.leds = w.LedCount();
                z.rows = w.lanes;
                // lang: how LEDs lie: "6 rows of 22"
                z.layout = w.lanes > 1 ? lang::Fill(T(L"%1 rows of %2"), { std::to_wstring(w.lanes), std::to_wstring(w.leds_per_lane) })
                                       : TLater(L"linear");
                if (!w.verified)
                    z.layout = lang::Fill(T(L"%1, LED count unverified"), { T(z.layout.c_str()) }); // in the device report; too long for the row's name
                d.zones.push_back(z);
            }
            if (d.zones.empty())
                d.state = others ? T(L"Only fans and coolers are paired") : T(L"Paired devices appear when turned on"); // lang: max 44
            if (lianli_status.find("busy") != std::string::npos)
                d.state = T(L"Busy: close L-Connect"); // lang: max 44
            Resolve(d);
            // A dongle switched on with nothing paired known yet is still "driven": it is opened
            // to find out what is paired
            list.push_back(std::move(d));
        }
        ListWirelessFans(list);
        if (lianli_presence.vision) {
            DeviceView d;
            d.key = "lianli|vision";
            d.backend = Backend::LianLi;
            d.name = T(OwnName(d.key));
            d.kind = TLater(L"Screen");
            d.group = Group::Screen;
            d.id_hash = environment::ShortHash("vision");
            d.untested = true;
            ZoneView z;
            z.key = d.key + "|lcd";
            z.name = T(L"LCD");
            z.group = Group::Screen;
            z.layout = TLater(L"backlight"); // lang: of a small screen
            z.backlight = true;
            d.zones.push_back(z);
            Resolve(d);
            SayUntested(d);
            list.push_back(std::move(d));
        }
        if (lianli_presence.ring || lianli_presence.lcd) {
            DeviceView d;
            d.key = "lianli|screen";
            d.backend = Backend::LianLi;
            d.name = L"Lian Li Universal Screen";
            d.kind = TLater(L"Screen");
            d.group = Group::Screen;
            d.id_hash = environment::ShortHash("screen");
            for (unsigned i = 0; lianli_presence.ring && i < std::clamp(lianli_presence.screens, 1u, lianli::screen_count); i++) {
                ZoneView z;
                z.key = d.key + ScreenZone("|ring", i);
                z.name = i ? T(L"LED ring 2") : T(L"LED ring");
                z.group = Group::Screen;
                z.leds = 60;
                z.layout = TLater(L"ring"); // lang: how LEDs lie: in a ring
                d.zones.push_back(z);
                d.can_identify = true;
            }
            for (unsigned i = 0; lianli_presence.lcd && i < std::clamp(lianli_presence.screens, 1u, lianli::screen_count); i++) {
                ZoneView z;
                z.key = d.key + ScreenZone("|lcd", i);
                z.name = i ? T(L"LCD 2") : T(L"LCD");
                z.group = Group::Screen;
                z.layout = TLater(L"backlight"); // lang: of a small screen
                z.backlight = true;
                d.zones.push_back(z);
            }
            Resolve(d);
            list.push_back(std::move(d));
        }
        for (const auto& [l, condition] : smart->Lights()) {
            DeviceView d;
            d.key = l.Key();
            d.backend = Backend::Network;
            d.name = l.name;
            d.kind = net::KindName(l.kind);
            d.group = Group::Smart;
            d.id_hash = net::Tag(d.key);
            d.can_identify = true;
            ZoneView z;
            z.key = d.key + "|light";
            z.name = T(L"Light");
            z.group = d.group;
            z.leds = l.leds * l.rows;
            z.rows = l.rows;
            z.layout = l.kind == net::Kind::Nanoleaf ? std::wstring(TLater(L"panels, left to right"))
                : l.rows > 1                         ? MatrixText(l.rows, l.leds)
                : l.leds > 1                         ? std::wstring(TLater(L"linear"))
                                                     : std::wstring(TLater(L"single"));
            d.zones.push_back(z);
            SayCondition(d, condition);
            Resolve(d);
            listed_native.insert(d.key);
            list.push_back(std::move(d));
        }
        native_devices = std::move(list);
    }

    /* A wireless Lian Li device belongs to one of two rows: the receiver's, with what was tried on
     * real hardware (the Strimers), or the fans' and coolers', which are untested and have a switch
     * of their own. */
    static std::string WirelessDevice(const lianli::DeviceInfo& w) { return w.untested ? "lianli|fans" : "lianli|dongle"; }
    static Group WirelessGroup(const lianli::DeviceInfo& w)
    {
        if (w.kind == lianli::DeviceKind::Cooling)
            return w.fans ? Group::FansStrips : w.cooler ? Group::Cooling : Group::Case;
        return w.kind == lianli::DeviceKind::Strimer ? Group::FansStrips : Group::Screen;
    }
    /// "|ring", and "|ring2" on the second Universal Screen
    static std::string ScreenZone(const char* part, unsigned screen) { return screen ? part + std::to_string(screen + 1) : part; }
    /// The LCDs (by their number in lianli::Parts::lcd): device and zone
    static std::pair<std::string, std::string> LcdZone(unsigned lcd)
    {
        std::string device = lcd == lianli::lcd_vision ? "lianli|vision" : "lianli|screen";
        return { device, device + ScreenZone("|lcd", lcd == lianli::lcd_vision ? 0 : lcd) };
    }

    /// What an untested device's row says, once its switches are known
    static void SayUntested(DeviceView& d)
    {
        d.state = d.on ? T(L"Untested") : T(L"Untested, off until you switch it on");
        d.note = T(L"Made from public information and never tried on a real one. Please say on GitHub whether it works.");
    }

    /// The wireless fans, coolers and case lighting paired to the receivers (mutex held)
    void ListWirelessFans(std::vector<DeviceView>& list)
    {
        DeviceView d;
        d.key = "lianli|fans";
        d.backend = Backend::LianLi;
        d.name = T(OwnName(d.key));
        d.kind = TLater(L"Wireless fans");
        d.group = Group::FansStrips;
        d.id_hash = environment::ShortHash("fans");
        d.untested = true;
        size_t following = 0;
        std::map<std::string, unsigned> alike;
        for (const auto& [id, w] : lianli_seen) {
            if (!w.untested)
                continue;
            ZoneView z;
            z.key = d.key + "|" + id;
            unsigned nth = ++alike[w.model];
            z.name = Widen(w.model) + (nth > 1 ? L" " + std::to_wstring(nth) : L"");
            z.group = WirelessGroup(w);
            z.leds = w.LedCount();
            z.layout = w.fans > 1 ? lang::Fill(T(L"%1 fans of %2"), { std::to_wstring(w.fans), std::to_wstring(w.leds_per_lane) }) : TLater(L"linear");
            following += w.follows_board;
            d.zones.push_back(z);
        }
        if (d.zones.empty())
            return;
        Resolve(d);
        SayUntested(d);
        if (following && d.on) {
            if (following == d.zones.size())
                d.state = T(L"Set to follow the mainboard’s lighting");
            d.note += std::wstring(L" ") + T(L"What is set to follow the mainboard’s lighting takes no colors: change that in L-Connect.");
        }
        list.push_back(std::move(d));
    }

    /// What is the matter with a smart light, if anything, and what to do about it
    static void SayCondition(DeviceView& d, net::Condition condition)
    {
        switch (condition) {
        case net::Condition::NotReachable:
            d.state = T(L"Doesn’t answer");
            d.note = T(L"Check that it has power and is on the same network as this PC. Lightswitch keeps trying.");
            break;
        case net::Condition::NotPaired:
            d.state = T(L"Has to be paired again");
            d.note = T(L"It no longer knows Lightswitch. Open “Smart lights…” and press Pair.");
            break;
        case net::Condition::WrongKey:
            d.state = T(L"Not the bridge you paired");
            d.note = T(L"It answers with another certificate, so nothing is sent to it. If you reset or replaced the bridge, "
                       L"pair it again in “Smart lights…”.");
            break;
        case net::Condition::NotListening:
            d.state = T(L"Doesn’t take colors");
            d.note = T(L"In WLED, open Config > Sync Interfaces and turn on “Receive UDP realtime”.");
            break;
        case net::Condition::PortTaken:
            d.state = T(L"Can’t be reached");
            d.note = T(L"Another program uses UDP port 4002, where Govee lights answer. Close it, then Rescan.");
            break;
        default:
            break;
        }
    }

    /// Tell the drivers what they may touch (lighting thread)
    void ApplyAllowLists()
    {
        std::set<std::string> razer_allowed, razer_on, lamp_allowed;
        bool sdk = false;
        lianli::Parts parts;
        {
            std::lock_guard lock(mutex);
            bool dl_on = dynamic_lighting == environment::DynamicLighting::On;
            for (const auto& d : native_devices) {
                // What is lit of the devices that light up again by themselves once let go: noted,
                // so that switched off they are held dark (DrivenLocked) instead of handed back
                bool relit = d.backend == Backend::Razer || d.backend == Backend::RazerSdk || d.backend == Backend::Alienware
                    || (d.backend == Backend::LampArray && !dl_on);
                if (relit && d.supported && Outputs())
                    for (const auto& z : d.zones)
                        if (OnLocked(d.key, z.key))
                            native_lit[z.key] = d.key;
                bool any = std::any_of(d.zones.begin(), d.zones.end(), [&](const ZoneView& z) { return DrivenLocked(d.key, z.key); });
                bool device = Outputs() && device_on.count(d.key) && device_on.at(d.key) && d.supported;
                switch (d.backend) {
                case Backend::Razer:
                    if (any) {
                        std::string usb = d.key.substr(6); // after "razer|"
                        razer_allowed.insert(usb.substr(0, usb.find('/'))); // a paired device needs its host
                        razer_on.insert(usb); // but only this device itself gets the probe's writes
                    }
                    break;
                case Backend::RazerSdk:
                    sdk |= any;
                    break;
                case Backend::LampArray:
                    if (any && !dl_on)
                        lamp_allowed.insert(d.key.substr(5));
                    break;
                case Backend::LianLi:
                    if (d.key == "lianli|dongle")
                        parts.dongle |= device;
                    for (const auto& z : d.zones) {
                        for (unsigned i = 0; i < lianli::screen_count; i++)
                            if (z.key == "lianli|screen" + ScreenZone("|ring", i))
                                parts.ring[i] = DrivenLocked(d.key, z.key);
                        for (unsigned i = 0; i < lianli::lcd_count; i++)
                            if (z.key == LcdZone(i).second)
                                parts.lcd[i] = DrivenLocked(d.key, z.key);
                    }
                    break;
                default:
                    break;
                }
            }
            // (the fans are known, and listed, only once a receiver was opened: their switch opens it)
            auto fans = device_on.find("lianli|fans");
            parts.dongle |= Outputs() && lianli_presence.dongle && fans != device_on.end() && fans->second;
        }
        razer_direct_devs->SetAllowed(razer_allowed, razer_on);
        razer_direct_devs->SetEnabled(drive_outputs && razer_via_openrgb && !razer_allowed.empty());
        lamp_devs->SetAllowed(lamp_allowed);
        lamp_devs->SetEnabled(drive_outputs && !lamp_allowed.empty(), razer_via_openrgb);
        // (while the screen's hub is restarted nothing holds its ring or LCD open: an open device would keep the hub from stopping)
        bool screen_held = GetTickCount64() < screen_reconnect_until;
        if (screen_held)
            parts = { parts.dongle };
        lianli->Expect(lianli_presence);
        lianli->SetEnabled(drive_outputs ? parts : lianli::Parts {});
        // Synapse's SDK session: in SDK mode for the Razer devices; in direct mode it is kept
        // open while Razer devices are driven, so Synapse stands back (Synapse 4 paints nothing
        // through its broken SDK proxy while a Chroma app is registered); a Razer device driven
        // as a LampArray needs it as much
        bool razer_lamp = false;
        if (razer_via_openrgb && !lamp_allowed.empty())
            for (const auto& l : lamp_devs->Get())
                razer_lamp |= l.vid == 0x1532 && !l.claimed && lamp_allowed.count(l.id);
        bool want_session = drive_outputs && (sdk || !razer_allowed.empty() || razer_lamp);
        if (!want_session && sdk_session) {
            razer->RequestShutdown();
            hdrlog::Write("Razer: Chroma SDK session closed (no Razer device switched on)");
            sdk_categories_sent = 0;
            sdk_colors_sent = false;
        }
        sdk_session = want_session;
        /* In direct mode the session's effect goes only to the categories of the devices driven,
         * so that Synapse does not show it on a Razer device switched off; every category in SDK
         * mode, for a Razer LampArray, and for a device not among the probed ones */
        unsigned categories = sdk || razer_lamp ? RazerChroma::AllCategories : 0u;
        if (!categories) {
            auto probed = razer_direct_devs->Get();
            for (const auto& id : razer_on) {
                auto p = std::find_if(probed.begin(), probed.end(), [&](const razer_direct::DeviceInfo& i) { return i.id == id; });
                categories |= p == probed.end() ? RazerChroma::AllCategories : RazerChromaCategories(p->kind, p->name);
            }
        }
        sdk_categories = categories ? categories : RazerChroma::AllCategories;
    }

    /**
     * Smart lights light the room, not the PC. So while nobody looks at the PC (locked, displays
     * off) they stay as they are, and when Lighting is switched off or the PC goes to sleep they
     * are given back as they were before. One the user wants dark with the PC goes off with the
     * PC's lights instead. Only word is left here: net::Manager's own threads do the talking.
     */
    void RenderSmart(const Snapshot& s, bool full, double t, uint64_t now, const std::set<std::string>& was, std::set<std::string>& driven_now,
                     bool& animating)
    {
        auto lights = smart->Lights();
        std::optional<Snapshot> room; // (as if somebody were looking; only made when it is needed)
        if (s.away && !lights.empty()) {
            room = s;
            room->dark = room->screen_waiting = false;
        }
        for (const auto& [l, condition] : lights) {
            std::string dk = l.Key(), zk = dk + "|light";
            if (!s.Driven(dk, zk)) {
                if (full || was.count(zk))
                    smart->HandBack(dk);
                continue;
            }
            driven_now.insert(zk);
            bool ident = s.Identifying(dk, zk, now);
            bool rest = s.gone || (s.dark && (!s.away || l.dark_with_pc));
            if (rest && !ident) {
                driven_now.insert(zk + "#rest");
                if (full || !was.count(zk + "#rest"))
                    l.dark_with_pc ? smart->Dark(dk) : smart->HandBack(dk);
                continue;
            }
            const Snapshot& shown = room ? *room : s;
            Look look = shown.ZoneLook(zk, Group::Smart);
            bool anew = !was.count(zk) || was.count(zk + "#rest") || was.count(zk + "#ident");
            // (the display isn't looked at and the sound isn't listened to while nobody is there: the last colors stay)
            bool still = room && IsLive(look.effect) && !anew;
            bool anim = (shown.Animated(zk, Group::Smart) && look.brightness > 0 && !still) || ident;
            animating |= anim;
            if (!(full || anim || anew) || (still && !ident))
                continue;
            if (ident)
                driven_now.insert(zk + "#ident");
            // (slow enough for a lamp that fades)
            bool flash = static_cast<int>(t * (l.kind == net::Kind::Wled ? 4 : 1)) % 2 != 0;
            unsigned places = std::clamp(l.leds, 1u, most_smart_places);
            std::vector<uint32_t> colors(places);
            auto keys = l.rows > 1 || l.leds > places ? Snapshot::KeyPaint() : shown.Keys(zk, zk, Group::Smart); // (as HasKeyColors)
            for (unsigned i = 0; i < places; i++)
                colors[i] = ident ? (flash ? 0xFFFFFFu : 0x101010u)
                                  : keys(i, shown.Color(zk, Group::Smart, i, places, t, false, l.kind != net::Kind::Wled));
            smart->SetColors(dk, std::move(colors));
        }
        smart_rested = s.gone;
    }

    /// One frame for everything this thread drives. Returns whether anything animates.
    bool RenderFrame(const Snapshot& s, bool full, bool resend)
    {
        double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        uint64_t now = GetTickCount64();
        bool animating = false;
        bool flash4 = static_cast<int>(t * 4) % 2 != 0;
        std::set<std::string> driven_now;
        std::vector<DeviceView> devs;
        {
            std::lock_guard lock(mutex);
            devs = native_devices;
        }
        auto was = [&](const std::string& key) { return was_driven.count(key) != 0; };
        bool sdk = false;
        std::string sdk_zone;
        for (const auto& d : devs) {
            if (d.backend == Backend::RazerSdk && !d.zones.empty() && s.Driven(d.key, d.zones[0].key)) {
                sdk = true;
                sdk_zone = d.zones[0].key;
            }
        }

        // Razer, Lightswitch's own driver (the probed devices: what the units found)
        if (razer_via_openrgb) {
            for (const auto& info : razer_direct_devs->Get()) {
                std::string dk = "razer|" + info.id, zk = dk + "|led";
                if (!s.Driven(dk, zk)) {
                    if (was(zk))
                        razer_direct_devs->SetColors(info.id, {}); // nothing more: Synapse paints it again
                    continue;
                }
                driven_now.insert(zk);
                Group g = RazerGroup(info.kind, info.name);
                bool ident = s.Identifying(dk, zk, now);
                bool anim = s.Animated(zk, g) || ident;
                animating |= anim;
                if (!(full || anim || !was(zk) || was(zk + "#ident")))
                    continue;
                if (ident)
                    driven_now.insert(zk + "#ident");
                /* The colors at full and the level apart: a device with a brightness of its own
                 * (the level its brightness keys set) takes the level as that brightness, so it
                 * has one level, Lightswitch's (see razer_direct::Devices::SetColors). An alert
                 * and the identify flash show at full, as everywhere. */
                Look look = s.ZoneLook(zk, g);
                int level = ident || s.Alerting(g, look) ? 100 : look.brightness;
                std::vector<uint32_t> colors(info.rows * info.cols);
                auto keys = s.Keys(zk, zk, g, true);
                for (unsigned r = 0; r < info.rows; r++)
                    for (unsigned c = 0; c < info.cols; c++)
                        colors[r * info.cols + c] = ident ? (flash4 ? 0xFFFFFFu : 0u)
                                                             : keys(r * info.cols + c, s.Color(zk, g, c, info.cols, t, true));
                razer_direct_devs->SetColors(info.id, colors, level);
            }
        }
        // Synapse's SDK: in SDK mode the colors; in direct mode only on the periodic resend,
        // to keep the session that keeps Synapse aside (and at once when it opens, or Synapse
        // paints over the first seconds, and when the categories of the devices driven change, so
        // that one switched off is let go)
        if (sdk_session && !razer->IsStuck()) {
            bool ident = sdk && s.Identifying("razersdk|synapse", sdk_zone, now);
            bool anim = sdk && (s.Animated(sdk_zone, Group::Other) || ident);
            animating |= anim;
            unsigned categories = sdk ? RazerChroma::AllCategories : sdk_categories;
            bool moved = categories != sdk_categories_sent || sdk != sdk_colors_sent;
            if (moved || (sdk ? (full || anim || was(sdk_zone + "#ident")) : resend)) {
                if (ident)
                    driven_now.insert(sdk_zone + "#ident");
                std::array<std::array<uint32_t, RazerSdkWorker::Samples>, RazerSdkWorker::Categories> colors;
                for (int c = 0; c < RazerSdkWorker::Categories; c++)
                    for (unsigned i = 0; i < RazerSdkWorker::Samples; i++)
                        colors[c][i] = !sdk ? 0u : ident ? (flash4 ? 0xFFFFFFu : 0u) : s.Color(sdk_zone, Group::Other, i, RazerSdkWorker::Samples, t);
                razer->Submit(colors, categories);
                sdk_categories_sent = categories;
                sdk_colors_sent = sdk;
            }
        }

        // HID LampArray, one color per lamp from left to right
        for (const auto& l : lamp_devs->Get()) {
            std::string dk = "lamp|" + l.id, zk = dk + "|lamps";
            if (!l.allowed || !s.Driven(dk, zk))
                continue; // (one taken off the allow list goes back to its own effects)
            driven_now.insert(zk);
            Group g = LampArrayGroup(l.kind);
            bool ident = s.Identifying(dk, zk, now);
            bool anim = s.Animated(zk, g) || ident;
            animating |= anim;
            /* Key colors go by lamp id, a frame by the lamps' order from left to right: until that
             * is read (a moment after the device is switched on) the look alone shows */
            auto keys = l.layout ? s.Keys(zk, zk, g) : Snapshot::KeyPaint();
            bool ordered = keys.colors && !was(zk + "#keys");
            if (keys.colors)
                driven_now.insert(zk + "#keys");
            if (!(full || anim || ordered || !was(zk) || was(zk + "#ident")))
                continue;
            if (ident)
                driven_now.insert(zk + "#ident");
            std::vector<uint32_t> colors(l.lamps);
            for (unsigned c = 0; c < l.lamps; c++) {
                colors[c] = ident ? (flash4 ? 0xFFFFFFu : 0u) : s.Color(zk, g, c, l.lamps, t);
                if (keys.colors && !ident && c < l.layout->order.size())
                    colors[c] = keys(l.layout->order[c], colors[c]);
            }
            lamp_devs->SetColors(l.id, colors);
        }

        // Alienware monitors
        for (const auto& m : monitors->Get()) {
            std::string dk = "aw|" + m.id, zk = dk + "|leds";
            if (!m.supported)
                continue;
            if (!s.Driven(dk, zk)) {
                if (was(zk))
                    monitors->Clear(m.id);
                continue;
            }
            driven_now.insert(zk);
            bool ident = s.Identifying(dk, zk, now);
            bool anim = s.Animated(zk, Group::Monitor) || ident;
            animating |= anim;
            if (!(full || anim || !was(zk) || was(zk + "#ident")))
                continue;
            if (ident)
                driven_now.insert(zk + "#ident");
            std::array<uint32_t, alienware::LedCount> colors;
            bool flash2 = static_cast<int>(t * 2) % 2 != 0; // slow: the monitor is slow to update
            auto keys = s.Keys(zk, zk, Group::Monitor);
            for (int l = 0; l < alienware::LedCount; l++)
                colors[l] = ident ? (flash2 ? 0xFFFFFFu : 0u) : keys(size_t(l), s.Color(zk, Group::Monitor, l, alienware::LedCount, t, false, true));
            monitors->SetColors(m.id, colors);
        }

        // The Universal Screen's wired ring: streamed
        for (unsigned n = 0; n < lianli::screen_count; n++) {
            std::string dk = "lianli|screen", zk = dk + ScreenZone("|ring", n);
            if (s.Driven(dk, zk)) {
                driven_now.insert(zk);
                bool ident = s.Identifying(dk, zk, now);
                bool anim = s.Animated(zk, Group::Screen) || ident;
                animating |= anim;
                if (full || anim || !was(zk) || was(zk + "#ident")) {
                    if (ident)
                        driven_now.insert(zk + "#ident");
                    lianli::Content content;
                    content.frames.emplace_back(60 * 3);
                    auto& frame = content.frames[0];
                    auto keys = s.Keys(zk, zk, Group::Screen);
                    for (int i = 0; i < 60; i++) {
                        uint32_t rgb = ident ? (flash4 ? 0xFFFFFFu : 0u) : keys(size_t(i), s.Color(zk, Group::Screen, i, 60, t));
                        frame[i * 3] = uint8_t(rgb >> 16);
                        frame[i * 3 + 1] = uint8_t(rgb >> 8);
                        frame[i * 3 + 2] = uint8_t(rgb);
                    }
                    lianli->SetContent(ScreenZone("ring", n), std::move(content));
                }
            } else if (was(zk)) {
                lianli->ClearContent(ScreenZone("ring", n));
            }
        }
        // The LCDs' backlight
        for (unsigned i = 0; i < lianli::lcd_count; i++)
            if (auto [dk, lk] = LcdZone(i); s.Driven(dk, lk))
                driven_now.insert(lk);
        RenderSmart(s, full, t, now, was_driven, driven_now, animating);
        was_driven = std::move(driven_now);
        return animating;
    }

    /// Wireless Lian Li devices store a looping animation; re-rendered only when settings change
    /// (and at a slow pace for the effects that show what happens now, one frame at a time:
    /// `screen` and `music` say which of them has something new, `all` is every device)
    void UpdateWirelessContent(const Snapshot& s, bool all, bool screen, bool music)
    {
        for (const auto& dev : lianli->GetDevices()) {
            if (!dev.wireless)
                continue;
            std::string dk = WirelessDevice(dev), zk = dk + "|" + dev.id;
            if (!s.Driven(dk, zk)) {
                if (all)
                    lianli->Darken(dev.id); // (one black frame if it was lit: it would keep its last colors)
                continue;
            }
            Group g = WirelessGroup(dev);
            Look eff = s.ZoneLook(zk, g);
            const bool fresh = (screen && eff.effect == Effect::Screen) || (music && IsMusic(eff.effect));
            if (!all && (!fresh || eff.brightness == 0 || s.Alerting(g, eff)))
                continue;
            unsigned leds = dev.LedCount();
            auto keys = s.Keys(zk, zk, g);
            lianli::Content content;
            unsigned frame_count = 1;
            float period = Period(eff);
            if (eff.brightness > 0 && IsAnimated(eff.effect) && !IsLive(eff.effect))
                frame_count = eff.effect == Effect::Breathing ? 120 : 150; // compresses to a few KB
            content.frame_ms = frame_count > 1 ? static_cast<unsigned>(period * 1000 / frame_count) : 5000;
            for (unsigned f = 0; f < frame_count; f++) {
                double t = frame_count > 1 ? period * f / frame_count : 0.0;
                std::vector<uint8_t> frame(leds * 3);
                for (unsigned lane = 0; lane < dev.lanes; lane++) {
                    for (unsigned p = 0; p < dev.leds_per_lane; p++) {
                        uint32_t rgb = keys(lane * dev.leds_per_lane + p, s.Color(zk, g, p, dev.leds_per_lane, t, false, true));
                        size_t idx = (lane * dev.leds_per_lane + p) * 3;
                        frame[idx] = uint8_t(rgb >> 16);
                        frame[idx + 1] = uint8_t(rgb >> 8);
                        frame[idx + 2] = uint8_t(rgb);
                    }
                }
                content.frames.push_back(std::move(frame));
            }
            lianli->SetContent(dev.id, std::move(content));
        }
    }

    //------------------------------------------------------------------
    // Status

    void CheckVendorApps(uint64_t now, bool force)
    {
        if (!force && now < next_vendor_check)
            return;
        next_vendor_check = now + (trouble ? 60000 : 300000);
        auto apps = environment::FindVendorApps();
        std::set<std::wstring> before;
        for (const auto& a : vendor_apps)
            before.insert(a.name);
        for (const auto& a : apps) {
            if (!before.count(a.name))
                hdrlog::Write("Lighting: %ls is running (%ls)", a.name.c_str(), a.found_as.c_str());
        }
        vendor_apps = std::move(apps);
    }

    /// Whether a look with this effect lights anything (mutex held)
    bool EffectLitLocked(Effect effect) const
    {
        auto lit = [effect](const Look& look) { return look.effect == effect && look.brightness > 0; };
        bool any = lit(global), shown = global.effect == effect;
        for (const auto& g : group_look)
            if (g) {
                const Look look = adoption::Over(*g, global);
                any |= lit(look);
                shown |= look.effect == effect;
            }
        // (a zone with a brightness only shows its group's effect, even where the group is at 0)
        return any || std::any_of(zone_look.begin(), zone_look.end(), [&](const auto& z) {
            return z.second.level_only ? shown && z.second.brightness > 0 : lit(z.second);
        });
    }

    /// Screen: the display is copied only while a look uses the effect and somebody is looking (lighting thread)
    void UpdateScreenColors()
    {
        bool used;
        {
            std::lock_guard lock(mutex);
            used = Outputs() && master && !away && drive_outputs && EffectLitLocked(Effect::Screen);
        }
        if (used != screen_sampler.Running()) {
            screen_sampler.Run(used);
            hdrlog::Write("Lighting: %s", used ? "copying the main display's colors (the Screen effect)" : "no longer copying the display");
        }
    }

    /// Beat and Spectrum: the same for the sound the PC plays (lighting thread)
    void UpdateMusic()
    {
        bool used;
        {
            std::lock_guard lock(mutex);
            used = Outputs() && master && !away && drive_outputs && (EffectLitLocked(Effect::Beat) || EffectLitLocked(Effect::Spectrum));
        }
        if (used != music_sampler.Running()) {
            music_sampler.Run(used); // (not under the lock: the sampler takes it to say that something changed)
            if (!used)
                hdrlog::Write("Lighting: no longer listening to what the PC plays");
        }
    }

    /// How many rows a zone split into these parts has on the page: the parts that fit in its
    /// LEDs, and the Rest where some are left over; 0 while the zone isn't there. (under the lock)
    size_t SplitRows(const std::string& zone_key, const std::vector<SplitPart>& parts) const
    {
        size_t rows = 0;
        for (const auto& [device, zones] : orgb_whole)
            for (const auto& z : zones)
                if (z.key == zone_key && z.splittable) {
                    unsigned at = 0;
                    for (const auto& part : parts) {
                        if (at >= z.leds)
                            break;
                        at += std::min(part.leds, z.leds - at);
                        rows++;
                    }
                    if (at < z.leds)
                        rows++;
                }
        return rows;
    }

    /// (lighting thread)
    void UpdateHeat(uint64_t now)
    {
        // (nobody is looking: the graphics card is not asked; it is at once when somebody is back)
        if (away) {
            heat_resumed = 0;
            return;
        }
        if (now < next_heat)
            return;
        next_heat = now + 2000;
        bool used;
        HeatSource source;
        HeatRange range;
        {
            std::lock_guard lock(mutex);
            source = heat_source;
            range = ValidHeatRange(heat_range);
            used = Outputs() && master && EffectLitLocked(Effect::Heat);
        }
        if (!used) {
            next_heat = 0; // (read at once when the lights with it come on)
            heat_celsius = heat_not_read;
            heat_resumed = 0;
            return;
        }
        if (!heat_resumed)
            heat_resumed = now;
        nvddc::GpuStats gpu;
        if (source == HeatSource::Cpu) {
            gpu.temperature = cpu_temperature.Read();
            if (gpu.temperature == heat_not_read || (gpu.temperature < 0 && now - heat_resumed < 10000)) {
                /* Its thread has only just been asked (the start, or somebody is back), or what it
                 * asks has nothing new yet after a sleep: the lights stay as they are until there is
                 * an answer, rather than turn cold for a moment */
                next_heat = now + 250;
                heat_celsius = heat_not_read;
                return;
            }
        } else {
            if (!heat_gpu_known)
                heat_gpu_known = screen::MainGpuIds(heat_gpu_vendor, heat_gpu_device);
            // Radeon: that card's, and not when that card is another vendor's (as on the stats page)
            if (!nvddc::GetGpuStats(gpu) && (!heat_gpu_known || heat_gpu_vendor == 0x1002))
                amdgpu::GetGpuStats(gpu, heat_gpu_known ? heat_gpu_device : 0);
        }
        heat_celsius = gpu.temperature;
        int step = adoption::HeatStep(gpu.temperature, heat_step, range, heat_steps);
        if (step != heat_step.exchange(step)) {
            std::lock_guard lock(mutex);
            dirty = dirty_orgb = true; // (the caller's loop and the OpenRGB thread render again)
            cond.notify_all();
        }
    }

    /// Somebody may be looking at the status: a window of the program shows, or this is the
    /// self-test's engine, which waits for it
    bool Watched(uint64_t tick) const
    {
        if (!notify_wnd || !drive_outputs)
            return true;
        if (tick - status_asked < 3000)
            return true;
        bool shows = false;
        EnumThreadWindows(
            GetWindowThreadProcessId(notify_wnd, nullptr),
            [](HWND w, LPARAM param) -> BOOL {
                if (!IsWindowVisible(w))
                    return TRUE;
                *reinterpret_cast<bool*>(param) = true;
                return FALSE;
            },
            reinterpret_cast<LPARAM>(&shows));
        return shows;
    }

    void UpdateStatus(uint64_t now)
    {
        Status st;
        st.heat_celsius = heat_celsius;
        st.screen_colors_failed = screen_sampler.Running() && screen_sampler.Failed() && !screen_sampler.Latest();
        st.no_sound_to_follow = music_sampler.Failed();
        st.openrgb_connected = orgb_connected;
        if (Watched(now))
            ExpectOpenRGB(60000);
        st.openrgb_installed = !FindOpenRGB().empty();
        st.openrgb_service = OpenRGBServiceExists();
        st.openrgb_unresponsive = orgb_unresponsive;
        st.openrgb_ours = OurOpenRGBRunning();
        st.openrgb_autostarting = !auto_started || st.openrgb_ours;
        st.openrgb_too_old = OpenRGBTooOld();
        st.openrgb_all_networks = orgb_connected && orgb_all_networks;
        /* A restart, step by step, so the user isn't left guessing: OpenRGB has to be seen to go
         * down first (right after the request it still answers), then to come back, and then its
         * device list has to stop moving: OpenRGB finds its devices one after the other, and for
         * a moment even loses the ones it had, so the restart is only complete once the count
         * has stood still for a while: a few seconds when it is back at the number it had before
         * the restart, much longer below that (a slow device can follow ten seconds after the
         * one before it). One that stays up for 20 s was not restarted after all (a
         * copy the user started is only reconnected to); one that is not back and settled after
         * two minutes has failed. When no device was known before the restart, none is a count
         * that can stand still too (OpenRGB may find nothing on this PC). */
        constexpr uint64_t settle_ms = 3000, settle_short_ms = 20000, shown_ms = 10000;
        bool restarting, saw_down, failed;
        uint64_t ended;
        bool process = true;
        size_t count = orgb_count.load();
        {
            std::lock_guard lock(mutex);
            restarting = openrgb_restarting;
        }
        if (restarting)
            process = ProcessRunning(L"OpenRGB.exe");
        {
            std::lock_guard lock(mutex);
            if (openrgb_restarting) {
                uint64_t tick = GetTickCount64();
                bool up = st.openrgb_connected && !st.openrgb_unresponsive && (count > 0 || restart_expected == 0);
                uint64_t age = tick - restart_started;
                if (!st.openrgb_connected || !process)
                    restart_saw_down = true;
                if (!up || count != restart_count || !restart_count_since) {
                    restart_count = up ? count : 0;
                    restart_count_since = tick;
                }
                bool all = restart_expected > 0 && count >= restart_expected;
                bool settled = up && (restart_saw_down || age > 20000)
                    && tick - restart_count_since >= (all ? settle_ms : settle_short_ms);
                if (settled || age > 120000) {
                    openrgb_restarting = false;
                    restart_failed = !up;
                    restart_ended = tick;
                    hdrlog::Write("OpenRGB: restart %s after %llu s (%zu devices)", up ? "complete" : "failed: it did not come back",
                                  static_cast<unsigned long long>(age / 1000), count);
                }
            }
            else if (st.openrgb_connected && !st.openrgb_unresponsive) {
                orgb_count_peak = std::max(orgb_count_peak, count);
            }
            restarting = openrgb_restarting;
            saw_down = restart_saw_down;
            failed = restart_failed;
            ended = restart_ended;
        }
        st.openrgb_restarting = restarting;
        bool just_ended = ended && GetTickCount64() - ended < shown_ms;
        if (restarting)
            st.openrgb_status = !saw_down               ? std::wstring(T(L"Restarting: closing OpenRGB…"))
                : !process                              ? std::wstring(T(L"Restarting: OpenRGB is closed, starting it again…"))
                : !st.openrgb_connected                 ? std::wstring(T(L"Restarting: OpenRGB is starting…"))
                : count == 0                            ? std::wstring(T(L"Restarting: OpenRGB is back, looking for its devices…"))
                                                        : TN(L"Initializing: %1 device so far…|Initializing: %1 devices so far…",
                                                             static_cast<long long>(count));
        else if (just_ended && failed)
            st.openrgb_status = T(L"OpenRGB did not come back. Start it yourself, or try again.");
        else if (just_ended && st.openrgb_connected)
            st.openrgb_status = TN(L"Restart complete: %1 device|Restart complete: %1 devices", static_cast<long long>(count));
        else if (st.openrgb_unresponsive)
            st.openrgb_status = T(L"OpenRGB stopped responding");
        else if (st.openrgb_connected)
            st.openrgb_status = TN(L"%1 device|%1 devices", static_cast<long long>(count));
        else
            st.openrgb_status = !st.openrgb_installed ? T(L"not installed (a free program that controls many more devices)") // lang: follows "OpenRGB: "
                : st.openrgb_too_old                  ? T(L"OpenRGB isn't running. This version can't be limited to this PC. Update it.")
                                                      : T(L"OpenRGB isn't running");
        st.razer_active = razer->IsActive();
        st.razer_status = drive_outputs ? razer->Status() : L"(not started in diagnostics mode)";
        st.outputs_enabled = drive_outputs && master;
        st.master = master;
        if (razer_via_openrgb)
            st.razer_status = T(L"controlled directly by Lightswitch"); // lang: follows "Razer: "
        if (razer_via_openrgb) {
            // (Synapse's lock is not in the way of the devices driven directly)
            razer_lock_busy_count = 0;
            razer_lock_was_stuck = false;
        } else if (GetTickCount64() >= next_razer_lock_check) {
            next_razer_lock_check = GetTickCount64() + 5000;
            bool busy = RazerChroma::DeviceLockBusy();
            razer_lock_busy_count = busy ? razer_lock_busy_count + 1 : 0;
            if (razer_lock_busy_count == 3)
                hdrlog::Write("Razer: device lock has been held for 10+ s; Synapse can't update the devices");
            razer_lock_was_stuck = razer_lock_busy_count >= 3;
        }
        if (razer_lock_was_stuck)
            st.razer_status = T(L"Razer devices are locked by another program");
        const std::string lianli_said = lianli->GetStatus();
        st.lianli_status = LianLiStatusText(lianli_said);
        st.screen_status = panel ? panel->Status() : L"";
        st.screen_known = screen_known;
        if (lcd_dropped_said)
            // lang: how the small USB screen is, beside its name; max 32
            st.screen_status = screen_port_reset == 1 ? T(L"Not on USB: resetting its port") : T(L"Not on USB: try Reconnect");
        st.screen_port_reset = screen_port_reset;
        uint64_t tick = GetTickCount64();
        st.screen_reconnecting = tick < screen_reconnect_until || tick < screen_back_until;
        /* The helper's port reset keeps the Screen tab only for a drop of the last half minute:
         * it retries for hours while the screen is unplugged, and then the tab goes */
        st.screen_port_returning = screen_port_reset == 1 && screen_seen_at && tick - screen_seen_at < 30000;
        if (st.screen_reconnecting)
            st.screen_status = T(L"Reconnecting…"); // lang: the small USB screen; max 28
        {
            std::lock_guard lock(mutex);
            st.screen_can_reconnect = !screen_hub.empty();
        }
        st.dynamic_lighting = dynamic_lighting == environment::DynamicLighting::On;

        // Trouble: a device refusing or control being lost (the vendor programs are looked for again)
        bool now_trouble = lianli_said.find("busy") != std::string::npos || razer_lock_was_stuck || st.openrgb_unresponsive
            || orgb_losing;
        if (now_trouble && !trouble)
            hdrlog::Write("Lighting: a device refuses or lost control; looking for vendor programs");
        bool force_check = now_trouble && !trouble;
        trouble = now_trouble;
        {
            std::lock_guard lock(mutex);
            force_check |= std::exchange(conflicts_wanted, false);
        }
        CheckVendorApps(now, force_check);

        std::lock_guard lock(mutex);
        // The names we give in OpenRGB's list, which is otherwise only made when OpenRGB's changes
        if (const lang::Table* table = lang::current.load(); table != orgb_language) {
            orgb_language = table;
            for (auto& d : orgb_devices)
                if (auto whole = orgb_whole.find(d.key); whole != orgb_whole.end()) {
                    d.zones = SplitZonesLocked(whole->second);
                    Resolve(d);
                }
        }
        st.devices = orgb_devices;
        st.devices.insert(st.devices.end(), native_devices.begin(), native_devices.end());
        // The switches as they are now (the lists were made up to a second ago)
        for (auto& d : st.devices) {
            auto dev = device_on.find(d.key);
            d.on = dev != device_on.end() && dev->second && d.supported;
            for (auto& z : d.zones) {
                auto zs = zone_on.find(z.key);
                z.on = zs != zone_on.end() && zs->second;
                auto lk = zone_look.find(z.key);
                z.look = lk != zone_look.end() ? std::optional<Look>(ZoneLookLocked(z.key, z.group)) : std::nullopt;
                // (lit by Lightswitch right now; not: held dark)
                z.driven = d.supported && st.outputs_enabled && OnLocked(d.key, z.key)
                    && !(d.backend == Backend::LampArray && st.dynamic_lighting);
            }
        }
        std::stable_sort(st.devices.begin(), st.devices.end(), [](const DeviceView& a, const DeviceView& b) {
            if (a.group != b.group)
                return int(a.group) < int(b.group);
            int by_name = _wcsicmp(a.name.c_str(), b.name.c_str());
            return by_name != 0 ? by_name < 0 : a.key < b.key; // (those of one name in the order of their numbers)
        });
        for (const auto& d : st.devices)
            for (const auto& z : d.zones)
                if (z.backlight)
                    st.screen_lcd = true;
        // Which vendor programs may hold which of the devices found
        for (const auto& app : vendor_apps) {
            Conflict c;
            c.app = app.name;
            c.holds = app.holds;
            c.advice = app.advice;
            c.running = app.has_window ? L"is running" : L"runs as background services (no window to quit)"; // (for the report)
            c.windowless = !app.has_window;
            c.closable = app.closable;
            c.program = app.program;
            if (app.closable) {
                bool several = app.names.size() > 1, services = false;
                for (const auto& f : app.found)
                    services |= f.kind == vendor_programs::Kind::Service;
                c.several = several;
                // lang: here: with the button below
                c.advice = std::wstring(several ? T(L"Close them here.") : T(L"Close it here.")) + L" "
                    + (services ? T(L"The background services start again when Windows restarts.")
                       : several ? T(L"They stay closed until you open them again.")
                                 : T(L"It stays closed until you open it again."));
            } else if (!app.has_window) {
                c.advice = lang::Fill(T(L"Open %1, turn off its control of those devices, then press Rescan."), { app.name });
            }
            /* Synapse is expected next to Lightswitch's own Razer driver, and is the way in through
             * its Chroma SDK: only said when the devices' lock is stuck (in the notice and on the rows) */
            bool synapse = app.name == L"Razer Synapse";
            bool quiet = synapse && !razer_lock_was_stuck;
            for (auto& d : st.devices) {
                std::wstring text = Lower(LoggedName(d) + L" " + d.name + L" " + Widen(vendor_of.count(d.key) ? vendor_of.at(d.key) : std::string()));
                bool match = app.everything;
                // (a smart light's name is the user's own, and none of these programs' business)
                for (const auto& b : app.brands)
                    match |= d.backend != Backend::Network && text.find(b) != std::wstring::npos;
                if (app.board_suite && d.backend == Backend::OpenRGB
                    && (d.group == Group::Motherboard || d.group == Group::Memory || d.group == Group::FansStrips))
                    match = true;
                if (match) {
                    c.relevant = true;
                    if (!quiet && d.vendor_app.empty())
                        d.vendor_app = app.name;
                }
            }
            if (synapse && !razer_via_openrgb)
                // lang: in quotes: the start of the option's text there
                c.advice = T(L"The Razer devices have been locked for over 10 seconds. Restart Synapse, or turn on "
                             L"“Drive Razer devices directly” in Lighting setup.");
            if (c.relevant && !quiet) {
                st.can_close |= c.closable;
                st.conflicts.push_back(std::move(c));
            }
        }
        TellApart(st.devices); // (after the names were looked through for makers)
        st.closing = closing;
        if (close_result_at && GetTickCount64() - close_result_at < 180000)
            st.close_result = close_result;
        for (const auto& d : st.devices) {
            st.razer_present |= d.backend == Backend::Razer || d.backend == Backend::RazerSdk;
            st.lianli_present |= d.backend == Backend::LianLi;
            for (const auto& z : d.zones)
                st.resizable_zones |= z.resizable;
        }
        st.razer_present |= !razer_usb.empty();
        std::vector<std::wstring> synapse_runs;
        for (const auto& app : vendor_apps)
            if (app.name == L"Razer Synapse")
                for (const auto& f : app.found)
                    synapse_runs.push_back(f.name);
        const bool synapse_shows = brightness_keys::SynapseShowsColors(synapse_runs);
        st.razer_way_offered = !razer_via_openrgb || synapse_shows;
        if (!razer_via_openrgb && !synapse_runs.empty() && !synapse_shows)
            // lang: follows "Razer: "; in quotes: the start of the option's text below it
            st.razer_status = T(L"Synapse 4 doesn't show colors from other programs. Turn on “Drive Razer devices directly”.");
        st.screen_on_usb = lianli_presence.ring || lianli_presence.lcd || lianli_presence.vision;
        if (lianli_presence.vision && !lianli_presence.ring && !lianli_presence.lcd && !st.screen_reconnecting && !st.screen_port_returning)
            st.screen_name = T(L"Vision 9.2 screen"); // lang: a small USB screen from Lian Li; max 24
        // (not a Universal Screen that was there once: it may be sold)
        st.lianli_present |= lianli_presence.dongle || st.screen_on_usb || !lianli_seen.empty();
        // Hardware only OpenRGB reaches, and no OpenRGB
        st.openrgb_hint_text = openrgb_hint;
        st.openrgb_hint = !openrgb_hint.empty() && !st.openrgb_installed && !st.openrgb_service && !st.openrgb_connected;
        st.openrgb_install_failed = st.openrgb_hint && openrgb_install_failed;
        bool changed = !(st == status);
        status = std::move(st);
        if (changed && notify_wnd)
            PostMessageW(notify_wnd, notify_msg, 0, 0);
    }

    /// Whether an LCD that is on USB is switched on
    bool AnyLcdLit(const Snapshot& s) const
    {
        for (unsigned i = 0; i < lianli::lcd_count; i++)
            if (auto [dk, zk] = LcdZone(i);
                s.Driven(dk, zk) && (i == lianli::lcd_vision ? lianli_presence.vision : lianli_presence.lcd && i < std::max(lianli_presence.screens, 1u)))
                return true;
        return false;
    }

    /* The session ends and this thread's dark pass has been handed to the drivers (lighting
     * thread). Their threads send it at once, each to its own devices, in well under a second;
     * the LCD's backlight and the wireless devices' uploads are the things they say they have
     * done. So: until the dark has been on for a moment, the LCD (if it is there and driven) has
     * taken backlight 0, no picture is being written to it (one cut off part way leaves the
     * panel out of step), every driven wireless device shows its dark upload, and the smart
     * lights that answer have been given back or switched off; or until
     * leave_until. Sets whether the LCD and the wireless devices have. */
    void SettleDark(const Snapshot& s, bool& lcd_dark, bool& wireless_dark)
    {
        constexpr uint64_t settle_ms = 800;
        bool lcd = drive_outputs && AnyLcdLit(s);
        uint64_t settled_at, until;
        {
            std::lock_guard lock(mutex);
            settled_at = dark_since + settle_ms;
            until = leave_until;
        }
        for (;;) {
            lcd_dark = !lcd || lianli->ShownScreenBrightness() == 0;
            bool writing = lianli->ScreenPictureInFlight();
            wireless_dark = true;
            if (drive_outputs)
                for (const auto& d : lianli->GetDevices())
                    if (d.wireless && !d.confirmed && s.Driven(WirelessDevice(d), WirelessDevice(d) + "|" + d.id))
                        wireless_dark = false;
            uint64_t now = GetTickCount64();
            if ((lcd_dark && !writing && wireless_dark && smart->Settled() && now >= settled_at) || now >= until)
                return;
            Sleep(20);
        }
    }

    //------------------------------------------------------------------

    void Start()
    {
        {
            std::lock_guard lock(mutex);
            running = true;
            HoldTimer(); // (before a thread runs)
        }
        thread = std::thread([this]() { Run(); });
        orgb_thread = std::thread([this]() { RunOpenRGB(); });
    }

    void Run()
    {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch lighting");
        razer = std::make_unique<RazerSdkWorker>();
        lianli = std::make_unique<lianli::Manager>(false); // each part opened once it is switched on
        monitors = std::make_unique<alienware::Monitors>();
        razer_direct_devs = std::make_unique<razer_direct::Devices>();
        // (a level turned on a device shows at once: the thread is woken for it)
        razer_direct_devs->SetLevelNotify([this] {
            {
                std::lock_guard l(mutex);
                device_levels = true;
            }
            cond.notify_all();
        });
        lamp_devs = std::make_unique<lamparray::Devices>();
        // No panel in diagnostics: it reads sensors and feeds the LCD
        if (drive_outputs)
            panel = std::make_unique<screen::Panel>(*lianli);

        uint64_t next_status = 0, next_full = 0, last_render = 0, next_discover = 0, next_hint = 0;
        uint64_t changed_at = GetTickCount64();
        uint64_t next_wireless_screen = 0, last_wireless_screen_gen = 0;
        bool wireless_screen_sent = false;
        bool wireless_waiting = false;
        uint64_t next_wireless_music = 0;
        uint32_t last_wireless_music = 0;
        bool last_no_sound = false;
        std::array<int, lianli::lcd_count> last_screen;
        last_screen.fill(-1);
        std::string last_wireless;
        bool wireless_follows = false;
        std::unique_lock lock(mutex);
        while (!quit) {
            bool was_dirty = std::exchange(dirty, false);
            const bool music_was_turned = std::exchange(music_turned, false);
            bool changed = std::exchange(devices_changed, false);
            bool reopen_lianli = std::exchange(lianli_reconnect, false);
            bool reassert = std::exchange(razer_reassert, false), back = !away;
            device_levels = false;
            bool switches = std::exchange(switches_changed, false);
            bool leave = leaving && !left_native;
            bool show_status = std::exchange(status_wanted, false);
            lock.unlock();
            uint64_t now = GetTickCount64();
            if (was_dirty || music_was_turned || changed || reassert)
                changed_at = now;
            if (reassert)
                razer_direct_devs->Reassert(back);
            if (changed) {
                razer_direct_devs->Rescan();
                lamp_devs->Rescan();
                monitors->Rescan();
                lianli->Check(); // the Universal Screen's hub drops now and then: find out at once
                next_hint = 0;
            }
            if (reopen_lianli)
                lianli->Reconnect();
            if (changed || switches || was_dirty || now >= next_discover) {
                DiscoverNative(now, changed);
                ApplyAllowLists();
                next_discover = now + 1000;
            }
            if (unsigned n = lamp_devs->HandBacks(); n != lamp_hand_backs) {
                lamp_hand_backs = n;
                std::lock_guard l(mutex);
                orgb_reassert = dirty_orgb = true;
                cond.notify_all();
            }
            if (now >= next_hint) {
                // (only worth the look while OpenRGB is nowhere)
                openrgb_hint = FindOpenRGB().empty() && !OpenRGBServiceExists() ? environment::OpenRGBHardwareHint() : L"";
                next_hint = now + 5 * 60 * 1000;
            }

            constexpr uint64_t min_frame_ms = 40;
            if (now - last_render < min_frame_ms) {
                Sleep(static_cast<DWORD>(min_frame_ms - (now - last_render)));
                now = GetTickCount64();
            }
            last_render = now;
            for (const auto& [id, percent] : razer_direct_devs->TakeLevelChanges())
                AdoptLevel(id, percent);
            UpdateScreenColors();
            UpdateMusic();
            Snapshot s = TakeSnapshot();

            bool resend = now >= next_full;
            if (resend)
                next_full = now + 10000;
            bool animating = false;
            if (drive_outputs) {
                animating = RenderFrame(s, was_dirty || music_was_turned || resend, resend);
                std::string wireless;
                bool wireless_screen = false, wireless_music = false;
                for (const auto& d : lianli->GetDevices()) {
                    if (!d.wireless)
                        continue;
                    std::string dk = WirelessDevice(d), zk = dk + "|" + d.id;
                    bool driven = s.Driven(dk, zk);
                    // (with its LEDs: a fan group may be listed with more fans than before)
                    wireless += d.id + (driven ? "+" : "-") + std::to_string(d.LedCount());
                    if (driven) {
                        Group g = WirelessGroup(d);
                        Look eff = s.ZoneLook(zk, g);
                        if (eff.effect == Effect::Screen && eff.brightness > 0 && !s.Alerting(g, eff))
                            wireless_screen = true;
                        wireless_music |= IsMusic(eff.effect) && eff.brightness > 0 && !s.Alerting(g, eff);
                    }
                }
                uint64_t screen_gen = screen_sampler.Generation();
                bool wireless_changed = was_dirty || wireless != last_wireless;
                bool screen_refresh = wireless_screen && s.screen_grid
                    && (!wireless_screen_sent || (screen_gen != last_wireless_screen_gen && now >= next_wireless_screen));
                // (sent dark while the first picture was awaited, and there won't be one: the look's color)
                screen_refresh |= wireless_screen && wireless_waiting && !s.screen_waiting && !s.screen_grid;
                // (the loudness: once a second at most too, and only when it has changed)
                const uint32_t loudness = s.sound ? s.sound->slow_changes : 0;
                bool music_refresh = wireless_music && now >= next_wireless_music
                    && (loudness != last_wireless_music || s.no_sound != last_no_sound);
                if (music_refresh || (wireless_changed && wireless_music)) { // (either way they are given the newest)
                    last_wireless_music = loudness;
                    last_no_sound = s.no_sound;
                    next_wireless_music = now + 1000;
                }
                if (wireless_changed || screen_refresh || music_refresh) {
                    wireless_waiting = wireless_screen && s.screen_waiting;
                    UpdateWirelessContent(s, wireless_changed, screen_refresh, music_refresh);
                    last_wireless = wireless;
                    if (wireless_screen && s.screen_grid && (wireless_changed || screen_refresh)) {
                        wireless_screen_sent = true;
                        last_wireless_screen_gen = screen_gen;
                        next_wireless_screen = now + 1000;
                    }
                }
                wireless_follows = idle_pace::WirelessFollows(s.dark, wireless_screen, wireless_music, !s.no_sound && s.sound && s.sound->moving);
                if (!wireless_screen) {
                    wireless_screen_sent = false;
                    last_wireless_screen_gen = 0;
                    next_wireless_screen = 0;
                }
                std::array<int, lianli::lcd_count> lcds; // each LCD's brightness (-1: not driven)
                for (unsigned i = 0; i < lianli::lcd_count; i++) {
                    auto [dk, zk] = LcdZone(i);
                    lcds[i] = !s.Driven(dk, zk) ? -1 : s.Identifying(dk, zk, now) ? 100 : s.backlight;
                }
                /* Nothing is drawn for an LCD nobody can see (switched off, dark, at brightness 0 or
                 * not on USB): the panel is set to Off meanwhile, and its own settings bring the page
                 * back at once */
                if (panel) {
                    screen::Settings shown = s.screen;
                    if (*std::max_element(lcds.begin(), lcds.end()) <= 0 || !AnyLcdLit(s))
                        shown.mode = screen::Mode::Off;
                    panel->Set(shown);
                }
                for (unsigned n = 0; n < lianli::lcd_count; n++)
                    if (lcds[n] >= 0 && lcds[n] != last_screen[n])
                        lianli->SetScreenBrightness(lcds[n], n);
                last_screen = lcds;
            }
            if (leave) {
                /* No more pictures for the LCD, and the stats page ends here: it saves today's
                 * network count as its thread ends, which the process's end would cut off */
                lianli->HoldScreenPictures();
                panel.reset();
                bool lcd_dark = false, wireless_dark = false;
                SettleDark(s, lcd_dark, wireless_dark);
                std::lock_guard l(mutex);
                left_native = true;
                lcd_left_dark = lcd_dark;
                wireless_left_dark = wireless_dark;
                cond.notify_all();
            }

            UpdateHeat(now);
            if (now >= next_status || show_status) {
                UpdateStatus(now);
                status_at = GetTickCount64();
                next_status = now + 1000;
            }

            lock.lock();
            if (quit)
                break;
            if (GetTickCount64() - look_changed_at >= 500)
                SaveLooksLocked();
            uint64_t tick = GetTickCount64();
            bool brisk = !animating
                && (trouble || wireless_follows || openrgb_restarting || look_unsaved || !group_looks_unsaved.empty() || !zone_looks_unsaved.empty()
                    || (next_heat && !away) || tick < screen_reconnect_until || tick < screen_back_until
                    || std::any_of(identify.begin(), identify.end(), [tick](const auto& i) { return i.second > tick; })
                    || Watched(tick));
            Moves(moving, animating);
            cond.wait_for(lock, std::chrono::milliseconds(idle_pace::Rest(animating, brisk, tick, changed_at)), [this] {
                return quit || dirty || music_turned || razer_reassert || device_levels || lianli_reconnect || status_wanted;
            });
        }
        bool leave = leaving;
        lock.unlock();

        /* The session ends with the lights out: the drivers are left as they are, their threads
         * holding the dark, until the process ends. Closed, each would hand its devices back
         * (a LampArray to its own effects, the Razer devices to Synapse, the AW2725QF's bridge
         * let go). */
        if (leave) {
            (void)razer.release();
            (void)panel.release();
            (void)lianli.release();
            (void)monitors.release();
            (void)razer_direct_devs.release();
            (void)lamp_devs.release();
            return;
        }

        // Leave devices in a sane state: each driver hands its devices back as it closes. The
        // SDK thread is told first so its shutdown runs while the others wind down. The Razer
        // units go last: one waiting on a receiver for a wireless device (up to five seconds) can
        // outlast the 4 s the engine waits for this thread, and the LampArray devices, handed back
        // in milliseconds, must not wait behind it.
        if (pc_gone)
            smart->SessionEnding();
        smart->Stop(); // (they are given back meanwhile; ~Engine waits a moment for that)
        if (razer)
            razer->AskStop();
        panel.reset();
        lianli.reset();
        monitors.reset();
        lamp_devs.reset();
        razer_direct_devs.reset();
        if (razer && !razer->Stop(3000))
            (void)razer.release();
        else
            razer.reset();
        /* Here and not with this object: the window's thread, which destroys it, must not wait for
         * a graphics driver that hangs, and an object that is left behind for another thread's sake
         * must not go on copying the display and listening */
        screen_sampler.Run(false);
        music_sampler.Run(false);
    }

    /**
     * A Razer device's brightness was turned on the device itself (its brightness keys): its
     * level in Lightswitch takes that value, so there stays one level. That is the level of its
     * own look if it has one, else of its group's; a group that showed the main look gets a look
     * of its own (the main look with the new level), so the rest of the lights stay as they are.
     * Saved like any change of a look. Lighting thread.
     */
    bool IdentifyingLocked(const std::string& key, uint64_t now) const
    {
        auto it = identify.find(key);
        return it != identify.end() && it->second > now;
    }

    void AdoptLevel(const std::string& id, int percent)
    {
        Group g = Group::Other;
        std::wstring name;
        for (const auto& info : razer_direct_devs->Get())
            if (info.id == id) {
                g = RazerGroup(info.kind, info.name);
                name = info.name;
            }
        std::string zk = "razer|" + id + "|led";
        bool own = false;
        adoption::AdoptResult result = adoption::AdoptResult::Unchanged;
        {
            std::lock_guard lock(mutex);
            auto z = zone_look.find(zk);
            own = z != zone_look.end();
            const uint64_t now = GetTickCount64();
            const Look look = ZoneLookLocked(zk, g);
            const bool flashing = adoption::AlertShows(alert_group, g, look) || IdentifyingLocked("razer|" + id, now) || IdentifyingLocked(zk, now);
            if (!adoption::TakesDeviceLevel(!master || away, !OnLocked("razer|" + id, zk), flashing))
                return;
            if (own) {
                if (z->second.brightness == percent)
                    return;
                z->second.brightness = percent;
                zone_looks_unsaved.insert(zk);
            } else {
                result = adoption::AdoptGroupLevel(global, group_look[int(g)], group_adopted[int(g)], percent);
                if (result == adoption::AdoptResult::Unchanged)
                    return;
                group_looks_unsaved.insert(int(g));
            }
            look_changed_at = GetTickCount64();
            Changed(false);
        }
        if (result == adoption::AdoptResult::ReturnedToMain)
            hdrlog::Write("Lighting: %ls set to %d%% on the device itself; its group follows the main colors again", name.c_str(), percent);
        else
            hdrlog::Write("Lighting: %ls set to %d%% on the device itself; the level of its %s is now that", name.c_str(), percent,
                          own ? "own look" : "group");
        if (notify_wnd)
            PostMessageW(notify_wnd, notify_msg, 0, 0);
    }

    void Changed(bool switches)
    {
        dirty = dirty_orgb = true;
        if (switches)
            switches_changed = true;
    }
};

//---------------------------------------------------------------------------

Engine::Engine(HWND notify_wnd, UINT notify_msg, bool drive_outputs, bool away)
    : Engine(notify_wnd, notify_msg, drive_outputs, away, true)
{
}

Engine::Engine(HWND notify_wnd, UINT notify_msg, bool drive_outputs, bool away, bool start)
    : impl(std::make_unique<Impl>(notify_wnd, notify_msg, drive_outputs))
{
    // (set before the threads start, so no frame goes out lit first)
    if (away) {
        impl->away = true;
        hdrlog::Write("Lighting: nobody is looking from the start (no display on): dark for now");
    }
    if (start)
        impl->Start();
    else
        impl->HoldTimer();
}

Engine::~Engine()
{
    End();
}

void Engine::LetGo()
{
    if (!impl->thread.joinable())
        return;
    HWND notify_wnd = impl->notify_wnd;
    UINT notify_msg = impl->notify_msg;
    bool drive_outputs = impl->drive_outputs, away = impl->away;
    std::optional<Group> alert_group;
    uint32_t alert_color;
    Status status;
    std::optional<ready_scenes::Undo> undo;
    std::wstring last_preset;
    std::optional<std::pair<std::string, keycolors::Colors>> key_preview;
    {
        std::lock_guard lock(impl->mutex);
        undo = impl->undo;
        last_preset = impl->last_preset;
        key_preview = impl->key_preview;
        alert_group = impl->alert_group;
        alert_color = impl->alert_color;
        status = impl->status;
    }
    /* Nobody waits for this copy's window now, and the lock that lets the other user's copy begin opens
     * once this returns: a smart light slow to answer gets more time than at a quit, or it would be
     * given back over what that copy shows. (That copy waits 10 s at most: sessions::Core.) */
    End(5000);
    // What the pages read and set in between: the settings as stored, and what was last known
    impl = std::make_unique<Impl>(notify_wnd, notify_msg, drive_outputs);
    impl->away = away;
    impl->alert_group = alert_group;
    impl->alert_color = alert_color;
    impl->status = std::move(status);
    // ... and what is only in memory: the way back from a scene, and what an open "Key colors" window tries out
    impl->undo = std::move(undo);
    impl->last_preset = std::move(last_preset);
    impl->key_preview = std::move(key_preview);
    impl->ShowKeyColorsLocked(); // (no thread runs yet)
    impl->HoldTimer();
}

void Engine::TakeBack()
{
    if (!impl->thread.joinable())
        impl->Start();
}

/// Ends the threads, which hand their devices back; one that hangs is left behind, and `impl` with it
void Engine::End(unsigned smart_ms)
{
    {
        std::lock_guard lock(impl->mutex);
        impl->quit = true;
        impl->running = false; // (a thread left behind doesn't take the timer again)
        impl->SaveLooksLocked();
    }
    impl->cond.notify_all();
    bool left_behind = false;
    auto join = [&left_behind](std::thread& t, const char* what) {
        if (!t.joinable())
            return;
        if (WaitForSingleObject(static_cast<HANDLE>(t.native_handle()), 4000) == WAIT_OBJECT_0) {
            t.join();
        } else {
            hdrlog::Write("Lighting: the %s thread didn't stop in 4 s; leaving it behind", what);
            t.detach();
            left_behind = true;
        }
    };
    join(impl->thread, "lighting");
    if (left_behind) {
        // (that thread runs these two: without it they would copy the display and listen for good)
        impl->screen_sampler.Quit();
        impl->music_sampler.Quit();
    }
    join(impl->orgb_thread, "OpenRGB");
    // (one still at Windows' consent prompt is left behind too: the prompt can't be called off)
    join(impl->reconnect_thread, "screen reconnect");
    {
        std::lock_guard lock(impl->restart_mutex); // (not while a restart is being asked for)
        join(impl->restart_thread, "OpenRGB restart");
    }
    join(impl->close_thread, "close programs");
    // (a light that doesn't answer isn't waited for longer; WLED goes back to its own by itself)
    impl->smart->Stop();
    if (!impl->smart->Wait(smart_ms))
        hdrlog::Write("Smart lights: not all could be given back in %u ms", smart_ms);
    if (impl->drive_outputs)
        timing::Hold(false); // (nothing is paced any more)
    if (left_behind)
        (void)impl.release();
}

Look Engine::GetLook() const
{
    std::lock_guard lock(impl->mutex);
    return impl->global;
}

CustomColors Engine::GetCustomColors() const
{
    std::lock_guard lock(impl->mutex);
    return impl->custom_colors;
}

void Engine::SetCustomColor(int slot, std::optional<uint32_t> color)
{
    std::lock_guard lock(impl->mutex);
    if (slot < 0 || slot >= custom_color_count)
        return;
    if (color)
        *color &= 0xFFFFFF;
    if (impl->custom_colors[slot] == color)
        return;
    impl->custom_colors[slot] = color;
    impl->SaveCustomColors();
}

int Engine::GetColorPalette() const
{
    std::lock_guard lock(impl->mutex);
    return impl->color_palette;
}

void Engine::SetColorPalette(int palette)
{
    std::lock_guard lock(impl->mutex);
    palette = std::clamp(palette, 0, 64);
    if (impl->color_palette == palette)
        return;
    impl->color_palette = palette;
    if (impl->drive_outputs)
        reg::WriteDword(registry_path, "ColorPalette", DWORD(palette));
}

HeatRange Engine::GetHeatRange() const
{
    std::lock_guard lock(impl->mutex);
    return ValidHeatRange(impl->heat_range);
}

void Engine::SetHeatRange(HeatRange range)
{
    range = ValidHeatRange(range);
    {
        std::lock_guard lock(impl->mutex);
        if (ValidHeatRange(impl->heat_range) == range)
            return;
        impl->heat_range = range;
        impl->next_heat = 0;
        if (impl->drive_outputs) {
            reg::WriteDword(registry_path, "HeatCool", DWORD(range.cool));
            reg::WriteDword(registry_path, "HeatHot", DWORD(range.hot));
        }
    }
    impl->cond.notify_all();
}

HeatSource Engine::GetHeatSource() const
{
    std::lock_guard lock(impl->mutex);
    return impl->heat_source;
}

void Engine::SetHeatSource(HeatSource source)
{
    {
        std::lock_guard lock(impl->mutex);
        if (impl->heat_source == source)
            return;
        impl->heat_source = source;
        impl->next_heat = 0; // read the new source at once
        if (impl->drive_outputs)
            reg::WriteDword(registry_path, "HeatSource", DWORD(source));
    }
    impl->cond.notify_all();
}

void Engine::SetLook(const Look& look)
{
    bool notify = false;
    {
        std::lock_guard lock(impl->mutex);
        Look l = Sanitize(look);
        l.level_only = false;
        if (impl->global == l)
            return;
        Look prev = impl->global;
        impl->global = l;
        for (int g = 0; g < GroupCount; g++) {
            if (adoption::SyncAdoptedOnMainLook(prev, l, impl->group_look[g], impl->group_adopted[g])) {
                impl->group_looks_unsaved.insert(g);
                notify = true;
            }
        }
        impl->look_unsaved = true;
        impl->look_changed_at = GetTickCount64();
        impl->Changed(false);
    }
    impl->cond.notify_all();
    if (notify && impl->notify_wnd)
        PostMessageW(impl->notify_wnd, impl->notify_msg, 0, 0);
}

std::optional<Look> Engine::GetGroupLook(Group group) const
{
    if (int(group) < 0 || int(group) >= GroupCount)
        return std::nullopt;
    std::lock_guard lock(impl->mutex);
    if (!impl->group_look[int(group)])
        return std::nullopt;
    Look look = impl->GroupLookLocked(group);
    look.level_only |= impl->group_adopted[int(group)];
    return look;
}

void Engine::SetGroupLook(Group group, std::optional<Look> look)
{
    if (int(group) < 0 || int(group) >= GroupCount)
        return;
    {
        std::lock_guard lock(impl->mutex);
        if (look) {
            look = Sanitize(*look);
            look->level_only = false;
        }
        if (!adoption::ApplyUserGroupLook(impl->group_look[int(group)], impl->group_adopted[int(group)], look))
            return;
        impl->group_looks_unsaved.insert(int(group));
        impl->look_changed_at = GetTickCount64();
        impl->Changed(false);
    }
    impl->cond.notify_all();
}

Look Engine::EffectiveLook(Group group) const
{
    std::lock_guard lock(impl->mutex);
    return int(group) >= 0 && int(group) < GroupCount ? impl->GroupLookLocked(group) : impl->global;
}

void Engine::SetZoneLook(const std::string& zone_key, std::optional<Look> look)
{
    {
        std::lock_guard lock(impl->mutex);
        if (look) {
            Look& own = impl->zone_look[zone_key] = Sanitize(*look);
            own.level_only = false;
        } else {
            impl->zone_look.erase(zone_key);
        }
        impl->zone_looks_unsaved.insert(zone_key);
        impl->look_changed_at = GetTickCount64();
        impl->Changed(true);
    }
    impl->cond.notify_all();
}

void Engine::SetGroupLevel(Group group, int percent)
{
    if (int(group) < 0 || int(group) >= GroupCount)
        return;
    {
        std::lock_guard lock(impl->mutex);
        if (!adoption::SetLevel(impl->group_look[int(group)], impl->group_adopted[int(group)], impl->GroupLookLocked(group), percent))
            return;
        impl->group_looks_unsaved.insert(int(group));
        impl->look_changed_at = GetTickCount64();
        impl->Changed(false);
    }
    impl->cond.notify_all();
}

void Engine::SetZoneLevel(const std::string& zone_key, int percent)
{
    {
        std::lock_guard lock(impl->mutex);
        Look shown = impl->global;
        for (const auto* list : { &impl->orgb_devices, &impl->native_devices })
            for (const auto& d : *list)
                for (const auto& z : d.zones)
                    if (z.key == zone_key)
                        shown = impl->ZoneLookLocked(zone_key, z.group);
        auto it = impl->zone_look.find(zone_key);
        std::optional<Look> own = it != impl->zone_look.end() ? std::optional<Look>(it->second) : std::nullopt;
        bool adopted = false; // (the device's keys set a zone's level only where it has a look of its own)
        if (!adoption::SetLevel(own, adopted, shown, percent))
            return;
        impl->zone_look[zone_key] = *own;
        impl->zone_looks_unsaved.insert(zone_key);
        impl->look_changed_at = GetTickCount64();
        impl->Changed(true);
    }
    impl->cond.notify_all();
}

void Engine::MatchAll()
{
    {
        std::lock_guard lock(impl->mutex);
        auto& m = *impl;
        if (!m.drive_outputs)
            return;
        const ready_scenes::Looks now { m.global, m.group_look, m.zone_look, m.key_colors };
        ready_scenes::Looks to;
        to.main = m.global;
        to.keys = m.key_colors;
        if (now == to)
            return;
        // (not joined to a scene before it: Undo brings back exactly what was there)
        m.undo = ready_scenes::Taken(std::nullopt, now, m.group_adopted, T(L"Match all"), to, false,
                                     { m.master, m.device_on, m.zone_on, m.device_mode });
        ready_scenes::SetLooks(m, to, {});
        hdrlog::Write("Lighting: every group and zone shows the main look again");
        m.Changed(true);
    }
    impl->cond.notify_all();
}

bool Engine::MatchUndoable() const
{
    std::lock_guard lock(impl->mutex);
    const auto& m = *impl;
    return m.undo && !m.undo->switched && m.undo->scene == T(L"Match all") // lang: a button: all lights show the main color; max 14
        && m.undo->after == ready_scenes::Looks { m.global, m.group_look, m.zone_look, m.key_colors };
}

std::optional<KeyZone> Engine::GetKeyZone(const std::string& zone_key) const
{
    KeyZone out;
    ZoneView zone;
    Backend backend = Backend::OpenRGB;
    uint32_t usb = 0;
    Impl::Grid grid;
    std::shared_ptr<const lamparray::Layout> lamps;
    {
        std::lock_guard lock(impl->mutex);
        const DeviceView* device = nullptr;
        auto look_in = [&](const std::vector<DeviceView>& list) {
            for (const auto& d : list)
                for (const auto& z : d.zones)
                    if (!device && z.key == zone_key && HasKeyColors(d, z)) {
                        device = &d;
                        zone = z;
                    }
        };
        if (impl->preview) {
            look_in(impl->preview->devices);
        } else {
            look_in(impl->orgb_devices);
            look_in(impl->native_devices);
        }
        if (!device)
            return std::nullopt;
        backend = device->backend;
        usb = UsbIdIn(device->key);
        out.key = zone.whole.empty() ? zone.key : zone.whole;
        out.device = device->name;
        out.name = zone.name;
        for (const auto& d : impl->status.devices) // (told apart from others of the name, as they are listed)
            for (const auto& z : d.zones)
                if (z.key == zone.key)
                    out.device = d.name, out.name = z.name;
        out.keyboard = HasKeys(*device, zone);
        out.shown = impl->master && !impl->away && impl->OnLocked(device->key, zone.key)
            && impl->ZoneLookLocked(zone.key, zone.group).brightness > 0;
        if (auto c = impl->key_colors.find(out.key); c != impl->key_colors.end())
            out.colors = c->second;
        if (auto g = impl->orgb_grids.find(out.key); g != impl->orgb_grids.end())
            grid = g->second;
        if (auto l = impl->lamp_layouts.find(out.key); l != impl->lamp_layouts.end())
            lamps = l->second;
    }
    const unsigned leds = zone.whole.empty() ? zone.leds : zone.whole_leds;
    if (backend == Backend::OpenRGB) {
        std::vector<std::wstring> names;
        for (const auto& n : grid.names)
            names.push_back(Widen(n));
        HKL keyboard = GetKeyboardLayout(0);
        out.layout = keylayout::FromMatrix(grid.width, grid.height, grid.leds, leds, names, [keyboard](wchar_t c) -> unsigned {
            SHORT vk = VkKeyScanExW(wchar_t(towlower(c)), keyboard);
            return vk == -1 ? 0u : MapVirtualKeyExW(UINT(vk & 0xFF), MAPVK_VK_TO_VSC, keyboard);
        });
        out.layout = keylayout::Part(out.layout, zone.first, zone.leds);
    } else if (backend == Backend::LampArray && lamps) {
        std::vector<keylayout::Lamp> list;
        for (size_t i = 0; i < lamps->x.size(); i++)
            list.push_back({ lamps->x[i], lamps->y[i], lamps->binding[i] });
        out.layout = keylayout::FromLamps(out.keyboard, list);
    } else {
        unsigned rows = zone.rows > 0 && leds % zone.rows == 0 ? zone.rows : 1;
        bool razer_keyboard = backend == Backend::Razer && out.keyboard && usb >> 16 == 0x1532;
        out.layout = keylayout::FromRazer(razer_keyboard, uint16_t(usb & 0xFFFF), rows, leds / rows);
    }
    return out;
}

void Engine::SetKeyColors(const std::string& whole_key, keycolors::Colors colors)
{
    {
        std::lock_guard lock(impl->mutex);
        size_t some = size_t(std::count_if(colors.begin(), colors.end(), [](uint32_t c) { return c != keycolors::none; }));
        impl->StoreKeyColorsLocked(whole_key, std::move(colors));
        if (impl->key_preview && impl->key_preview->first == whole_key)
            impl->key_preview.reset();
        impl->ShowKeyColorsLocked();
        hdrlog::Write("Lighting: zone %s: %zu LEDs have a color of their own", LogHash(whole_key).c_str(), some);
        impl->Changed(true);
    }
    impl->cond.notify_all();
}

void Engine::PreviewKeyColors(const std::string& whole_key, std::optional<keycolors::Colors> colors)
{
    {
        std::lock_guard lock(impl->mutex);
        if (!colors) {
            if (!impl->key_preview || impl->key_preview->first != whole_key)
                return;
            impl->key_preview.reset();
        } else {
            keycolors::Trim(*colors);
            impl->key_preview = { whole_key, std::move(*colors) };
        }
        impl->ShowKeyColorsLocked();
        impl->Changed(false);
    }
    impl->cond.notify_all();
}

bool Engine::GetMaster() const
{
    return impl->master;
}

void Engine::SetAlert(std::optional<Group> group, uint32_t color)
{
    std::lock_guard lock(impl->mutex);
    if (impl->alert_group == group && (!group || impl->alert_color == color))
        return;
    impl->alert_group = group;
    impl->alert_color = color;
    impl->Changed(false);
    impl->cond.notify_all();
}

void Engine::SetMaster(bool on)
{
    {
        std::lock_guard lock(impl->mutex);
        if (impl->master == on || !impl->drive_outputs)
            return;
        impl->master = on;
        impl->lights_out = !on; // off by hand: what is switched on goes dark and is held dark
        if (!on && !impl->away)
            impl->dark_since = GetTickCount64();
        impl->SaveMaster();
        hdrlog::Write("Lighting: master switch %s", on ? "on" : "off (everything that is switched on goes dark)");
        if (on)
            impl->reconnect = true;
        impl->Changed(true);
    }
    impl->cond.notify_all();
}

void Engine::SetDeviceOn(const std::string& device_key, bool on)
{
    {
        std::lock_guard lock(impl->mutex);
        impl->device_on[device_key] = on;
        impl->SaveSwitch(true, device_key, on);
        if (on) {
            // A device whose zones are all off comes on whole
            bool any = false;
            std::vector<std::string> zones;
            for (const auto* list : { &impl->orgb_devices, &impl->native_devices })
                for (const auto& d : *list)
                    if (d.key == device_key)
                        for (const auto& z : d.zones) {
                            zones.push_back(z.key);
                            any |= impl->zone_on.count(z.key) && impl->zone_on.at(z.key);
                        }
            if (!any)
                for (const auto& z : zones) {
                    impl->zone_on[z] = true;
                    impl->SaveSwitch(false, z, true);
                }
            impl->MasterOnLocked();
        }
        impl->SaveZoneSwitches(device_key);
        hdrlog::Write("Lighting: device %s switched %s", LogHash(device_key).c_str(), on ? "on" : "off");
        impl->Changed(true);
    }
    impl->cond.notify_all();
}

void Engine::SetZoneOn(const std::string& zone_key, bool on)
{
    {
        std::lock_guard lock(impl->mutex);
        impl->zone_on[zone_key] = on;
        impl->SaveSwitch(false, zone_key, on);
        if (on) {
            // Its device comes on with it
            for (const auto* list : { &impl->orgb_devices, &impl->native_devices })
                for (const auto& d : *list)
                    for (const auto& z : d.zones)
                        if (z.key == zone_key && !(impl->device_on.count(d.key) && impl->device_on.at(d.key))) {
                            impl->device_on[d.key] = true;
                            impl->SaveSwitch(true, d.key, true);
                            impl->SaveZoneSwitches(d); // the other zones stay as they are (off)
                        }
            impl->MasterOnLocked();
        }
        impl->Changed(true);
    }
    impl->cond.notify_all();
}

void Engine::SetGroupOn(Group group, bool on)
{
    {
        std::lock_guard lock(impl->mutex);
        bool spare = on && SparesUntested(group, impl->orgb_devices, impl->native_devices);
        for (const auto* list : { &impl->orgb_devices, &impl->native_devices }) {
            for (const auto& d : *list) {
                if (!d.supported || (spare && d.untested))
                    continue;
                // A device that shows no zones yet (a wireless receiver lists what is paired with
                // it only once it is on) goes by the group its row is in
                bool in_group = d.zones.empty() && d.group == group, others_on = false;
                for (const auto& z : d.zones) {
                    if (z.group == group) {
                        in_group = true;
                        impl->zone_on[z.key] = on;
                        impl->SaveSwitch(false, z.key, on);
                    } else if (impl->zone_on.count(z.key) && impl->zone_on.at(z.key)) {
                        others_on = true;
                    }
                }
                if (in_group && (on || !others_on)) {
                    impl->device_on[d.key] = on;
                    impl->SaveSwitch(true, d.key, on);
                    impl->SaveZoneSwitches(d);
                }
            }
        }
        if (on)
            impl->MasterOnLocked();
        hdrlog::Write("Lighting: group %ls switched %s", GroupName(group), on ? "on" : "off");
        impl->Changed(true);
    }
    impl->cond.notify_all();
}

void Engine::SetDeviceMode(const std::string& device_key, int mode)
{
    {
        std::lock_guard lock(impl->mutex);
        for (auto& d : impl->orgb_devices) {
            if (d.key != device_key || mode < 0 || size_t(mode) >= d.modes.size())
                continue;
            d.mode = mode;
            impl->device_mode[device_key] = d.modes[mode];
            if (impl->persist)
                reg::WriteString(SubPath(key_device_modes), device_key, d.modes[mode]);
        }
        impl->Changed(false);
    }
    impl->cond.notify_all();
}

int Engine::GetScreenBacklight() const
{
    std::lock_guard lock(impl->mutex);
    return impl->screen_backlight;
}

void Engine::SetScreenBacklight(int percent)
{
    {
        std::lock_guard lock(impl->mutex);
        percent = std::clamp(percent, 0, 100);
        if (impl->screen_backlight == percent)
            return;
        impl->screen_backlight = percent;
        if (impl->persist)
            reg::WriteDword(registry_path, "ScreenBacklight", DWORD(percent));
        impl->dirty = true;
    }
    impl->cond.notify_all();
}

bool Engine::GetRazerViaOpenRGB() const
{
    return razer_via_openrgb;
}

void Engine::SetRazerViaOpenRGB(bool on)
{
    {
        std::lock_guard lock(impl->mutex);
        if (razer_via_openrgb != on) {
            impl->razer_carry.reset();
            for (const auto& d : impl->native_devices)
                if (d.backend == Backend::Razer || d.backend == Backend::RazerSdk)
                    for (const auto& z : d.zones)
                        if (impl->OnLocked(d.key, z.key))
                            impl->razer_carry = on;
        }
        razer_via_openrgb = on;
        if (impl->persist)
            reg::WriteDword(registry_path, "RazerViaOpenRGB", on ? 1 : 0);
        impl->Changed(true);
    }
    impl->cond.notify_all();
}

screen::Settings Engine::GetScreen() const
{
    std::lock_guard lock(impl->mutex);
    return impl->screen_settings;
}

void Engine::SetScreen(const screen::Settings& settings)
{
    {
        std::lock_guard lock(impl->mutex);
        impl->screen_settings = settings;
        impl->screen_known = true;
        impl->dirty = true;
        if (impl->persist) {
            HKEY key;
            if (RegCreateKeyExW(settings::UserHive(), registry_path, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr)
                == ERROR_SUCCESS) {
                DWORD mode = DWORD(settings.mode), rotation = DWORD(settings.rotation);
                RegSetValueExW(key, L"ScreenMode", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&mode), sizeof(mode));
                RegSetValueExW(key, L"ScreenRotation", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&rotation), sizeof(rotation));
                RegSetValueExW(key, L"ScreenPicture", 0, REG_SZ, reinterpret_cast<const BYTE*>(settings.picture.c_str()),
                               DWORD((settings.picture.size() + 1) * sizeof(wchar_t)));
                RegSetValueExW(key, L"ScreenBackground", 0, REG_SZ, reinterpret_cast<const BYTE*>(settings.background.c_str()),
                               DWORD((settings.background.size() + 1) * sizeof(wchar_t)));
                double crop[4] = { settings.background_crop.x, settings.background_crop.y, settings.background_crop.w,
                                   settings.background_crop.h };
                RegSetValueExW(key, L"ScreenBackgroundCrop", 0, REG_BINARY, reinterpret_cast<const BYTE*>(crop), sizeof(crop));
                std::wstring tiles = settings.stats.EncodeTiles();
                RegSetValueExW(key, L"StatsTiles", 0, REG_SZ, reinterpret_cast<const BYTE*>(tiles.c_str()),
                               DWORD((tiles.size() + 1) * sizeof(wchar_t)));
                DWORD fahrenheit = settings.stats.fahrenheit ? 1 : 0, clock = DWORD(settings.stats.clock);
                RegSetValueExW(key, L"StatsFahrenheit", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&fahrenheit), sizeof(fahrenheit));
                RegSetValueExW(key, L"StatsClock", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&clock), sizeof(clock));
                if (settings.stats.accent) {
                    DWORD accent = *settings.stats.accent & 0xFFFFFF;
                    RegSetValueExW(key, L"StatsAccent", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&accent), sizeof(accent));
                } else {
                    RegDeleteValueW(key, L"StatsAccent");
                }
                RegCloseKey(key);
            }
        }
    }
    impl->cond.notify_all();
}

Status Engine::GetStatus() const
{
    bool old = false;
    std::unique_lock lock(impl->mutex);
    // (while no window shows it is looked at less often: brought up to date now, and told if it
    // turns out to have changed)
    impl->status_asked = GetTickCount64();
    if (!impl->preview && impl->status_asked - impl->status_at > 1500)
        old = impl->status_wanted = true;
    Status status = impl->preview ? *impl->preview : impl->status;
    /* The looks as they are this moment: the status is up to a second old, and one from before a
     * change (or one that a change and its undo left the same, which nobody is told of) would show
     * colors the lights don't have */
    if (!impl->preview)
        for (auto& d : status.devices)
            for (auto& z : d.zones)
                z.look = impl->zone_look.count(z.key) ? std::optional<Look>(impl->ZoneLookLocked(z.key, z.group)) : std::nullopt;
    lock.unlock();
    if (old)
        impl->cond.notify_all();
    return status;
}

void Engine::SetPreviewStatus(const Status& status)
{
    std::lock_guard lock(impl->mutex);
    if (!impl->drive_outputs) {
        impl->preview = status;
        // A made-up PC shows the colors of a first start, not this user's own (in memory only)
        impl->global = Look {};
        impl->group_look.fill(std::nullopt);
        impl->group_adopted.fill(false);
        impl->zone_look.clear();
        impl->key_colors.clear();
        impl->ShowKeyColorsLocked();
        impl->custom_colors.fill(std::nullopt);
        impl->color_palette = 0;
        impl->master = status.master; // (what GetMaster answers: the switches read that)
    }
}

void Engine::ResizeZone(const std::string& zone_key, unsigned leds)
{
    {
        std::lock_guard lock(impl->mutex);
        if (leds == 0 || leds > 4096)
            return;
        impl->led_counts[zone_key] = leds;
        if (impl->persist)
            reg::WriteDword(SubPath(key_led_counts), zone_key, leds);
        impl->resize = true;
        impl->resize_at = GetTickCount64() + 400;
        impl->dirty = impl->dirty_orgb = true;
    }
    impl->cond.notify_all();
}

std::vector<SplitPart> Engine::GetZoneSplit(const std::string& zone_key) const
{
    std::lock_guard lock(impl->mutex);
    auto it = impl->zone_split.find(zone_key);
    return it != impl->zone_split.end() ? it->second : std::vector<SplitPart>();
}

void Engine::SetZoneSplit(const std::string& zone_key, std::vector<SplitPart> parts)
{
    {
        std::lock_guard lock(impl->mutex);
        if (parts.size() > max_split_parts)
            parts.resize(max_split_parts);
        for (auto& p : parts) {
            p.name = CleanPartName(p.name);
            p.leds = std::clamp(p.leds, 1u, 4096u);
            if (int(p.group) < 0 || int(p.group) >= GroupCount)
                p.group = Group::FansStrips;
        }
        auto old = impl->zone_split.find(zone_key);
        bool was_split = old != impl->zone_split.end();
        if (was_split ? old->second == parts : parts.empty())
            return;

        // The switch and color the rows had: a zone's parts start as the zone was, a zone made
        // whole again is on if one of its parts was, and a part that stays keeps its own
        auto is_on = [&](const std::string& key) {
            auto it = impl->zone_on.find(key);
            return it != impl->zone_on.end() && it->second;
        };
        bool any_on = is_on(zone_key);
        std::optional<Look> whole_look;
        if (auto it = impl->zone_look.find(zone_key); it != impl->zone_look.end())
            whole_look = it->second;
        if (was_split) {
            /* Only the parts listed as rows count: parts past the zone's end, and a Rest that
             * nothing is left over for, keep a switch nobody sees (counted only when the zone
             * isn't listed now) */
            size_t rows = impl->SplitRows(zone_key, old->second);
            any_on = false;
            for (size_t n = 1; n <= (rows ? rows : max_split_parts + 1); n++)
                any_on |= is_on(PartKey(zone_key, n));
        }
        size_t keep = parts.empty() ? 0 : parts.size() + 1; // (+1: the part made of what is left over)
        for (size_t n = 1; n <= max_split_parts + 1; n++) {
            std::string key = PartKey(zone_key, n);
            if (n <= keep) {
                if (!impl->zone_on.count(key)) {
                    impl->zone_on[key] = any_on;
                    impl->SaveSwitch(false, key, any_on);
                    if (!was_split && whole_look) {
                        impl->zone_look[key] = *whole_look;
                        impl->SaveZoneLook(key);
                    }
                }
                continue;
            }
            impl->zone_on.erase(key);
            if (impl->saved_zone_switches.erase(key) && impl->persist)
                reg::Delete(SubPath(key_zone_switches), key);
            if (impl->zone_look.erase(key))
                impl->SaveZoneLook(key);
        }
        if (parts.empty()) {
            impl->zone_on[zone_key] = any_on;
            impl->SaveSwitch(false, zone_key, any_on);
            impl->zone_split.erase(zone_key);
            if (impl->persist)
                reg::Delete(SubPath(key_zone_splits), zone_key);
        } else {
            if (impl->persist)
                reg::WriteString(SubPath(key_zone_splits), zone_key, EncodeSplit(parts));
            impl->zone_split[zone_key] = parts;
        }
        if (parts.empty())
            hdrlog::Write("Lighting: zone %s is whole again", LogHash(zone_key).c_str());
        else
            hdrlog::Write("Lighting: zone %s split into %zu parts", LogHash(zone_key).c_str(), parts.size());
        // The rows, at once (the device list is otherwise only made when OpenRGB's changes)
        for (auto& d : impl->orgb_devices) {
            auto whole = impl->orgb_whole.find(d.key);
            if (whole == impl->orgb_whole.end())
                continue;
            if (std::any_of(whole->second.begin(), whole->second.end(), [&](const ZoneView& z) { return z.key == zone_key; })) {
                d.zones = impl->SplitZonesLocked(whole->second);
                impl->Resolve(d);
            }
        }
        impl->Changed(true);
    }
    impl->cond.notify_all();
}

void Engine::Identify(const std::string& key)
{
    {
        std::lock_guard lock(impl->mutex);
        impl->identify[key] = GetTickCount64() + 10000;
        impl->HoldTimer(); // (the flash shows while nobody is looking too)
        impl->dirty = impl->dirty_orgb = true;
    }
    impl->cond.notify_all();
}

bool Engine::Impl::RestartOpenRGB()
{
    if (OpenRGBServiceExists()) {
        /* Restart the background service. It sometimes hangs (stops answering and ignores
         * stop requests), so its own process, with the ones it started, is force-closed if it
         * still runs; an OpenRGB window the user opened is not touched. Needs admin rights:
         * Windows asks. Every program by its full path in System32, run from there. */
        wchar_t sys[MAX_PATH] = {};
        UINT n = GetSystemDirectoryW(sys, MAX_PATH);
        if (!n || n >= MAX_PATH)
            return false;
        std::wstring dir = sys, cmd = dir + L"\\cmd.exe";
        std::wstring params = vendor_programs::RestartCommand(dir, L"OpenRGB");
        if (params.empty())
            return false;
        std::lock_guard start_lock(restart_mutex);
        if (restarting_service) {
            hdrlog::Write("OpenRGB: a restart of its service is already waiting for Windows' prompt");
            return false;
        }
        // (the one before has ended: restarting_service was false)
        if (restart_thread.joinable())
            restart_thread.join();
        restarting_service = true;
        Impl* p = this;
        restart_thread = std::thread([p, cmd, params, dir]() {
            SetThreadDescription(GetCurrentThread(), L"Lightswitch OpenRGB restart");
            bool quitting = false;
            {
                std::lock_guard lock(p->mutex);
                quitting = p->quit;
            }
            bool ok = !quitting && shell_run::RunElevated(cmd, params, dir, false, true);
            if (!quitting)
                hdrlog::Write("OpenRGB: restart requested (%s)", ok ? "started" : "cancelled");
            if (ok) {
                std::lock_guard lock(p->mutex);
                p->openrgb_restarting = true;
                p->restart_started = GetTickCount64();
                p->restart_count_since = 0;
                p->restart_expected = std::max(p->orgb_count.load(), p->orgb_count_peak);
                p->restart_saw_down = false;
                p->reconnect = true;
            }
            p->cond.notify_all();
            p->restarting_service = false;
        });
        return true;
    }
    // The copy Lightswitch started: stopped and started again. A copy the user started is left.
    if (OurOpenRGBRunning())
        StopOurOpenRGB();
    else if (ProcessRunning(L"OpenRGB.exe")) {
        hdrlog::Write("OpenRGB: a copy the user started is running; reconnecting to it");
        std::lock_guard lock(mutex);
        reconnect = true;
        cond.notify_all();
        return true;
    }
    bool ok = LaunchOpenRGB();
    {
        std::lock_guard lock(mutex);
        reconnect = true;
        if (ok) {
            openrgb_restarting = true;
            restart_started = GetTickCount64();
            restart_count_since = 0;
            restart_expected = std::max(orgb_count.load(), orgb_count_peak);
            restart_saw_down = true; // (Lightswitch's own copy was stopped just now)
        }
    }
    cond.notify_all();
    return ok;
}

void Engine::EnableOutputs()
{
    SetMaster(true);
}

bool Engine::OutputsEnabled() const
{
    return impl->drive_outputs && impl->master;
}

bool Engine::StartOpenRGB()
{
    return impl->RestartOpenRGB();
}

bool Engine::InstallOpenRGB()
{
    Impl::ExpectOpenRGB(30 * 60 * 1000); // (its download and its questions take a while)
    /* winget, by its full path (the App Installer's alias in the user's WindowsApps folder), as
     * the signed-in user without this program's rights: winget asks for its own elevation, and
     * the user sees its console and answers its questions. No shell in between. */
    std::wstring winget;
    PWSTR local = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) && local) {
        winget = std::wstring(local) + L"\\Microsoft\\WindowsApps\\winget.exe";
        CoTaskMemFree(local);
    }
    const std::wstring args = L"install --id OpenRGB.OpenRGB -e --source winget";
    Impl::openrgb_install_failed = false;
    bool started = false;
    if (!winget.empty() && GetFileAttributesW(winget.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::wstring cmd = L"\"" + winget + L"\" " + args;
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi = {};
        started = CreateProcessW(winget.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE, nullptr, nullptr, &si, &pi)
            != FALSE;
        if (started) {
            CloseHandle(pi.hThread);
            // (waits as long as winget's window is open; ends with this process at the latest)
            std::thread([process = pi.hProcess] {
                DWORD code = 1;
                WaitForSingleObject(process, INFINITE);
                GetExitCodeProcess(process, &code);
                CloseHandle(process);
                hdrlog::Write("OpenRGB: winget ended with code 0x%08lX", code);
                Impl::openrgb_install_failed = code != 0;
            }).detach();
        }
    }
    hdrlog::Write("OpenRGB: %s", started ? "winget install started" : "winget not available; opening openrgb.org");
    if (!started)
        started = shell_run::OpenAsUser(L"https://openrgb.org");
    return started;
}

void Engine::OpenDynamicLightingSettings()
{
    shell_run::OpenAsUser(L"ms-settings:personalization-lighting");
}

void Engine::DevicesChanged()
{
    {
        std::lock_guard lock(impl->mutex);
        impl->devices_changed = true;
        impl->dirty = true;
        impl->last_device_change = GetTickCount64();
    }
    impl->cond.notify_all();
}

void Engine::SetAway(bool away)
{
    {
        std::lock_guard lock(impl->mutex);
        if (impl->away == away || impl->leaving)
            return;
        impl->away = away;
        // (Synapse puts the Razer devices on an effect of its own when the PC is locked; coming back: SomebodyBack)
        if (away)
            impl->razer_reassert = true;
        // (only a change from lit to dark has anything to settle; with the master off it was dark)
        if (away && impl->master)
            impl->dark_since = GetTickCount64();
        hdrlog::Write("Lighting: %s", away ? "nobody is looking (locked, asleep, displays off, no display on, or the session ending): dark for now"
                                            : "somebody is back: the lights as they were");
        impl->HoldTimer(); // (taken again before the threads are woken below)
        impl->Changed(false);
    }
    impl->cond.notify_all();
}

void Engine::SetPcGone(bool gone)
{
    {
        std::lock_guard lock(impl->mutex);
        if (impl->pc_gone == gone || impl->leaving)
            return;
        impl->pc_gone = gone;
        impl->smart_rested = false;
        impl->Changed(false);
    }
    impl->cond.notify_all();
}

void Engine::WaitForSmartLights(DWORD ms)
{
    // (let go for another session: nothing is lit, and no thread would ever say so)
    if (!impl->drive_outputs || !impl->thread.joinable() || impl->smart->Lights().empty())
        return;
    for (uint64_t until = GetTickCount64() + ms; GetTickCount64() < until; Sleep(20))
        if (impl->smart_rested == impl->pc_gone && impl->smart->Settled())
            return;
}

std::shared_ptr<net::Manager> Engine::SmartLights() const
{
    return impl->smart;
}

void Engine::ForgetSmartLight(const std::string& key)
{
    impl->smart->Forget(key);
    {
        std::lock_guard lock(impl->mutex);
        std::erase_if(impl->native_devices, [&](const DeviceView& d) { return d.key == key; });
        impl->MoveStoredKey(key, {});
        impl->Changed(true);
    }
    impl->cond.notify_all();
}

std::string Engine::EndSession(DWORD ms)
{
    uint64_t start = GetTickCount64();
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    std::unique_lock lock(impl->mutex);
    if (!impl->thread.joinable())
        return "nothing was driven, as somebody else uses the PC";
    if (!impl->away && impl->master)
        impl->dark_since = start;
    impl->away = true;
    impl->leaving = impl->pc_gone = true;
    impl->SaveLooksLocked(); // (the process ends soon after)
    // (the threads stop waiting a little sooner, so that their word arrives in time)
    impl->leave_until = start + (ms > 300 ? ms - 150 : ms);
    impl->Changed(false);
    impl->cond.notify_all();
    impl->cond.wait_until(lock, deadline, [this] { return impl->left_native && impl->left_orgb; });

    // What was driven, so what has gone dark (the lists as the threads made them last)
    int orgb = 0, orgb_modes = 0, razer = 0, lamps = 0, alienware = 0, smart_dark = 0, smart_back = 0;
    bool sdk = false, wireless = false, ring = false, lcd = false;
    auto driven = [&](const DeviceView& d) {
        return d.supported && std::any_of(d.zones.begin(), d.zones.end(), [&](const ZoneView& z) { return impl->DrivenLocked(d.key, z.key); });
    };
    for (const auto& d : impl->orgb_devices)
        if (driven(d))
            (d.direct ? orgb : orgb_modes)++;
    bool dl_on = impl->dynamic_lighting == environment::DynamicLighting::On;
    for (const auto& d : impl->native_devices) {
        if (!driven(d))
            continue;
        switch (d.backend) {
        case Backend::Razer:
            razer++;
            break;
        case Backend::RazerSdk:
            sdk = true;
            break;
        case Backend::LampArray:
            lamps += dl_on ? 0 : 1; // (with Dynamic Lighting on, Windows has them)
            break;
        case Backend::Alienware:
            alienware++;
            break;
        case Backend::Network:
            for (const auto& v : impl->smart->Lights())
                if (v.light.Key() == d.key)
                    (v.light.dark_with_pc ? smart_dark : smart_back)++;
            break;
        case Backend::LianLi:
            if (d.key == "lianli|dongle" || d.key == "lianli|fans") {
                wireless = true;
                break;
            }
            for (const auto& z : d.zones)
                (z.backlight ? lcd : ring) |= impl->DrivenLocked(d.key, z.key);
            break;
        default:
            break;
        }
    }
    std::string dark, back;
    auto add = [](std::string& list, const std::string& item) { list += (list.empty() ? "" : ", ") + item; };
    auto count = [](int n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); };
    if (orgb)
        add(dark, "OpenRGB " + count(orgb, "controller", "controllers"));
    if (orgb_modes) // (a built-in mode goes dark only where it has a brightness to set to 0)
        add(dark, "OpenRGB " + count(orgb_modes, "controller in its", "controllers in their") + " own mode at brightness 0");
    if (lamps)
        add(dark, "LampArray " + count(lamps, "device", "devices"));
    if (alienware)
        add(dark, "Alienware " + count(alienware, "monitor", "monitors"));
    if (wireless)
        add(dark, impl->wireless_left_dark ? "Lian Li wireless" : "Lian Li wireless (not confirmed)");
    if (ring)
        add(dark, "Lian Li ring");
    if (lcd)
        add(dark, impl->lcd_left_dark ? "LCD backlight 0" : "LCD backlight 0 asked for (not confirmed)");
    // Synapse takes its devices back once the Chroma SDK session ends with this process (the
    // devices driven over USB keep the black until Synapse paints them again)
    if (razer || sdk)
        add(back, "Razer goes back to Synapse when this program has ended");
    if (smart_dark)
        add(dark, count(smart_dark, "smart light", "smart lights") + (impl->smart->Settled() ? "" : " (not confirmed)"));
    if (smart_back)
        add(back, count(smart_back, "smart light", "smart lights") + " given back");
    std::string text = dark.empty() && back.empty() ? "lights out, nothing was lit by Lightswitch"
                                                    : "lights out (" + (dark.empty() ? "nothing else lit" : dark) + (back.empty() ? "" : "; " + back) + ")";
    if (!impl->left_native || !impl->left_orgb) {
        char late[160];
        snprintf(late, sizeof(late), "; stopped waiting after %.1f s for %s", ms / 1000.0,
                 !impl->left_native && !impl->left_orgb ? "the OpenRGB thread and the other devices' thread"
                     : !impl->left_orgb                 ? "the OpenRGB thread"
                                                        : "the other devices' thread");
        text += late;
    }
    return text;
}

bool Engine::ReconnectScreen()
{
    if (impl->reconnecting.exchange(true)) {
        hdrlog::Write("Screen: a restart of the Universal Screen's USB hub is already under way");
        return false;
    }
    // (the one before has ended: reconnecting was false)
    if (impl->reconnect_thread.joinable())
        impl->reconnect_thread.join();
    std::wstring hub;
    {
        std::lock_guard lock(impl->mutex);
        hub = impl->screen_hub;
    }
    // The id goes on a command line: only what a USB device instance id is made of
    bool plain = !hub.empty() && hub.size() < 200;
    for (wchar_t c : hub)
        plain = plain && (iswalnum(c) || c == L'\\' || c == L'&' || c == L'_' || c == L'.' || c == L'-' || c == L'#');
    wchar_t sys[MAX_PATH] = {};
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (!plain || !n || n >= MAX_PATH) {
        hdrlog::Write("Screen: no hub of a Universal Screen to restart");
        impl->reconnecting = false;
        return false;
    }
    /* Let go of the ring and the LCD first, and give their threads a moment to close them. They
     * stay let go until the restart has started (or was refused), however long Windows' prompt
     * takes: the thread below sets when they are opened again. */
    {
        std::lock_guard lock(impl->mutex);
        impl->screen_reconnect_until = UINT64_MAX;
        impl->dirty = true;
    }
    impl->cond.notify_all();
    Impl* p = impl.get();
    impl->reconnect_thread = std::thread([p, hub, dir = std::wstring(sys)]() {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch screen reconnect");
        bool quitting = false;
        {
            std::unique_lock lock(p->mutex);
            quitting = p->cond.wait_for(lock, std::chrono::milliseconds(1200), [p] { return p->quit; });
        }
        bool ok = false;
        if (!quitting) {
            /* Windows' own device tool, by its full path, restarts the hub: its ports go down and
             * come up, and what is on them is found again. Needs administrator rights: Windows asks. */
            ok = shell_run::RunElevated(dir + L"\\pnputil.exe", L"/restart-device \"" + hub + L"\"", dir, false, true);
            hdrlog::Write("Screen: restart of the Universal Screen's USB hub %s", ok ? "started" : "not started (cancelled?)");
        }
        {
            std::lock_guard lock(p->mutex);
            // (a moment for the hub to stop and start before the ring and the LCD are opened again)
            uint64_t now = GetTickCount64();
            p->screen_back_until = ok ? now + 30000 : 0;
            p->screen_reconnect_until = ok ? now + 6000 : 0;
            p->dirty = true;
        }
        p->cond.notify_all();
        p->reconnecting = false;
    });
    return true;
}

void Engine::SomebodyBack()
{
    {
        std::lock_guard lock(impl->mutex);
        if (impl->leaving)
            return;
        impl->razer_reassert = true;
    }
    impl->cond.notify_all();
}

void Engine::Resumed()
{
    impl->smart->Retry();
    {
        std::lock_guard lock(impl->mutex);
        impl->devices_changed = true;
        impl->dirty = true;
        impl->lianli_reconnect = true;
        impl->rescan_due = GetTickCount64() + 15000;
        impl->rescan_why = "back from sleep";
    }
    impl->cond.notify_all();
}

void Engine::RescanDevices()
{
    Impl::ExpectOpenRGB(60000);
    impl->smart->Retry();
    {
        std::lock_guard lock(impl->mutex);
        impl->devices_changed = true;
        impl->dirty = true;
        impl->lianli_reconnect = true;
        impl->reconnect = true;
        impl->conflicts_wanted = true;
        impl->rescan_due = GetTickCount64() + 3000;
        impl->rescan_why = "Rescan";
    }
    impl->cond.notify_all();
}

bool Engine::ClosePrograms(close_programs::Plan plan)
{
    if (plan.items.empty()) {
        {
            std::lock_guard lock(impl->mutex);
            impl->close_result = T(L"Nothing was left to close.");
            impl->close_result_at = GetTickCount64();
        }
        RescanDevices();
        return true;
    }
    if (impl->closing.exchange(true))
        return false;
    // (the one before has ended: closing was false)
    if (impl->close_thread.joinable())
        impl->close_thread.join();
    {
        std::lock_guard lock(impl->mutex);
        impl->close_result.clear();
        impl->close_result_at = 0;
        impl->dirty = true;
    }
    impl->cond.notify_all();
    hdrlog::Write("Close: closing %ls (%zu windows and services)", plan.Programs(true).c_str(), plan.items.size());
    Impl* p = impl.get();
    impl->close_thread = std::thread([p, plan = std::move(plan)]() {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch close programs");
        auto wait = [p](unsigned ms) {
            std::unique_lock lock(p->mutex);
            return !p->cond.wait_for(lock, std::chrono::milliseconds(ms), [p] { return p->quit; });
        };
        std::wstring result = close_programs::Run(plan, wait); // (logs it)
        {
            std::lock_guard lock(p->mutex);
            p->close_result = result;
            p->close_result_at = GetTickCount64();
            // Every device looked for again, now that they may be free (as Rescan does)
            p->devices_changed = true;
            p->dirty = true;
            p->lianli_reconnect = true;
            p->reconnect = true;
            p->conflicts_wanted = true;
            p->rescan_due = GetTickCount64() + 3000;
            p->rescan_why = "programs closed";
        }
        p->closing = false;
        p->cond.notify_all();
    });
    return true;
}

void Engine::Reconnect()
{
    {
        std::lock_guard lock(impl->mutex);
        impl->reconnect = true;
    }
    impl->cond.notify_all();
}

//---------------------------------------------------------------------------
// Presets: the lighting as it is now (master switch, main and group looks, zones' own looks,
// every device and zone switch, built-in modes), saved under a name. One REG_SZ value per
// preset under Lighting\Presets; the value's name is the preset's name. Applying one sets
// exactly what it holds: a device or zone it doesn't name is switched off, so nothing is
// written to a device that isn't on in the preset.

static const wchar_t key_presets[] = L"Presets";

namespace preset_text {

static std::wstring Escape(const std::wstring& s)
{
    std::wstring o;
    for (wchar_t c : s) {
        if (c == L'\\')
            o += L"\\\\";
        else if (c == L'\t')
            o += L"\\t";
        else if (c == L'\n')
            o += L"\\n";
        else if (c == L'\r')
            o += L"\\r";
        else
            o += c;
    }
    return o;
}

static std::wstring Unescape(const std::wstring& s)
{
    std::wstring o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != L'\\' || i + 1 == s.size()) {
            o += s[i];
            continue;
        }
        wchar_t n = s[++i];
        o += n == L't' ? L'\t' : n == L'n' ? L'\n' : n == L'r' ? L'\r' : n;
    }
    return o;
}

static std::wstring LookText(const Look& l)
{
    wchar_t b[64];
    swprintf(b, 64, L"%d\t%06X\t%d\t%d\t%06X", l.brightness, unsigned(l.color & 0xFFFFFF), int(l.effect), l.speed,
             unsigned((l.color2 & 0xFFFFFF) | (l.level_only ? kLevelOnly : 0)));
    return b;
}

static bool ParseLook(const std::vector<std::wstring>& f, size_t at, Look& out)
{
    if (f.size() < at + 4)
        return false;
    Look l;
    l.brightness = _wtoi(f[at].c_str());
    l.color = uint32_t(wcstoul(f[at + 1].c_str(), nullptr, 16));
    l.effect = Effect(_wtoi(f[at + 2].c_str()));
    l.speed = _wtoi(f[at + 3].c_str());
    if (f.size() > at + 4) // (a scene saved before there was a second color has four fields)
        l.color2 = uint32_t(wcstoul(f[at + 4].c_str(), nullptr, 16));
    l.level_only = (l.color2 & kLevelOnly) != 0;
    out = Sanitize(l);
    return true;
}

static std::vector<std::wstring> Split(const std::wstring& line)
{
    std::vector<std::wstring> f;
    size_t pos = 0;
    while (true) {
        size_t tab = line.find(L'\t', pos);
        f.push_back(Unescape(line.substr(pos, tab == std::wstring::npos ? std::wstring::npos : tab - pos)));
        if (tab == std::wstring::npos)
            break;
        pos = tab + 1;
    }
    return f;
}

} // namespace preset_text

/// What a preset holds
struct PresetData
{
    bool master = false;
    Look global;
    std::array<std::optional<Look>, GroupCount> groups;
    std::array<bool, GroupCount> adopted {}; ///< whose look came from a device's own brightness keys (earlier versions skip the line)
    std::map<std::string, Look> zone_look;
    std::map<std::string, bool> device_on, zone_on;
    std::map<std::string, std::wstring> device_mode;
    keycolors::InScene key_colors;
    /* Applied, it sets the looks and leaves the switches alone. The switches are written all the
     * same, as they were when it was saved: 0.11.1 and earlier skip this line and apply the scene
     * whole, and would switch off every device it didn't name. */
    bool looks_only = false;

    std::wstring Encode() const
    {
        using namespace preset_text;
        std::wstring t = L"lightswitch-preset\t1\n";
        t += L"master\t" + std::wstring(master ? L"1" : L"0") + L"\n";
        t += L"look\t" + LookText(global) + L"\n";
        if (looks_only)
            t += L"looksonly\t1\n";
        for (int g = 0; g < GroupCount; g++)
            if (groups[g])
                t += L"group\t" + std::wstring(GroupId(Group(g))) + L"\t" + LookText(*groups[g]) + L"\n";
        for (int g = 0; g < GroupCount; g++)
            if (groups[g] && adopted[g])
                t += L"adopted\t" + std::wstring(GroupId(Group(g))) + L"\n";
        for (const auto& [k, l] : zone_look)
            t += L"zonelook\t" + Escape(Widen(k)) + L"\t" + LookText(l) + L"\n";
        for (const auto& [k, on] : device_on)
            t += L"device\t" + Escape(Widen(k)) + (on ? L"\t1\n" : L"\t0\n");
        for (const auto& [k, on] : zone_on)
            t += L"zone\t" + Escape(Widen(k)) + (on ? L"\t1\n" : L"\t0\n");
        for (const auto& [k, m] : device_mode)
            t += L"mode\t" + Escape(Widen(k)) + L"\t" + Escape(m) + L"\n";
        t += key_colors.Lines([](const std::string& k) { return Escape(Widen(k)); });
        return t;
    }

    bool Decode(const std::wstring& text)
    {
        using namespace preset_text;
        *this = PresetData();
        size_t pos = 0;
        bool header = false;
        while (pos < text.size()) {
            size_t end = text.find(L'\n', pos);
            std::wstring line = text.substr(pos, end == std::wstring::npos ? std::wstring::npos : end - pos);
            pos = end == std::wstring::npos ? text.size() : end + 1;
            auto f = Split(line);
            if (f.empty())
                continue;
            if (!header) {
                if (f[0] != L"lightswitch-preset")
                    return false;
                header = true;
                continue;
            }
            Look l;
            if (f[0] == L"master" && f.size() >= 2)
                master = f[1] == L"1";
            else if (f[0] == L"look")
                ParseLook(f, 1, global), global.level_only = false;
            else if (f[0] == L"looksonly" && f.size() >= 2)
                looks_only = f[1] == L"1";
            else if (f[0] == L"group" && f.size() >= 2 && ParseLook(f, 2, l)) {
                for (int g = 0; g < GroupCount; g++)
                    if (f[1] == GroupId(Group(g)))
                        groups[g] = l;
            } else if (f[0] == L"adopted" && f.size() >= 2) {
                for (int g = 0; g < GroupCount; g++)
                    if (f[1] == GroupId(Group(g)))
                        adopted[g] = true;
            } else if (f[0] == L"zonelook" && f.size() >= 2 && ParseLook(f, 2, l))
                zone_look[Narrow(f[1])] = l;
            else if (f[0] == L"device" && f.size() >= 3)
                device_on[Narrow(f[1])] = f[2] == L"1";
            else if (f[0] == L"zone" && f.size() >= 3)
                zone_on[Narrow(f[1])] = f[2] == L"1";
            else if (f[0] == L"mode" && f.size() >= 3)
                device_mode[Narrow(f[1])] = f[2];
            else
                key_colors.Read(f, Narrow);
        }
        return header;
    }
};

/* A device's key, with its zones' switches and looks, renamed in every stored preset (see
 * CarryOverSwitches): a preset saved before Windows numbered the device anew would otherwise
 * switch it off under its new key and its old key on again. A preset that already names the
 * new key keeps what it says about it. */
static void MoveKeyInPresets(const std::string& from, const std::string& to)
{
    std::string prefix = from + "|";
    auto renamed = [&](const std::string& k) {
        return k == from ? to : k.rfind(prefix, 0) == 0 ? to + k.substr(from.size()) : std::string();
    };
    auto move = [&](auto& map) {
        bool changed = false;
        for (auto it = map.begin(); it != map.end();) {
            std::string nk = renamed(it->first);
            if (nk.empty()) {
                ++it;
                continue;
            }
            map.emplace(nk, it->second); // (no change where the new key is there already)
            it = map.erase(it);
            changed = true;
        }
        return changed;
    };
    for (const auto& v : reg::ReadAll(SubPath(key_presets))) {
        PresetData p;
        if (v.type != REG_SZ || !p.Decode(reg::AsString(v)))
            continue;
        bool changed = move(p.device_on);
        changed |= move(p.zone_on);
        changed |= move(p.zone_look);
        changed |= !keycolors::MoveKey(p.key_colors.zones, from, to).empty();
        if (changed)
            reg::WriteString(SubPath(key_presets), v.name, p.Encode());
    }
}

std::wstring Engine::CleanPresetName(const std::wstring& name)
{
    std::wstring n;
    for (wchar_t c : name)
        if (c >= 0x20 && c != 0x7F)
            n += c;
    size_t a = n.find_first_not_of(L' '), b = n.find_last_not_of(L' ');
    n = a == std::wstring::npos ? L"" : n.substr(a, b - a + 1);
    if (n.size() > 60)
        n.resize(60);
    return n;
}

std::vector<std::wstring> Engine::ListPresets() const
{
    std::vector<std::wstring> names;
    for (const auto& v : reg::ReadAll(SubPath(key_presets)))
        if (v.type == REG_SZ && !v.name.empty())
            names.push_back(Widen(v.name));
    std::sort(names.begin(), names.end(), [](const std::wstring& a, const std::wstring& b) {
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS, a.c_str(), int(a.size()),
                               b.c_str(), int(b.size()), nullptr, nullptr, 0)
            == CSTR_LESS_THAN;
    });
    return names;
}

/// A stored preset, read; false when there is none of that name or it can't be read
static bool ReadPreset(const std::wstring& name, PresetData& p)
{
    std::wstring text;
    for (const auto& v : reg::ReadAll(SubPath(key_presets)))
        if (Widen(v.name) == name)
            text = reg::AsString(v);
    return !text.empty() && p.Decode(text);
}

bool Engine::PresetHasSwitches(const std::wstring& name) const
{
    PresetData p;
    return !ReadPreset(name, p) || !p.looks_only;
}

bool Engine::SavePreset(const std::wstring& raw_name, bool with_switches)
{
    std::wstring name = CleanPresetName(raw_name);
    if (name.empty() || !impl->persist)
        return false;
    PresetData p;
    p.looks_only = !with_switches;
    {
        std::lock_guard lock(impl->mutex);
        p.master = impl->master;
        p.global = impl->global;
        p.groups = impl->group_look;
        p.adopted = impl->group_adopted;
        p.zone_look = impl->zone_look;
        p.device_on = impl->device_on;
        p.zone_on = impl->zone_on;
        p.device_mode = impl->device_mode;
        p.key_colors = { true, impl->key_colors };
        // (a part nobody sees isn't in the scene: it would light the zone once that is whole again)
        for (const auto& [zone, parts] : impl->zone_split)
            if (size_t rows = impl->SplitRows(zone, parts))
                for (size_t n = rows + 1; n <= max_split_parts + 1; n++) {
                    p.zone_on.erase(PartKey(zone, n));
                    p.zone_look.erase(PartKey(zone, n));
                }
    }
    reg::WriteString(SubPath(key_presets), Narrow(name), p.Encode());
    hdrlog::Write("Lighting: preset saved%s (%zu devices, %zu on)", with_switches ? "" : ", colors only", p.device_on.size(),
                  size_t(std::count_if(p.device_on.begin(), p.device_on.end(), [](const auto& d) { return d.second; })));
    return true;
}

// (The Engine's Impl is private to it: these take it as it comes, with its mutex held)

/// How many parts each split header has now, for scene_keys::Fit
static std::map<std::string, size_t> SplitNowLocked(const auto& m)
{
    std::map<std::string, size_t> split;
    for (const auto& [key, parts] : m.zone_split)
        if (!parts.empty())
            split[key] = parts.size() + 1; // (+1: the part made of what is left over)
    return split;
}

/// Whether any device is switched on, by the stored switches: also before it has been found, or
/// while it is unplugged
static bool AnyOnLocked(const auto& m)
{
    return std::any_of(m.device_on.begin(), m.device_on.end(), [](const auto& d) { return d.second; });
}

bool Engine::AnyDeviceSwitchedOn() const
{
    std::lock_guard lock(impl->mutex);
    return AnyOnLocked(*impl);
}

/* A scene that sets looks only (the mutex not held): no device's or zone's switch changes, whatever
 * the scene is. The lights come on with it when some device is switched on; with none there would
 * be nothing to light. */
static SceneResult ApplyLooks(auto& m, PresetData p, const std::wstring& name)
{
    bool any_on = false;
    {
        std::lock_guard lock(m.mutex);
        scene_keys::Fit(SplitNowLocked(m), p.zone_on, p.zone_look);
        const ready_scenes::Looks to { p.global, p.groups, p.zone_look, p.key_colors.Applied(m.key_colors) };
        any_on = AnyOnLocked(m);
        const bool turns_on = any_on && !m.master;
        m.undo = ready_scenes::Taken(m.undo, { m.global, m.group_look, m.zone_look, m.key_colors }, m.group_adopted, name, to, turns_on,
                                     { m.master, m.device_on, m.zone_on, m.device_mode });
        ready_scenes::SetLooks(m, to, p.adopted);
        if (turns_on)
            m.MasterOnLocked();
        hdrlog::Write("Lighting: a scene of colors applied (master %s, %s)", m.master ? "on" : "off",
                      any_on ? "the devices stay as they are" : "no device is switched on");
        m.Changed(true);
    }
    m.cond.notify_all();
    return any_on ? SceneResult::Applied : SceneResult::NothingOn;
}

/// A device's built-in mode, by its name (the mutex held)
static void SetModeLocked(auto& m, const std::string& key, const std::wstring& mode)
{
    m.device_mode[key] = mode;
    if (m.persist)
        reg::WriteString(SubPath(key_device_modes), key, mode);
    for (auto& d : m.orgb_devices)
        if (d.key == key)
            for (size_t i = 0; i < d.modes.size(); i++)
                if (d.modes[i] == mode)
                    d.mode = int(i);
}

/// (the mutex not held)
static void CameOn(auto& m, const std::wstring& scene)
{
    std::lock_guard lock(m.mutex);
    m.last_preset = scene;
}

std::wstring Engine::LastPreset() const
{
    std::lock_guard lock(impl->mutex);
    return impl->last_preset;
}

SceneResult Engine::ApplyPreset(const std::wstring& name)
{
    if (!impl->drive_outputs)
        return SceneResult::Failed;
    PresetData p;
    if (ready_scenes::IsReference(name)) {
        auto ready = ready_scenes::Find(name);
        if (!ready)
            return SceneResult::Failed;
        p.global = ready->look;
        CameOn(*impl, name);
        return ApplyLooks(*impl, std::move(p), ready->name);
    }
    if (!ReadPreset(name, p)) {
        hdrlog::Write("Lighting: a preset couldn't be read");
        return SceneResult::Failed;
    }
    CameOn(*impl, name);
    if (p.looks_only)
        return ApplyLooks(*impl, std::move(p), name);
    {
        std::lock_guard lock(impl->mutex);
        auto& m = *impl;
        // A header split, or made whole again, since the scene was saved
        scene_keys::Fit(SplitNowLocked(m), p.zone_on, p.zone_look);
        const ready_scenes::Switches before { m.master, m.device_on, m.zone_on, m.device_mode };
        // Switches first: what the preset doesn't name is off
        std::vector<std::string> devices_stored;
        auto apply_switches = [&](std::map<std::string, bool>& now, const std::map<std::string, bool>& wanted, bool device) {
            auto save = [&](const std::string& k, bool on) {
                m.SaveSwitch(device, k, on);
                if (device)
                    devices_stored.push_back(k);
            };
            for (auto& [k, on] : now) {
                auto w = wanted.find(k);
                bool want = w != wanted.end() && w->second;
                if (on != want) {
                    on = want;
                    save(k, want);
                }
            }
            for (const auto& [k, on] : wanted)
                if (!now.count(k)) {
                    now[k] = on;
                    save(k, on);
                }
        };
        apply_switches(m.device_on, p.device_on, true);
        apply_switches(m.zone_on, p.zone_on, false);
        for (const auto& k : devices_stored) // (see SaveZoneSwitches)
            m.SaveZoneSwitches(k);
        m.ResizeOwedLocked();
        const ready_scenes::Looks looks_now { m.global, m.group_look, m.zone_look, m.key_colors };
        const ready_scenes::Looks to { p.global, p.groups, p.zone_look, p.key_colors.Applied(m.key_colors) };
        const auto adopted_now = m.group_adopted;
        ready_scenes::SetLooks(m, to, p.adopted);
        for (const auto& [k, mode] : p.device_mode)
            SetModeLocked(m, k, mode);
        const ready_scenes::Switches after { p.master, m.device_on, m.zone_on, m.device_mode };
        m.undo = ready_scenes::Taken(m.undo, looks_now, adopted_now, name, to, false, before, &after);
        if (m.master != p.master) {
            m.master = p.master;
            m.lights_out = !p.master;
            m.SaveMaster();
            if (p.master)
                m.reconnect = true;
        }
        hdrlog::Write("Lighting: preset applied (master %s, %zu devices on)", p.master ? "on" : "off",
                      size_t(std::count_if(m.device_on.begin(), m.device_on.end(), [](const auto& d) { return d.second; })));
        m.Changed(true);
    }
    impl->cond.notify_all();
    return SceneResult::Applied;
}

bool Engine::CopyPreset(const std::wstring& from, const std::wstring& raw_to)
{
    std::wstring to = CleanPresetName(raw_to);
    if (to.empty() || !impl->persist)
        return false;
    PresetData p;
    if (auto ready = ready_scenes::Find(from)) {
        p.global = ready->look;
        p.looks_only = true;
        // (for earlier versions, which apply the switches too: see looks_only)
        std::lock_guard lock(impl->mutex);
        p.master = true;
        p.device_on = impl->device_on;
        p.zone_on = impl->zone_on;
    } else if (!ReadPreset(from, p)) {
        return false;
    }
    reg::WriteString(SubPath(key_presets), Narrow(to), p.Encode());
    return true;
}

std::wstring Engine::UndoablePreset() const
{
    std::lock_guard lock(impl->mutex);
    return impl->undo ? impl->undo->scene : std::wstring();
}

bool Engine::UndoPreset()
{
    {
        std::lock_guard lock(impl->mutex);
        auto& m = *impl;
        if (!m.undo || !m.drive_outputs)
            return false;
        ready_scenes::Undo back = *std::exchange(m.undo, std::nullopt);
        // (a header may have been split, or made whole, since)
        ready_scenes::Looks to = ready_scenes::Back(back, m.key_colors);
        std::map<std::string, bool> named;
        for (const auto& [k, l] : to.zones)
            named[k] = true;
        scene_keys::Fit(SplitNowLocked(m), named, to.zones);
        ready_scenes::SetLooks(m, to, back.adopted);
        bool dark_again = back.turned_on;
        if (back.switched) {
            const auto& [before, after] = *back.switched;
            const auto devices = ready_scenes::SwitchesBack(before.devices, after.devices);
            for (const auto& [k, on] : ready_scenes::SwitchesBack(before.zones, after.zones)) {
                m.zone_on[k] = on;
                m.SaveSwitch(false, k, on);
            }
            for (const auto& [k, on] : devices) {
                m.device_on[k] = on;
                m.SaveSwitch(true, k, on);
            }
            for (const auto& [k, on] : devices) // (see SaveZoneSwitches)
                m.SaveZoneSwitches(k);
            for (const auto& [k, mode] : before.modes)
                if (auto set = after.modes.find(k); set != after.modes.end() && set->second != mode)
                    SetModeLocked(m, k, mode);
            m.ResizeOwedLocked();
            dark_again = !before.master && after.master;
            if (before.master && !after.master)
                m.MasterOnLocked();
        }
        if (dark_again && m.master) {
            // Dark again, as by hand (see SetMaster)
            m.master = false;
            m.lights_out = true;
            if (!m.away)
                m.dark_since = GetTickCount64();
            m.SaveMaster();
        }
        hdrlog::Write("Lighting: the look from before the scene is back");
        m.Changed(true);
    }
    impl->cond.notify_all();
    return true;
}

bool Engine::RenamePreset(const std::wstring& from, const std::wstring& raw_to)
{
    std::wstring to = CleanPresetName(raw_to);
    if (to.empty() || !impl->persist)
        return false;
    std::wstring text;
    for (const auto& v : reg::ReadAll(SubPath(key_presets)))
        if (Widen(v.name) == from)
            text = reg::AsString(v);
    if (text.empty())
        return false;
    /* Value names ignore case: for a change of case only, the old value must go first. Whatever Windows makes
     * of a name, the scene is there under one of the two at the end: the old one goes only once the new one
     * is seen beside it, and comes back when the new one can't be written. */
    auto there = [](const std::wstring& name) {
        for (const auto& v : reg::ReadAll(SubPath(key_presets)))
            if (Widen(v.name) == name)
                return true;
        return false;
    };
    const bool same_name = scene_names::Same(from, to);
    if (same_name)
        reg::Delete(SubPath(key_presets), Narrow(from));
    reg::WriteString(SubPath(key_presets), Narrow(to), text);
    if (!there(to)) {
        if (same_name)
            reg::WriteString(SubPath(key_presets), Narrow(from), text);
        return false;
    }
    if (!same_name)
        reg::Delete(SubPath(key_presets), Narrow(from));
    std::lock_guard lock(impl->mutex);
    if (scene_names::Same(impl->last_preset, from))
        impl->last_preset = to;
    return true;
}

bool Engine::DeletePreset(const std::wstring& name)
{
    if (!impl->persist)
        return false;
    reg::Delete(SubPath(key_presets), Narrow(name));
    return true;
}

} // namespace lighting
