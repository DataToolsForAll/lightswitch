// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Self test / diagnostics mode.
 * "--selftest" (or an executable name containing "selftest"): writes a report of the displays,
 * brightness controls and lighting devices found, plus flyout previews, into the log folder
 * (%LOCALAPPDATA%\<product>). It reads only: nothing is written to displays or devices, and no
 * setting changes.
 * "--selftest-full" adds a write test (each display's current brightness written back, which can
 * change it by a step) and reads of the monitors' manufacturer-specific DDC/CI values.
 *
 * The report is meant to be attached to a public issue: every line written to it goes through
 * scrub::Line (Scrub.hpp), the log's lines included. The preview pictures are drawn off screen
 * (Flyout::RenderPreview): nothing of what else is on the screen is captured. */

#include "SelfTest.hpp"

#include "AppIds.h"
#include "Audio.hpp"
#include "Brightness.hpp"
#include "MemorySensors.h"
#include "Scrub.hpp"
#include "Settings.hpp"
#include "Flyout.hpp"
#include "KeyColorsWindow.hpp"
#include "Menus.hpp"
#include "Lang.hpp"
#include "LangUse.hpp"
#include "Presets.hpp"
#include "ResourceIds.h"
#include "Tray.hpp"
#include "DisplayHdr.h"
#include "Theme.hpp"
#include "WinBuild.h"
#include "lighting/Log.hpp"
#include "lighting/NvidiaDdc.hpp"
#include "lighting/RazerChroma.hpp"
#include "lighting/Environment.hpp"

#include <algorithm>
#include <cstdarg>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>
#include <thread>

#include <objbase.h>
#include <physicalmonitorenumerationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <wincodec.h>

/// Where the report goes: the log folder (the program's own folder may be Program Files)
static std::wstring OutputDirectory()
{
    return hdrlog::Folder();
}

static const char* MethodName(brightness::Method m)
{
    switch (m) {
    case brightness::Method::None:
        return "none";
    case brightness::Method::WMI:
        return "WMI (built-in)";
    case brightness::Method::DDC:
        return "DDC/CI";
    case brightness::Method::SdrWhite:
        return "SDR white level";
    }
    return "?";
}

static const char* StateName(hdrctl::State s)
{
    switch (s) {
    case hdrctl::State::Unavailable:
        return "unsupported";
    case hdrctl::State::Off:
        return "off";
    case hdrctl::State::On:
        return "on";
    }
    return "?";
}

static std::string Narrow(const std::wstring& s)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string r(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), r.data(), n, nullptr, nullptr);
    return r;
}

/// The report's one filter (see Scrub.hpp), with this PC's names
static std::string Scrub(const std::string& text)
{
    static const scrub::Context context = scrub::FromSystem();
    return scrub::Text(text, context);
}

/// Everything that goes into the report: formatted, then through the filter
static void Out(FILE* f, const char* fmt, ...)
#ifdef __GNUC__
    __attribute__((format(printf, 2, 3)))
#endif
    ;
static void Out(FILE* f, const char* fmt, ...)
{
    char buf[4096];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    fputs(Scrub(buf).c_str(), f);
}

static void OutText(FILE* f, const std::string& text)
{
    fputs(Scrub(text).c_str(), f);
}

static void DumpState(FILE* f, const brightness::Service& service)
{
    auto percent = [](const brightness::Control& c) { return c.percent ? std::to_string(*c.percent) : std::string("unknown"); };
    // (a control "not used" is there but does nothing in the display's HDR state: left out of the flyout)
    auto used = [](const brightness::Control& c) { return c.method == brightness::Method::None || c.applies ? "" : " (not used now)"; };
    for (const auto& s : service.GetState()) {
        Out(f, "  - %s%s: hdr=%s backlight=%s%s percent=%s sdr=%s%s percent=%s nits=%.0f\n", Narrow(s.name).c_str(),
            s.primary ? " (primary)" : "", StateName(s.hdr_state), MethodName(s.backlight.method), used(s.backlight),
            percent(s.backlight).c_str(), MethodName(s.sdr.method), used(s.sdr), percent(s.sdr).c_str(), s.nits);
    }
}

/// DDC/CI capabilities and manufacturer-specific VCP values (Dell/Alienware keep extra settings there)
static void DumpDDC(FILE* f, bool manufacturer_values)
{
    Out(f, "\nDDC/CI capabilities:\n");
    std::vector<HMONITOR> monitors;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR m, HDC, LPRECT, LPARAM p) -> BOOL {
            reinterpret_cast<std::vector<HMONITOR>*>(p)->push_back(m);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&monitors));
    for (HMONITOR hm : monitors) {
        MONITORINFOEXW mi = {};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(hm, &mi);
        DWORD count = 0;
        if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hm, &count) || !count)
            continue;
        std::vector<PHYSICAL_MONITOR> pms(count);
        if (!GetPhysicalMonitorsFromHMONITOR(hm, count, pms.data()))
            continue;
        for (auto& pm : pms) {
            Out(f, "  %s (%s):\n", Narrow(pm.szPhysicalMonitorDescription).c_str(), Narrow(mi.szDevice).c_str());
            DWORD len = 0;
            std::string caps;
            for (int attempt = 0; attempt < 3 && caps.empty(); attempt++) {
                if (GetCapabilitiesStringLength(pm.hPhysicalMonitor, &len) && len) {
                    std::vector<char> buf(len + 1);
                    if (CapabilitiesRequestAndCapabilitiesReply(pm.hPhysicalMonitor, buf.data(), len))
                        caps.assign(buf.data());
                }
                if (caps.empty())
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
            Out(f, "    caps: %s\n", caps.empty() ? "(no reply)" : caps.c_str());
            // Read every VCP code from E0 to FF (manufacturer specific), on request only
            for (int code = 0xE0; manufacturer_values && code <= 0xFF; code++) {
                DWORD cur = 0, max = 0;
                MC_VCP_CODE_TYPE type;
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                if (GetVCPFeatureAndVCPFeatureReply(pm.hPhysicalMonitor, BYTE(code), &type, &cur, &max))
                    Out(f, "    vcp %02X = %lu (max %lu)\n", code, cur, max);
            }
            fflush(f);
        }
        DestroyPhysicalMonitors(count, pms.data());
    }
}

static bool WaitReady(const brightness::Service& service, int timeout_ms)
{
    for (int t = 0; t < timeout_ms; t += 50) {
        if (service.IsReady())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return service.IsReady();
}

static void PumpMessages(int ms)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
}

static void Add(std::string& out, const char* fmt, ...)
{
    char buf[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    out += buf;
}

/// Every device and zone found, with what a report for an untested device needs
static std::string LightingReport(lighting::Engine& engine)
{
    std::string out;
    auto st = engine.GetStatus();
    Add(out, "\nLighting (read only: nothing was sent to any device):\n");
    Add(out, "  Master switch: %s\n", st.master ? "on" : "off");
    Add(out, "  OpenRGB: %s (installed=%d service=%d connected=%d)\n", Narrow(st.openrgb_status).c_str(), st.openrgb_installed,
            st.openrgb_service, st.openrgb_connected);
    if (st.openrgb_hint)
        Add(out, "  Hardware OpenRGB may reach, OpenRGB not installed: %s\n", Narrow(st.openrgb_hint_text).c_str());
    Add(out, "  Razer: %s\n  Lian Li: %s\n", Narrow(st.razer_status).c_str(), Narrow(st.lianli_status).c_str());
    const char* dl = "not available (Windows older than 11 22H2)";
    switch (environment::GetDynamicLighting()) {
    case environment::DynamicLighting::On: dl = "on (Windows drives LampArray devices; Lightswitch leaves them)"; break;
    case environment::DynamicLighting::Off: dl = "off"; break;
    case environment::DynamicLighting::Unknown: dl = "never set (Windows' default)"; break;
    default: break;
    }
    Add(out, "  Windows Dynamic Lighting: %s\n", dl);
    auto apps = environment::FindVendorApps();
    Add(out, "  Vendor lighting programs running: %s\n", apps.empty() ? "none found" : "");
    for (const auto& a : apps)
        Add(out, "    - %s (found as %s; %s; %s): may hold %s\n", Narrow(a.name).c_str(), Narrow(a.found_as).c_str(),
            a.has_window ? "a window" : "background services only", a.closable ? "\"Close them\" closes it" : "advice only",
            Narrow(a.holds).c_str());
    Add(out, "  Devices found: %zu\n", st.devices.size());
    for (const auto& d : st.devices) {
        unsigned leds = 0;
        for (const auto& z : d.zones)
            leds += z.leds;
        // (a smart light's name is what the people at home call it: "Anna's room")
        Add(out, "  - %s\n", Narrow(d.backend == lighting::Backend::Network ? d.kind : d.name).c_str());
        Add(out, "      backend: %s | type: %s | group: %s | id: %s\n", Narrow(lighting::BackendName(d.backend)).c_str(),
                Narrow(d.kind).c_str(), Narrow(lighting::GroupName(d.group)).c_str(), d.id_hash.c_str());
        Add(out, "      LEDs: %u | direct control: %s | switch: %s%s\n", leds, d.direct ? "yes" : "no (built-in modes only)",
                !d.supported ? "none (not supported)" : d.on ? "on" : "off", d.supported ? "" : "");
        if (!d.direct && !d.modes.empty()) {
            std::string modes;
            for (const auto& m : d.modes)
                modes += (modes.empty() ? "" : ", ") + Narrow(m);
            Add(out, "      built-in modes: %s\n", modes.c_str());
        }
        if (!d.state.empty())
            Add(out, "      state: %s\n", Narrow(d.state).c_str());
        if (!d.note.empty())
            Add(out, "      note: %s\n", Narrow(d.note).c_str());
        Add(out, "      vendor program that may hold it: %s\n", d.vendor_app.empty() ? "none running" : Narrow(d.vendor_app).c_str());
        for (const auto& z : d.zones)
            Add(out, "      zone '%s': group %s, %u LEDs%s%s, switch %s%s%s\n", Narrow(z.name).c_str(),
                    Narrow(lighting::GroupName(z.group)).c_str(), z.leds, z.layout.empty() ? "" : ", ",
                    Narrow(z.layout).c_str(), z.on ? "on" : "off", z.resizable ? ", LED count settable" : "",
                    z.look ? ", color of its own" : "");
    }
    for (const auto& c : st.conflicts)
        Add(out, "  Conflict: %s %s (holds %s): %s\n", Narrow(c.app).c_str(), Narrow(c.running).c_str(), Narrow(c.holds).c_str(),
            Narrow(c.advice).c_str());
    return out;
}

/// Made-up device lists for the design previews (--render-flyout)
static lighting::DeviceView DemoDevice(const char* key, const wchar_t* name, lighting::Backend backend, const wchar_t* kind,
                                       lighting::Group group, std::vector<std::pair<const wchar_t*, unsigned>> zones, bool on,
                                       std::vector<lighting::Group> zone_groups = {})
{
    lighting::DeviceView d;
    d.key = key;
    d.name = name;
    d.backend = backend;
    d.kind = kind;
    d.group = group;
    d.on = on;
    d.can_identify = true;
    for (size_t i = 0; i < zones.size(); i++) {
        lighting::ZoneView z;
        z.key = std::string(key) + "|" + std::to_string(i);
        z.name = zones[i].first;
        z.leds = zones[i].second;
        z.layout = z.leds > 1 ? L"linear" : L"single";
        z.group = i < zone_groups.size() ? zone_groups[i] : group;
        z.on = on;
        z.driven = on;
        d.zones.push_back(z);
    }
    return d;
}

static lighting::Status DemoStatus(int which)
{
    using lighting::Backend;
    using lighting::Group;
    lighting::Status st;
    st.openrgb_installed = st.openrgb_connected = true;
    st.openrgb_status = L"5 devices";
    if (which == 0) {
        // A stranger's PC on the first start: everything found, nothing switched on
        st.devices.push_back(DemoDevice("a", L"ASUS ROG STRIX B650E-F GAMING WIFI", Backend::OpenRGB, L"Motherboard", Group::Motherboard,
                                        { { L"Aura Mainboard", 3 }, { L"Aura Addressable 1", 24 }, { L"Aura Addressable 2", 0 } }, false,
                                        { Group::Motherboard, Group::FansStrips, Group::FansStrips }));
        st.devices[0].zones[1].resizable = st.devices[0].zones[2].resizable = true;
        st.devices.push_back(DemoDevice("b", L"Corsair Vengeance RGB DDR5", Backend::OpenRGB, L"DRAM", Group::Memory, { { L"DRAM", 10 } }, false));
        st.devices.push_back(DemoDevice("c", L"Corsair Vengeance RGB DDR5", Backend::OpenRGB, L"DRAM", Group::Memory, { { L"DRAM", 10 } }, false));
        st.devices.push_back(DemoDevice("d", L"ASUS TUF Gaming GeForce RTX 4070", Backend::OpenRGB, L"GPU", Group::Graphics, { { L"GPU", 1 } }, false));
        st.devices.push_back(DemoDevice("e", L"Logitech G915 X", Backend::LampArray, L"Keyboard", Group::Keyboard, { { L"Lamps", 126 } }, false));
        st.devices.push_back(DemoDevice("f", L"SteelSeries QcK Prism", Backend::OpenRGB, L"Mouse mat", Group::Mousemat, { { L"Mousemat", 12 } }, false));
        st.devices.back().direct = false;
        st.devices.back().modes = { L"Static", L"Breathing", L"Rainbow", L"Off" };
        st.devices.back().mode = 2;
        st.devices.back().state = L"Built-in modes only";
    } else if (which == 1) {
        // Busy: twenty devices, long names, a vendor program and Windows' Dynamic Lighting
        st.master = st.outputs_enabled = true;
        st.dynamic_lighting = true;
        st.conflicts.push_back({ L"Corsair iCUE", L"Corsair devices, and Corsair memory and coolers",
                                 L"Quit iCUE from its tray icon (or turn off its control of those devices), then press Rescan.", true,
                                 L"is running" });
        const wchar_t* names[] = { L"Corsair iCUE LINK System Hub with a very long controller name", L"NZXT Kraken Elite 360 RGB",
                                   L"Lian Li UNI HUB - SL Infinity", L"Cooler Master ARGB LED Controller", L"Thermaltake Riing Trio",
                                   L"Phanteks Digital RGB strip" };
        for (int i = 0; i < 6; i++)
            st.devices.push_back(DemoDevice(("fan" + std::to_string(i)).c_str(), names[i], Backend::OpenRGB, L"Cooler",
                                            i < 2 ? Group::Cooling : Group::FansStrips, { { L"Channel 1", 48 }, { L"Channel 2", 36 } }, i % 2 == 0));
        for (int i = 0; i < 4; i++)
            st.devices.push_back(DemoDevice(("ram" + std::to_string(i)).c_str(), L"G.Skill Trident Z5 RGB", Backend::OpenRGB, L"DRAM",
                                            Group::Memory, { { L"DRAM", 8 } }, true));
        st.devices.push_back(DemoDevice("kb", L"Razer BlackWidow V4 Pro", Backend::Razer, L"Keyboard", Group::Keyboard, { { L"Lighting", 184 } }, true));
        st.devices.push_back(DemoDevice("kb2", L"Keychron Q6 Pro (QMK, through OpenRGB)", Backend::OpenRGB, L"Keyboard", Group::Keyboard, { { L"Keyboard", 108 } }, false));
        st.devices.push_back(DemoDevice("ms", L"Logitech G502 X PLUS", Backend::LampArray, L"Mouse", Group::Mouse, { { L"Lamps", 8 } }, true));
        st.devices.back().state = L"Windows Dynamic Lighting controls it";
        st.devices.push_back(DemoDevice("mm", L"Razer Strider Chroma", Backend::Razer, L"Mouse mat", Group::Mousemat, { { L"Lighting", 19 } }, true));
        st.devices.push_back(DemoDevice("hs", L"HyperX Cloud Alpha Wireless Gaming Headset", Backend::OpenRGB, L"Headset", Group::Headset, { { L"Headset", 2 } }, false));
        st.devices.push_back(DemoDevice("mon", L"Alienware AW3225QF", Backend::Alienware, L"Monitor", Group::Monitor, { { L"Logo, number and power button", 3 } }, true));
        st.devices.push_back(DemoDevice("mon2", L"Alienware AW2725QF", Backend::Alienware, L"Monitor", Group::Monitor, { { L"Logo, number and power button", 3 } }, false));
        st.devices.back().supported = false;
        st.devices.back().state = L"Not supported in this version";
        st.devices.push_back(DemoDevice("scr", L"Lian Li Universal Screen", Backend::LianLi, L"Screen", Group::Screen, { { L"LED ring", 60 }, { L"LCD", 0 } }, true));
        st.devices.back().zones[1].backlight = true;
        st.devices.back().zones[1].layout = L"backlight";
        st.devices.push_back(DemoDevice("oth", L"Unknown OpenRGB device of a type this version doesn't know", Backend::OpenRGB, L"Unknown",
                                        Group::Other, { { L"Zone", 16 } }, false));
        st.devices.push_back(DemoDevice("net|1", L"Shelf", Backend::Network, L"WLED", Group::Smart, { { L"Light", 60 } }, true));
        st.devices.push_back(DemoDevice("net|2", L"Desk lamp", Backend::Network, L"Philips Hue", Group::Smart, { { L"Light", 1 } }, true));
        st.devices.back().state = L"Doesn’t answer";
        st.devices.push_back(DemoDevice("case", L"Fractal Design North case light", Backend::OpenRGB, L"Case", Group::Case, { { L"Front", 20 } }, true));
        st.screen_lcd = true;
    } else {
        // Nothing found, and lighting hardware that only OpenRGB reaches
        st.openrgb_installed = st.openrgb_connected = false;
        st.openrgb_status = L"not installed (a free program that controls many more devices)";
        st.openrgb_hint = true;
        st.openrgb_hint_text = L"ASUS, RGB memory";
    }
    std::stable_sort(st.devices.begin(), st.devices.end(), [](const auto& a, const auto& b) { return int(a.group) < int(b.group); });
    return st;
}

/// Two Lian Li receivers, two Universal Screens, and what is untested: switched off, and on
static lighting::Status DemoLianLi(bool untested_on)
{
    using lighting::Backend;
    using lighting::Group;
    lighting::Status st;
    st.master = st.outputs_enabled = true;
    st.openrgb_status = L"not installed (a free program that controls many more devices)";
    st.lianli_status = L"Connected";
    st.devices.push_back(DemoDevice("rx", L"Lian Li wireless receiver", Backend::LianLi, L"Wireless receiver", Group::FansStrips,
                                    { { L"24-pin Strimer", 132 }, { L"GPU Strimer", 174 }, { L"GPU Strimer 2", 174 } }, true));
    st.devices.push_back(DemoDevice("fans", L"Lian Li wireless fans and coolers", Backend::LianLi, L"Wireless fans", Group::FansStrips,
                                    { { L"SL V3 fans", 120 }, { L"HydroShift II cooler", 96 } }, untested_on,
                                    { Group::FansStrips, Group::Cooling }));
    st.devices.push_back(DemoDevice("scr", L"Lian Li Universal Screen", Backend::LianLi, L"Screen", Group::Screen,
                                    { { L"LED ring", 60 }, { L"LED ring 2", 60 }, { L"LCD", 0 }, { L"LCD 2", 0 } }, true));
    st.devices.push_back(DemoDevice("vis", L"Lian Li Vision 9.2 screen", Backend::LianLi, L"Screen", Group::Screen, { { L"LCD", 0 } }, untested_on));
    for (auto& d : st.devices)
        for (auto& z : d.zones)
            if (z.leds == 0) {
                z.backlight = true;
                z.layout = L"backlight";
            }
    for (size_t i : { 1u, 3u }) {
        st.devices[i].untested = true;
        st.devices[i].state = untested_on ? L"Untested" : L"Untested, off until you switch it on";
    }
    st.screen_lcd = true;
    return st;
}

/// A made-up display for the design previews: its HDR state, which controls it has, and whether
/// the backlight is written with HDR on ("Monitor backlight while HDR is on")
struct DemoDisplay
{
    const wchar_t* name;
    bool primary;
    hdrctl::State hdr;
    bool ddc = true;               ///< the backlight answers (DDC/CI, or Windows' own for a built-in panel)
    bool sdr = true;               ///< Windows takes the SDR content brightness
    bool backlight_in_hdr = false;
    bool internal = false;
    int backlight = 80, sdr_value = 55;
};

static std::vector<brightness::DisplayState> DemoDisplays(std::vector<DemoDisplay> displays)
{
    std::vector<brightness::DisplayState> state;
    for (const auto& d : displays) {
        brightness::DisplayState s;
        s.key = std::wstring(L"demo-") + d.name;
        s.name = d.name;
        s.primary = d.primary;
        s.internal = d.internal;
        s.hdr_state = d.hdr;
        bool hdr_on = d.hdr == hdrctl::State::On;
        auto backlight = !d.ddc ? brightness::Method::None : d.internal ? brightness::Method::WMI : brightness::Method::DDC;
        s.backlight = { backlight, d.ddc ? std::optional<int>(d.backlight) : std::nullopt, d.internal || !hdr_on || d.backlight_in_hdr };
        bool sdr = d.sdr && d.hdr != hdrctl::State::Unavailable && !d.internal;
        s.sdr = { sdr ? brightness::Method::SdrWhite : brightness::Method::None, sdr ? std::optional<int>(d.sdr_value) : std::nullopt, hdr_on };
        s.nits = hdrctl::kSdrWhiteMinNits + d.sdr_value * (hdrctl::kSdrWhiteMaxNits - hdrctl::kSdrWhiteMinNits) / 100.f;
        state.push_back(std::move(s));
    }
    return state;
}

/// The two monitors the lighting previews show, each in the HDR state given
static std::vector<brightness::DisplayState> DemoDisplays(hdrctl::State first, hdrctl::State second)
{
    return DemoDisplays({ { L"AW3225QF", true, first, true, true, false, false, 100, 100 },
                          { L"AW2725QF", false, second, true, true, false, false, 80, 55 } });
}

int RenderFlyoutPreviews(const std::wstring& dir)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    brightness::Service service(nullptr, WM_NULL);
    WaitReady(service, 20000);
    Flyout::Callbacks callbacks;
    lighting::Engine lighting_engine(nullptr, 0, false);
    // This PC's audio devices and apps (it only reads; with no window its news go nowhere)
    audio::Service audio_service(nullptr, WM_NULL);
    std::this_thread::sleep_for(std::chrono::milliseconds(8000)); // let it find the devices
    Flyout flyout(service, &lighting_engine, &audio_service, callbacks);
    flyout.SetHdrState(hdrctl::SystemState(), false);
    flyout.OnBrightnessChanged();
    flyout.OnLightingChanged();
    flyout.PreviewScreenSection();
    /* The Display page, on made-up displays, in each state it has: a display shows the sliders
     * that change its brightness in its HDR state, or a line saying why it has none */
    using hdrctl::State;
    auto display_page = [&](const wchar_t* name, std::vector<brightness::DisplayState> displays, State hdr, bool linked,
                            bool light = false) {
        flyout.SetHdrState(hdr, false);
        flyout.PreviewDisplays(std::move(displays), false);
        flyout.SetLinked(linked);
        bool done = flyout.RenderPreview((dir + L"\\flyout-display-" + name + L".png").c_str(), 144, true);
        if (light)
            done &= flyout.RenderPreview((dir + L"\\flyout-display-" + name + L"-light.png").c_str(), 144, false);
        return done;
    };
    bool ok = display_page(L"hdr-on", DemoDisplays(State::On, State::On), State::On, false, true);
    ok &= flyout.RenderPreview((dir + L"\\flyout-display-hdr-on-contrast.png").c_str(), 144, false, nullptr, true);
    ok &= flyout.RenderPreview((dir + L"\\flyout-display-hdr-on-100.png").c_str(), 96, true);
    flyout.PreviewDisplays(DemoDisplays(State::On, State::On), std::nullopt); // (a PC whose Night light can't be read)
    ok &= flyout.RenderPreview((dir + L"\\flyout-display-no-night-light.png").c_str(), 144, true);
    ok &= display_page(L"hdr-off", DemoDisplays(State::Off, State::Off), State::Off, false, true);
    ok &= display_page(L"mixed", DemoDisplays(State::On, State::Off), State::On, false);
    // "Monitor backlight while HDR is on" ticked: with HDR on, both
    ok &= display_page(L"backlight-in-hdr",
                       DemoDisplays({ { L"AW3225QF", true, State::On, true, true, true, false, 100, 100 },
                                      { L"AW2725QF", false, State::On, true, true, true, false, 80, 55 } }),
                       State::On, false);
    // A monitor with DDC/CI off in its menu, HDR off: nothing to set
    ok &= display_page(L"no-ddc",
                       DemoDisplays({ { L"AW3225QF", true, State::Off, true, true, false, false, 100, 100 },
                                      { L"DELL U2723QE", false, State::Unavailable, false, false, false, false, 80, 55 } }),
                       State::Off, false);
    // HDR on where Windows refused the SDR content brightness: nothing to set while HDR is on
    ok &= display_page(L"hdr-on-no-sdr",
                       DemoDisplays({ { L"AW3225QF", true, State::On, true, true, false, false, 100, 100 },
                                      { L"AW2725QF", false, State::On, true, false, false, false, 80, 55 } }),
                       State::On, false);
    // A laptop's own panel (Windows' brightness, HDR or not) beside a monitor with HDR on
    ok &= display_page(L"laptop",
                       DemoDisplays({ { L"Built-in display", true, State::Off, true, false, false, true, 70, 0 },
                                      { L"AW3225QF", false, State::On, true, true, false, false, 100, 100 } }),
                       State::On, false);
    ok &= display_page(L"linked-hdr-on", DemoDisplays(State::On, State::On), State::On, true);
    ok &= display_page(L"linked-hdr-off", DemoDisplays(State::Off, State::Off), State::Off, true);
    ok &= display_page(L"linked-mixed", DemoDisplays(State::On, State::Off), State::On, true, true);
    // Three displays linked, two of them sharing a state (the secondaries go by their names)
    ok &= display_page(L"linked-mixed-three",
                       DemoDisplays({ { L"AW3225QF", true, State::On, true, true, false, false, 100, 100 },
                                      { L"AW2725QF", false, State::On, true, true, false, false, 80, 55 },
                                      { L"DELL U2723QE", false, State::Off, true, false, false, false, 70, 0 } }),
                       State::On, true, true);
    // ... and three whose names make the tag longer than its row: shortened
    ok &= display_page(L"linked-mixed-long",
                       DemoDisplays({ { L"AW3225QF", true, State::Off, true, true, false, false, 100, 100 },
                                      { L"ASUS ROG Swift PG32UCDM", false, State::On, true, true, false, false, 80, 55 },
                                      { L"LG ULTRAGEAR 27GR95QE", false, State::On, true, true, false, false, 70, 40 } }),
                       State::On, true);
    ok &= display_page(L"linked-no-ddc",
                       DemoDisplays({ { L"AW3225QF", true, State::Off, false, true, false, false, 100, 100 },
                                      { L"AW2725QF", false, State::Off, false, true, false, false, 80, 55 } }),
                       State::Off, true);

    // Linked, and one of them can't be set: named under the slider that moves the other
    ok &= display_page(L"linked-one-no-ddc",
                       DemoDisplays({ { L"Built-in display", true, State::Unavailable, true, false, false, true, 70, 0 },
                                      { L"DELL U2723QE", false, State::Unavailable, false, false, false, false, 80, 0 } }),
                       State::Off, true);

    // What a screen reader says of each page, beside its picture
    std::string read_out;
    auto read = [&](const char* page) { read_out += std::string("== ") + page + "\n" + Scrub(flyout.ReadOut()) + "\n"; };
    read("Display, linked, DDC/CI off");

    /* The settings button's menu, open over the Display page, and the icon's right-click menu with
     * its Settings submenu open (the menus as the stored settings tick them): on a PC that has
     * everything, with the HDR display and the Universal Screen away, and on an ordinary PC */
    {
        HMENU resource = LoadMenuW(g_module, MAKEINTRESOURCEW(MENU_TRAY));
        HMENU source = resource ? GetSubMenu(resource, 0) : nullptr;
        if (source)
            lang::TranslateMenu(source);
        auto place_of = [](HMENU menu, UINT command) {
            for (int i = 0, n = GetMenuItemCount(menu); i < n; i++)
                if (HMENU sub = GetSubMenu(menu, i); sub && GetMenuState(sub, command, MF_BYCOMMAND) != UINT(-1))
                    return i;
            return -1;
        };
        auto button_menu = [&](const wchar_t* name, const menus::Shape& shape, bool dark) {
            HMENU menu = menus::ForButton(source, shape);
            ok &= flyout.RenderPreview((dir + L"\\" + name + L".png").c_str(), 144, dark, menu);
            DestroyMenu(menu);
        };
        /// `open`: a command of the submenu shown open; `in`: a submenu's own menu, drawn alone
        auto icon_menu = [&](const wchar_t* name, const menus::Shape& shape, bool dark, UINT open, bool inside = false) {
            const bool scenes = shape.lights != availability::State::Never;
            HMENU menu = menus::ForIcon(source, shape, scenes ? presets_ui::BuildMenu(lighting_engine, 144) : nullptr);
            HMENU shown = inside ? GetSubMenu(menu, place_of(menu, CMD_HOTKEYS)) : menu;
            ok &= flyout.RenderMenuPreview((dir + L"\\" + name + L".png").c_str(), 144, dark, shown, place_of(shown, open));
            DestroyMenu(menu);
        };
        using availability::State;
        menus::Shape all, away, ordinary;
        all.hdr_on = true;
        away.hdr = away.screen = State::Away;
        ordinary.hdr = ordinary.lights = ordinary.screen = State::Never;
        // (as this copy finds it: in a menu the helper's item is there only when it can be used)
        all.sensors_missing = away.sensors_missing = ordinary.sensors_missing =
            settings::SensorHelperAvailability() != settings::SensorHelper::Available;
        button_menu(L"flyout-gear-menu", all, true);
        button_menu(L"flyout-gear-menu-light", all, false);
        button_menu(L"flyout-gear-menu-away", away, true);
        icon_menu(L"tray-menu-settings", all, true, CMD_HOTKEYS);
        icon_menu(L"tray-menu-settings-light", all, false, CMD_HOTKEYS);
        icon_menu(L"tray-menu-help", all, true, CMD_GUIDE);
        icon_menu(L"tray-menu-lighting-options", all, true, CMD_AUTO_DARK, true);
        icon_menu(L"tray-menu-audio-options", all, true, CMD_AUDIO_REMEMBER, true);
        icon_menu(L"tray-menu-away", away, true, CMD_HOTKEYS);
        icon_menu(L"tray-menu-away-missing", away, true, CMD_MISSING_HDR, true);
        icon_menu(L"tray-menu-ordinary", ordinary, true, CMD_HOTKEYS);
        icon_menu(L"tray-menu-ordinary-missing", ordinary, true, CMD_MISSING_HDR, true);
        // The fans, as they are while fan control is unlocked and another program set them
        if (HMENU menu = menus::ForIcon(source, all, nullptr)) {
            settings::FanControl fans;
            fans.unlocked = fans.other_program = true;
            fans.profile = 1;
            tray_menu::FillFans(menu, fans, true, false);
            if (HMENU inside = GetSubMenu(menu, place_of(menu, CMD_HOTKEYS)); inside && place_of(inside, CMD_FANS_BOARD) >= 0) {
                ok &= flyout.RenderMenuPreview((dir + L"\\tray-menu-fans.png").c_str(), 144, true, inside, place_of(inside, CMD_FANS_BOARD));
                ok &= flyout.RenderMenuPreview((dir + L"\\tray-menu-fans-light.png").c_str(), 144, false, inside, place_of(inside, CMD_FANS_BOARD));
            }
            DestroyMenu(menu);
        }
        flyout.SetSeen(0);
        display_page(L"ordinary", DemoDisplays({ { L"DELL U2723QE", true, hdrctl::State::Unavailable, true, false, false, false, 60, 0 } }),
                     hdrctl::State::Unavailable, false, true);
        button_menu(L"flyout-gear-menu-ordinary", ordinary, true);
        read("Display, an ordinary PC");
        flyout.SetSeen(availability::Hdr);
        flyout.SetHdrState(hdrctl::State::Unavailable, false);
        ok &= flyout.RenderPreview((dir + L"\\flyout-display-hdr-away.png").c_str(), 144, true);
        read("Display, the HDR display away");
        flyout.SetSeen(availability::kEverything);
        flyout.SetHdrState(hdrctl::State::Off, false);
        flyout.PreviewDisplays(DemoDisplays(hdrctl::State::Off, hdrctl::State::Off), false);
        if (resource)
            DestroyMenu(resource);
        // The Lighting page's Scenes… menu
        HMENU scenes = presets_ui::BuildMenu(lighting_engine, 144);
        ok &= flyout.RenderMenuPreview((dir + L"\\menu-scenes.png").c_str(), 144, true, scenes, -1);
        ok &= flyout.RenderMenuPreview((dir + L"\\menu-scenes-light.png").c_str(), 144, false, scenes, -1);
        DestroyMenu(scenes);
    }
    flyout.SetLinked(false);
    flyout.SetTab(Flyout::kScreenTab);
    ok &= flyout.RenderPreview((dir + L"\\flyout-screen.png").c_str(), 144, true);
    ok &= flyout.RenderPreview((dir + L"\\flyout-screen-light.png").c_str(), 144, false);
    ok &= flyout.RenderPreview((dir + L"\\flyout-screen-contrast.png").c_str(), 144, false, nullptr, true);
    // Switched off, and not on USB (switched off too): the tab stays
    flyout.PreviewScreenSection(Flyout::PreviewScreen::Off);
    ok &= flyout.RenderPreview((dir + L"\\flyout-screen-off.png").c_str(), 144, true);
    flyout.PreviewScreenSection(Flyout::PreviewScreen::NotOnUsb);
    ok &= flyout.RenderPreview((dir + L"\\flyout-screen-not-on-usb.png").c_str(), 144, true);
    ok &= flyout.RenderPreview((dir + L"\\flyout-screen-not-on-usb-light.png").c_str(), 144, false);
    // The LCD dropped off its running hub (showing stats): Reconnect is what brings it back
    flyout.PreviewScreenSection(Flyout::PreviewScreen::LcdDropped);
    ok &= flyout.RenderPreview((dir + L"\\flyout-screen-lcd-dropped.png").c_str(), 144, true);
    // Not on USB while the sensor helper resets its port, and after it gave up
    flyout.PreviewScreenSection(Flyout::PreviewScreen::NotOnUsbResetting);
    ok &= flyout.RenderPreview((dir + L"\\flyout-screen-port-resetting.png").c_str(), 144, true);
    flyout.PreviewScreenSection(Flyout::PreviewScreen::NotOnUsbGaveUp);
    ok &= flyout.RenderPreview((dir + L"\\flyout-screen-port-gave-up.png").c_str(), 144, true);
    flyout.PreviewScreenSection();
    read("Screen");
    flyout.SetTab(Flyout::kDisplayTab);
    flyout.SetLinked(false);
    flyout.PreviewDisplays(DemoDisplays(State::On, State::Off), false);
    read("Display, two displays, HDR on for one");
    // The Audio page, as a tab and as the audio icon's own flyout (this PC's devices, read only)
    audio_service.Refresh();
    flyout.SetAudioTab(true);
    flyout.OnAudioChanged();
    flyout.SetTab(Flyout::kAudioTab);
    ok &= flyout.RenderPreview((dir + L"\\flyout-audio.png").c_str(), 144, true);
    ok &= flyout.RenderPreview((dir + L"\\flyout-audio-light.png").c_str(), 144, false);
    ok &= flyout.RenderPreview((dir + L"\\flyout-audio-contrast.png").c_str(), 144, false, nullptr, true);
    read("Audio");
    {
        Flyout audio_icon_flyout(service, &lighting_engine, &audio_service, callbacks, Flyout::Kind::Audio);
        audio_icon_flyout.OnAudioChanged();
        ok &= audio_icon_flyout.RenderPreview((dir + L"\\flyout-audio-icon.png").c_str(), 144, true);
    }
    {
        // The Lighting page as the lighting icon's own flyout
        Flyout lighting_icon_flyout(service, &lighting_engine, nullptr, callbacks, Flyout::Kind::Lighting);
        lighting_icon_flyout.OnLightingChanged();
        ok &= lighting_icon_flyout.RenderPreview((dir + L"\\flyout-lighting-icon.png").c_str(), 144, true);
    }
    flyout.SetTab(Flyout::kLightingTab);
    // This PC, as found (read only)
    ok &= flyout.RenderPreview((dir + L"\\flyout-lighting-dark.png").c_str(), 144, true);
    ok &= flyout.RenderPreview((dir + L"\\flyout-lighting-light.png").c_str(), 144, false);
    ok &= flyout.RenderPreview((dir + L"\\flyout-lighting-contrast.png").c_str(), 144, false, nullptr, true);
    // The report the self-test writes, for this PC (scrubbed the same way)
    if (FILE* f = _wfopen((dir + L"\\lighting-report.txt").c_str(), L"w")) {
        fputs(Scrub(LightingReport(lighting_engine)).c_str(), f);
        fclose(f);
    }
    flyout.PreviewLightingExpanded(true);
    ok &= flyout.RenderPreview((dir + L"\\flyout-lighting-open-dark.png").c_str(), 144, true);
    ok &= flyout.RenderPreview((dir + L"\\flyout-lighting-open-light.png").c_str(), 144, false);
    // Made-up PCs: a first start elsewhere, a crowded one, an empty one (only the crowded one has
    // a Universal Screen, and with it the Screen tab)
    const wchar_t* names[] = { L"demo-first-start", L"demo-twenty-devices", L"demo-nothing-found" };
    for (int i = 0; i < 3; i++) {
        flyout.PreviewScreenSection(i == 1 ? Flyout::PreviewScreen::On : Flyout::PreviewScreen::Absent);
        lighting_engine.SetPreviewStatus(DemoStatus(i));
        flyout.SetSeen(i == 2 ? 0 : availability::kEverything); // (a PC that never had a light has no colors to show)
        flyout.PreviewLightingExpanded(false);
        flyout.OnLightingChanged();
        read(i == 0 ? "Lighting, first start" : i == 1 ? "Lighting, twenty devices" : "Lighting, nothing found");
        ok &= flyout.RenderPreview((dir + L"\\flyout-lighting-" + names[i] + L"-dark.png").c_str(), 144, true);
        ok &= flyout.RenderPreview((dir + L"\\flyout-lighting-" + names[i] + L"-light.png").c_str(), 144, false);
        if (i < 2) {
            flyout.PreviewLightingExpanded(true);
            if (i == 1)
                read("Lighting, twenty devices, open");
            ok &= flyout.RenderPreview((dir + L"\\flyout-lighting-" + names[i] + L"-open-dark.png").c_str(), 144, true);
            ok &= flyout.RenderPreview((dir + L"\\flyout-lighting-" + names[i] + L"-open-light.png").c_str(), 144, false);
        }
    }
    flyout.SetSeen(availability::kEverything);
    // OpenRGB has stopped answering: "Restart OpenRGB" in its row above the bottom bar
    {
        auto st = DemoStatus(1);
        flyout.PreviewScreenSection();
        st.openrgb_installed = st.openrgb_connected = st.openrgb_unresponsive = st.openrgb_service = true;
        lighting_engine.SetPreviewStatus(st);
        flyout.PreviewLightingExpanded(false);
        flyout.OnLightingChanged();
        ok &= flyout.RenderPreview((dir + L"\\flyout-lighting-openrgb-restart-dark.png").c_str(), 144, true);
    }
    // Lian Li's untested devices, off and on
    for (bool on : { false, true }) {
        flyout.PreviewScreenSection();
        lighting_engine.SetPreviewStatus(DemoLianLi(on));
        flyout.PreviewLightingExpanded(true);
        flyout.OnLightingChanged();
        if (!on)
            read("Lighting, Lian Li");
        ok &= flyout.RenderPreview((dir + L"\\flyout-lighting-demo-lian-li" + (on ? L"-on-light.png" : L"-dark.png")).c_str(), 144, !on);
    }
    ok &= key_colors_window::RenderPreviews(dir, read_out);
    if (FILE* f = _wfopen((dir + L"\\screen-reader.txt").c_str(), L"wb")) {
        fputs(read_out.c_str(), f);
        fclose(f);
    }
    return ok ? 0 : 1;
}

/// The sensor helper (memory temperatures and CPU fan), as the tray sees it (read only)
static void MemorySensorReport(FILE* f)
{
    std::wstring problem;
    auto availability = settings::SensorHelperAvailability(&problem);
    Out(f, "\nSensor helper (Memory temperatures and CPU fan): %s; installed: %s\n",
        availability == settings::SensorHelper::Available ? "beside this program, folder administrators-only"
        : availability == settings::SensorHelper::Missing ? "not beside this program (portable)"
                                                          : "beside this program, but its folder can be changed by others",
        settings::MemorySensorsInstalled() ? "yes" : "no");
    if (!problem.empty())
        Out(f, "  why: %s\n", Narrow(problem).c_str());
    if (const settings::FanControl fans = settings::GetFanControl(true); fans.unlocked) {
        static const char* const chosen[] = { "the board decides", "quieter", "cooler" };
        Out(f, "  fan control: unlocked, chosen: %s%s\n    now: %s\n", chosen[fans.profile], fans.other_program ? " (another program set the fans)" : "",
            fans.state.empty() ? "the board runs its fans" : Narrow(fans.state).c_str());
        for (const std::wstring& line : fans.history)
            Out(f, "    %s\n", Narrow(line).c_str());
    } else {
        Out(f, "  fan control: locked\n");
    }
    HANDLE mapping = settings::OpenSensorSection(FILE_MAP_READ);
    if (!mapping) {
        Out(f, "  its block: not there (the helper isn't running)\n");
        return;
    }
    // The whole section from a current helper; only the memory block from one before the fan reading
    memsensors::Section s {};
    bool copied = false;
    size_t size = sizeof(s);
    const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, size);
    if (!view) {
        size = sizeof(memsensors::Block);
        view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, size);
    }
    if (view) {
        MEMORY_BASIC_INFORMATION mbi {};
        if (VirtualQuery(view, &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT && mbi.RegionSize >= size) {
            // A consistent copy, as the stats page takes it: the helper makes the sequence odd
            // while it writes, so the copy counts only when the sequence was the same even
            // number before and after it
            const auto* bytes = static_cast<const uint8_t*>(view);
            for (int attempt = 0; attempt < 4 && !copied; attempt++) {
                s = {};
                uint32_t before = 0, after = 0;
                memcpy(&before, bytes + offsetof(memsensors::Block, sequence), 4);
                MemoryBarrier();
                memcpy(&s, bytes, size);
                MemoryBarrier();
                memcpy(&after, bytes + offsetof(memsensors::Block, sequence), 4);
                copied = before == after && !(before & 1);
                if (!copied)
                    Sleep(1);
            }
        }
        UnmapViewOfFile(view);
    }
    CloseHandle(mapping);
    uint64_t now = GetTickCount64();
    memsensors::Reading r = copied ? memsensors::Validate(s.memory, now) : memsensors::Reading {};
    Out(f, "  its block: %s, status %u, %u module(s), hottest %d C\n", r.valid ? "valid" : "not valid (or stale)",
        unsigned(copied ? s.memory.status : 0), r.count, r.HottestDegrees());
    memsensors::FanReading fans = copied ? memsensors::ValidateFans(s, now) : memsensors::FanReading {};
    {
        bool running = false;
        memsensors::PortReading p = settings::ReadScreenPort(running);
        static const char* const states[] = { "none", "waiting", "resetting", "gave up" };
        if (!p.present)
            Out(f, "  screen USB port reset: %s\n", running ? "none published (a helper from before it)" : "-");
        else
            Out(f, "  screen USB port reset: %s, state %s, case %u, hub kind %u, port %u, %u of %u resets, last result %u (error %lu, "
                   "status 0x%lx)\n",
                p.valid ? "valid" : "not valid (or stale)", states[unsigned(p.state) & 3], unsigned(p.kind), unsigned(p.hub),
                unsigned(p.port), unsigned(p.cycles), unsigned(p.max), unsigned(p.last), static_cast<unsigned long>(p.error),
                static_cast<unsigned long>(p.status));
    }
    if (!fans.present) {
        Out(f, "  fans: none published (a helper from before the fan reading)\n");
        return;
    }
    Out(f, "  fans: %s, status %u, chip %04X at port 0x%04X, %u tachometer(s), CPU fan %d RPM (tachometer %d)\n",
        fans.valid ? "valid" : "not valid (or stale)", unsigned(s.fans.status), unsigned(s.fans.chip), unsigned(s.fans.port),
        fans.count, fans.CpuRpm(), fans.cpu < fans.count ? fans.cpu + 1 : 0);
    for (uint32_t i = 0; i < fans.count; i++) {
        int pct = fans.Percent(uint8_t(i));
        if (fans.rpm[i] == memsensors::no_rpm)
            Out(f, "    #%u: no reading", i + 1);
        else
            Out(f, "    #%u: %u RPM", i + 1, unsigned(fans.rpm[i]));
        if (pct >= 0)
            Out(f, ", control %d %%", pct);
        Out(f, "%s%s\n", i == fans.cpu ? " (CPU fan)" : "", fans.extras && i == fans.pump ? " (pump header)" : "");
    }
    if (!fans.extras) {
        Out(f, "  no fan controls or temperatures (a helper from before them)\n");
        return;
    }
    Out(f, "  temperature inputs: %u, CPU input %d, %d C (registers 0x51 = %02X, 0x0A = %02X)\n", fans.temps,
        fans.cpu_temp < fans.temps ? fans.cpu_temp + 1 : 0, fans.CpuTemperature(), unsigned(fans.temp_enable),
        unsigned(fans.temp_ifsel));
    for (uint32_t i = 0; i < fans.temps; i++) {
        if (fans.temp[i] == memsensors::no_temp)
            Out(f, "    #%u: no reading\n", i + 1);
        else
            Out(f, "    #%u: %d C\n", i + 1, int(fans.temp[i]));
    }
}

/// Says something to the console the self-test was started from, if there is one
static void ConsoleLine(const std::wstring& text)
{
    if (!AttachConsole(ATTACH_PARENT_PROCESS))
        return;
    HANDLE out = GetStdHandle(STD_ERROR_HANDLE);
    std::wstring line = text + L"\r\n";
    DWORD written = 0;
    if (out && out != INVALID_HANDLE_VALUE && !WriteConsoleW(out, line.c_str(), DWORD(line.size()), &written, nullptr)) {
        std::string narrow = Narrow(line);
        WriteFile(out, narrow.data(), DWORD(narrow.size()), &written, nullptr);
    }
    FreeConsole();
}

int RunSelfTest(bool full, const std::wstring& requested_dir, bool from_switch)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    /* Where the report goes: the folder given on the command line, else the log folder
     * (%LOCALAPPDATA%\Lightswitch), else Lightswitch in the user's temp folder. Each through the
     * log's own guarded opener (no following of links planted in the folder). */
    std::vector<std::pair<std::wstring, std::wstring>> places; // base folder, folder below it ("" = the base)
    if (!requested_dir.empty())
        places.push_back({ requested_dir, L"" });
    {
        auto log_dir = OutputDirectory();
        if (auto cut = log_dir.find_last_of(L'\\'); cut != std::wstring::npos)
            places.push_back({ log_dir.substr(0, cut), log_dir.substr(cut + 1) });
    }
    size_t temp_place = places.size(); // (the last place, when there is a temp folder)
    {
        std::wstring temp_dir = SelfTestTempFolder();
        if (auto cut = temp_dir.find_last_of(L'\\'); cut != std::wstring::npos)
            places.push_back({ temp_dir.substr(0, cut), temp_dir.substr(cut + 1) });
    }
    FILE* f = nullptr;
    std::wstring dir, tried;
    bool in_temp = false;
    for (size_t i = 0; i < places.size(); i++) {
        const auto& [base, sub] = places[i];
        f = hdrlog::OpenUserFile(base, sub.empty() ? std::wstring(L"selftest.txt") : sub + L"\\selftest.txt", true);
        dir = sub.empty() ? base : base + L"\\" + sub;
        in_temp = i == temp_place;
        if (f)
            break;
        tried += (tried.empty() ? L"" : L", ") + dir;
    }
    if (!f) {
        const wchar_t* message = TLater(L"The self-test report could not be written (tried %1)."); // lang: %1: one or several folders
        ConsoleLine(lang::Fill(message, { tried }));
        // A message box only when started without the switch (a copy renamed to "selftest" and
        // double-clicked): with --selftest nothing waits for a click
        if (!from_switch) {
            lang::Init(); // (the report is in English, this is for the user)
            MessageBoxW(nullptr, lang::Fill(T(message), { tried }).c_str(), app_ids::product, MB_OK | MB_ICONERROR);
        }
        return 1;
    }
    if (!tried.empty())
        Out(f, "(Written here because %s could not be written to.)\n\n", Narrow(tried).c_str());
    ConsoleLine(L"Self-test report: " + dir + L"\\selftest.txt");

    Out(f, "%ls self test%s\n\n", app_ids::product, full ? " (full: with write test)" : "");
    Out(f, "Windows build: %lu\n", winbuild::Current());
    Out(f, "System dark: %d, taskbar light icons: %d, transparency: %d, high contrast: %d\n", theme::IsSystemDark(),
            theme::TaskbarNeedsLightIcons(), theme::TransparencyEnabled(), theme::IsHighContrast());
    auto accent = theme::GetAccentColors();
    Out(f, "Accent: base #%06X light2 #%06X dark1 #%06X\n", accent.base, accent.light2, accent.dark1);
    auto hdr_state = hdrctl::SystemState();
    Out(f, "HDR status: %s\n\nDisplays:\n", StateName(hdr_state));
    for (const auto& d : hdrctl::ListScreens()) {
        Out(f, "  - %s: hdr=%s internal=%d gdi=%s\n    path=%s\n", Narrow(d.name).c_str(), StateName(d.state),
                d.internal, Narrow(d.gdi_device_name).c_str(), Narrow(d.monitor_device_path).c_str());
        if (auto nits = hdrctl::ReadSdrWhite(d.id))
            Out(f, "    SDR white level: %.1f nits\n", *nits);
    }
    fflush(f);

    DumpDDC(f, full);
    fflush(f);

    auto start = std::chrono::steady_clock::now();
    brightness::Service service(nullptr, WM_NULL);
    bool ready = WaitReady(service, 20000);
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    Out(f, "\nBrightness service ready: %d (%lld ms)\n", ready, static_cast<long long>(elapsed.count()));
    DumpState(f, service);
    fflush(f);

    if (full) {
        // Write test: set every display to its current value (through the percent scale, so the
        // value can move by a step)
        Out(f, "\nWrite test (re-applying current values):\n");
        for (const auto& s : service.GetState()) {
            for (auto kind : { brightness::Kind::Backlight, brightness::Kind::SdrContent }) {
                const auto& c = s.Of(kind);
                if (c.method != brightness::Method::None && c.percent)
                    service.SetBrightness(s.key, kind, *c.percent);
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
        service.Refresh(false);
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        DumpState(f, service);
        fflush(f);
    }

    // Flyout previews
    Flyout::Callbacks callbacks;
    lighting::Engine lighting_engine(nullptr, 0, false);
    audio::Service audio_service(nullptr, WM_NULL); // (reads only)
    Flyout flyout(service, &lighting_engine, &audio_service, callbacks);
    flyout.SetHdrState(hdr_state, false);
    flyout.OnBrightnessChanged();
    bool dark_ok = flyout.RenderPreview((dir + L"\\selftest-flyout-dark.png").c_str(), 144, true);
    bool light_ok = flyout.RenderPreview((dir + L"\\selftest-flyout-light.png").c_str(), 144, false);
    Out(f, "\nPreview rendering: dark=%d light=%d\n", dark_ok, light_ok);

    // Lighting (read-only: nothing is sent to devices)
    std::this_thread::sleep_for(std::chrono::milliseconds(5000));
    {
        Out(f, "\nLighting drivers:\n");
        {
            int busy = 0;
            for (int i = 0; i < 5; i++) {
                busy += RazerChroma::DeviceLockBusy() ? 1 : 0;
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
            }
            Out(f, "  Razer device lock (shared by Synapse and OpenRGB): busy %d of 5 checks\n", busy);
        }
        {
            // Monitors as the NVIDIA driver sees them (the DDC/CI route for monitor lighting)
            Out(f, "  NVIDIA DDC/CI: %s\n", nvddc::Available() ? "available" : "not available");
            for (const auto& d : nvddc::List())
                Out(f, "    display '%s' (%s) output 0x%x%s\n", Narrow(d.name).c_str(), d.edid_id.c_str(), d.output,
                        d.active ? "" : " (not on the desktop)");
        }
        OutText(f, LightingReport(lighting_engine));
        flyout.OnLightingChanged();
        flyout.SetTab(Flyout::kLightingTab);
        bool ok = flyout.RenderPreview((dir + L"\\selftest-lighting-dark.png").c_str(), 144, true);
        ok &= flyout.RenderPreview((dir + L"\\selftest-lighting-light.png").c_str(), 144, false);
        flyout.SetTab(Flyout::kDisplayTab);
        Out(f, "  Lighting preview rendering: %d\n", ok);
    }
    fflush(f);

    // Show the real flyout near the bottom right of the primary monitor and capture it
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(MonitorFromPoint(POINT { 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
    RECT anchor = { mi.rcWork.right - 200, mi.rcWork.bottom + 4, mi.rcWork.right - 180, mi.rcWork.bottom + 24 };
    flyout.Show(anchor);
    PumpMessages(1200);
    RECT wr = {};
    GetWindowRect(flyout.GetHwnd(), &wr);
    // (Where it went, not what the screen showed: nothing is captured from the screen)
    Out(f, "Live flyout: visible=%d rect=(%ld,%ld)-(%ld,%ld) dpi=%u\n", flyout.IsVisible(), wr.left, wr.top, wr.right, wr.bottom,
        GetDpiForWindow(flyout.GetHwnd()));
    flyout.Hide();

    // Give the lighting engine time to connect to OpenRGB and finish detection, then include the log
    std::this_thread::sleep_for(std::chrono::milliseconds(15000));
    {
        auto st = lighting_engine.GetStatus();
        size_t zones = 0;
        for (const auto& d : st.devices)
            zones += d.zones.size();
        Out(f, "\nLighting after 15 s more: OpenRGB %s, %zu devices, %zu zones\n", Narrow(st.openrgb_status).c_str(),
                st.devices.size(), zones);
        OutText(f, LightingReport(lighting_engine));
    }
    MemorySensorReport(f);
    Out(f, "\n----- %s -----\n", Narrow(hdrlog::Path()).c_str());
    // Opened without following a link: one planted in its place is not read (the log itself
    // never is one, see hdrlog::OpenUserFile)
    HANDLE log = CreateFileW(hdrlog::Path().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    BY_HANDLE_FILE_INFORMATION log_info {};
    if (log != INVALID_HANDLE_VALUE && (!GetFileInformationByHandle(log, &log_info) || (log_info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))) {
        CloseHandle(log);
        log = INVALID_HANDLE_VALUE;
        Out(f, "(the log is not a plain file: not copied)\n");
    } else if (log != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER size {};
        if (!GetFileSizeEx(log, &size) || size.QuadPart < 0)
            size.QuadPart = 0;
        // Last 200 KB is plenty
        LONGLONG start = size.QuadPart > 200 * 1024 ? size.QuadPart - 200 * 1024 : 0;
        LARGE_INTEGER pos;
        pos.QuadPart = start;
        SetFilePointerEx(log, pos, nullptr, FILE_BEGIN);
        std::string buf(static_cast<size_t>(size.QuadPart - start), 0);
        DWORD read = 0;
        ReadFile(log, buf.data(), static_cast<DWORD>(buf.size()), &read, nullptr);
        CloseHandle(log);
        buf.resize(read);
        // Whole lines only (the first may be cut), each through the filter
        if (start > 0) {
            size_t nl = buf.find('\n');
            buf.erase(0, nl == std::string::npos ? buf.size() : nl + 1);
        }
        OutText(f, buf);
    } else {
        Out(f, "(no log file: the program has not run on this account yet)\n");
    }

    Out(f, "\nDone.\n");
    fclose(f);
    CoUninitialize();
    // 2: written, but to the temp folder (the tray opens it there)
    return in_temp ? 2 : 0;
}

std::wstring SelfTestTempFolder()
{
    wchar_t temp[MAX_PATH + 1] = {};
    DWORD n = GetTempPathW(MAX_PATH + 1, temp);
    std::wstring t(temp, n <= MAX_PATH ? n : 0);
    while (!t.empty() && t.back() == L'\\')
        t.pop_back();
    return t.empty() ? t : t + L"\\" + app_ids::product;
}
