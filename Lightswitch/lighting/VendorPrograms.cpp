// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "VendorPrograms.hpp"
#include "../Lang.hpp"

#include <cwctype>

namespace vendor_programs {

static std::wstring Lower(std::wstring s)
{
    for (auto& c : s)
        c = static_cast<wchar_t>(towlower(c));
    return s;
}

static bool Same(const std::wstring& a, const wchar_t* b)
{
    return Lower(a) == Lower(b);
}

/* The programs, with the file and service names they are known to run under. A program that
 * isn't found under any of these simply isn't mentioned: this only ever helps. A name is listed
 * only where it was seen or its maker documents it. What is shown is marked with TLater: T() where
 * it is shown. */
const std::vector<Program>& Table()
{
    static const std::vector<Program> table = {
        { L"Corsair iCUE", TLater(L"Corsair devices, and Corsair memory and coolers"),
          TLater(L"Quit iCUE from its tray icon (or turn off its control of those devices), then press Rescan."),
          { L"iCUE.exe", L"Corsair.Service.exe", L"iCUEDevicePluginHost.exe" },
          { { L"CorsairService", L"CorsairService", nullptr }, { L"CorsairLLAService", L"CorsairLLAService", nullptr } }, nullptr,
          { L"corsair" }, false, false, false, nullptr, Home::None, nullptr },
        { L"ASUS Armoury Crate", TLater(L"ASUS motherboard, graphics card and memory lighting, and ROG devices"),
          TLater(L"Turn its lighting (Aura Sync) off, or quit Armoury Crate and its LightingService, then press Rescan."),
          { L"ArmouryCrate.exe", L"ArmouryCrate.Service.exe", L"LightingService.exe", L"AuraWallpaperService.exe" },
          { { L"LightingService", L"LightingService", nullptr }, { L"ArmouryCrateService", L"ArmouryCrateService", nullptr } },
          nullptr, { L"asus", L"rog ", L"aura" }, true, false, false, nullptr, Home::None, nullptr },
        { L"MSI Center / Mystic Light", TLater(L"MSI motherboard, graphics card and memory lighting"),
          TLater(L"Remove or turn off Mystic Light in MSI Center (or quit it), then press Rescan."),
          { L"MSI Center.exe", L"MSI.CentralServer.exe", L"MysticLight.exe", L"MysticLight2.exe", L"LEDKeeper2.exe" },
          { { L"Mystic_Light_Service", L"Mystic_Light_Service", nullptr }, { L"MSI_Central_Service", L"MSI_Central_Service", nullptr },
            { L"MSI_Center_Service", L"MSI_Center_Service", nullptr } },
          nullptr, { L"msi", L"mystic" }, true, false, false, nullptr, Home::None, nullptr },
        { L"GIGABYTE Control Center / RGB Fusion", TLater(L"GIGABYTE and AORUS motherboard, graphics card and memory lighting"),
          TLater(L"Turn off RGB Fusion in GIGABYTE Control Center (or quit it), then press Rescan."),
          { L"GigabyteControlCenter.exe", L"RGBFusion.exe", L"RGBFusion2.exe", L"AorusEngine.exe" }, {}, nullptr,
          { L"gigabyte", L"aorus" }, true, false, false, nullptr, Home::None, nullptr },
        // (its file name isn't known for certain: any with "polychrome" in it)
        { L"ASRock Polychrome RGB", TLater(L"ASRock motherboard lighting"), TLater(L"Quit Polychrome RGB, then press Rescan."), {}, {},
          L"polychrome", { L"asrock" }, true, false, false, nullptr, Home::None, nullptr },
        { L"Razer Synapse", TLater(L"Razer keyboards, mice, mats and headsets"),
          // lang: in quotes: the start of the option's text in Lighting setup
          TLater(L"Synapse also controls these devices. In Lighting setup, turn off “Drive Razer devices directly”, or quit Synapse."),
          { L"Razer Synapse 3.exe", L"Razer Synapse Service.exe", L"RazerAppEngine.exe", L"RzSynapse.exe", L"Razer Central.exe" },
          { { L"Razer Synapse Service", L"Razer Synapse Service", nullptr } }, nullptr, { L"razer" }, false, false, false, nullptr,
          Home::None, nullptr },
        { L"Logitech G HUB", TLater(L"Logitech keyboards, mice and headsets"),
          TLater(L"Quit G HUB (or turn its lighting off for those devices), then press Rescan."),
          { L"lghub.exe", L"lghub_agent.exe", L"lghub_system_tray.exe" },
          { { L"LGHUBUpdaterService", L"LGHUBUpdaterService", nullptr } }, nullptr, { L"logitech" }, false, false, false, nullptr,
          Home::None, nullptr },
        { L"SteelSeries GG", TLater(L"SteelSeries keyboards, mice and headsets"),
          TLater(L"Quit SteelSeries GG (or its Engine/Prism lighting), then press Rescan."),
          { L"SteelSeriesGG.exe", L"SteelSeriesGGClient.exe", L"SteelSeriesEngine.exe", L"SteelSeriesPrism.exe" }, {}, nullptr,
          { L"steelseries" }, false, false, false, nullptr, Home::None, nullptr },
        { L"NZXT CAM", TLater(L"NZXT coolers, fans, hubs and cases"), TLater(L"Quit NZXT CAM, then press Rescan."),
          { L"NZXT CAM.exe", L"NZXT.CAM.exe" }, {}, nullptr, { L"nzxt", L"kraken" }, false, false, false, nullptr, Home::None,
          nullptr },
        /* L-Connect 3: its window, and two services that run whether the window is open or not
         * (the watcher starts the other again when it stops: stopped first) */
        { L"Lian Li L-Connect", TLater(L"Lian Li fans, Strimers and the Universal Screen"), nullptr,
          { L"L-Connect 3.exe", L"L-Connect Editor.exe", L"L-Connect ScreenAnimationEditor.exe", L"L-Connect Smart Media Search.exe" },
          { { L"LConnectServiceWatcher", L"L-Connect Service Watcher", L"L-Connect-Service-Watcher.exe" },
            { L"LConnectService", L"L-Connect Service", L"L-Connect-Service.exe" } },
          nullptr, { L"lian li", L"strimer", L"universal screen", L"uni fan" }, false, false, true,
          TLater(L"Closing L-Connect also stops its fan and pump curves until it runs again."), Home::ProgramFiles,
          L"Lian-Li\\L-Connect 3" },
        /* Other L-Connect versions, whose file names aren't known for certain: any with "l-connect "
         * in it, as advice only (never closed), and not next to L-Connect 3 found above */
        { L"Lian Li L-Connect", TLater(L"Lian Li fans, Strimers and the Universal Screen"), TLater(L"Quit L-Connect, then press Rescan."), {}, {},
          L"l-connect ", { L"lian li", L"strimer", L"universal screen", L"uni fan" }, false, false, false, nullptr, Home::None,
          nullptr },
        { L"Alienware Command Center", TLater(L"Alienware monitor and PC lighting"),
          TLater(L"Turn its lighting (AlienFX) off for those devices, or quit it, then press Rescan."),
          { L"AWCC.exe", L"AWCC.Background.Server.exe" }, { { L"AWCCService", L"AWCCService", nullptr } }, nullptr,
          { L"alienware", L"aw3", L"aw2" }, false, false, false, nullptr, Home::None, nullptr },
        /* SignalRGB: its window, and since its 2025 versions a background service that talks to the
         * devices (docs.signalrgb.com, "SignalRgbService"). The service's short name is written both
         * ways in what its maker publishes, so both are listed; only one that Windows really has, and
         * that starts this file from this folder, is ever stopped. */
        // lang: "any RGB device it supports" follows "SignalRGB is running and may control"
        { L"SignalRGB", TLater(L"any RGB device it supports"), nullptr, { L"SignalRgb.exe", L"SignalRgbLauncher.exe" },
          { { L"SignalRgbService", L"SignalRGB service", L"SignalRgbService.exe", L"WhirlwindFX\\SignalRgb", true },
            { L"SignalRgb.Service", L"SignalRGB service", L"SignalRgbService.exe", L"WhirlwindFX\\SignalRgb", true } },
          nullptr, {}, false, true, true, nullptr, Home::LocalAppData, L"VortxEngine" },
    };
    return table;
}

bool Match::HasWindow() const
{
    for (const auto& f : found)
        if (f.kind == Kind::Window)
            return true;
    return false;
}

std::vector<Match> Find(const std::vector<Process>& processes, const std::vector<std::wstring>& services)
{
    std::vector<Match> result;
    const auto& table = Table();
    for (size_t p = 0; p < table.size(); p++) {
        const Program& program = table[p];
        Match m;
        m.program = p;
        for (const auto& proc : processes) {
            if (!proc.own_session)
                continue;
            for (size_t i = 0; i < program.windows.size(); i++)
                if (Same(proc.exe, program.windows[i]))
                    m.found.push_back({ Kind::Window, i, program.windows[i], proc.pid });
            if (program.part_of_name && Lower(proc.exe).find(program.part_of_name) != std::wstring::npos)
                m.found.push_back({ Kind::Window, SIZE_MAX, proc.exe, proc.pid });
        }
        bool window = m.HasWindow();
        for (size_t i = 0; i < program.services.size(); i++)
            for (const auto& s : services)
                if ((window || !program.services[i].with_window) && Same(s, program.services[i].name)) {
                    m.found.push_back({ Kind::Service, i, program.services[i].display, 0 });
                    break;
                }
        // (a program found already under the same name, by another of its entries, is said once)
        bool again = false;
        for (const auto& r : result)
            again |= std::wstring(table[r.program].name) == program.name;
        if (!m.found.empty() && !again)
            result.push_back(std::move(m));
    }
    return result;
}

bool Plain(const wchar_t* text)
{
    if (!text || !*text)
        return false;
    for (const wchar_t* c = text; *c; c++)
        if (!((*c >= L'a' && *c <= L'z') || (*c >= L'A' && *c <= L'Z') || (*c >= L'0' && *c <= L'9') || *c == L' ' || *c == L'-'
              || *c == L'.' || *c == L'_'))
            return false;
    return true;
}

bool InFolder(std::wstring path, const std::wstring& folder)
{
    if (path.size() >= 2 && path.front() == L'"') {
        size_t end = path.find(L'"', 1);
        if (end == std::wstring::npos)
            return false;
        path = path.substr(1, end - 1);
    }
    // (Windows may give a path in its long form)
    if (path.rfind(L"\\\\?\\", 0) == 0)
        path.erase(0, 4);
    if (folder.empty() || folder.back() == L'\\' || path.find(L"..") != std::wstring::npos || path.find(L'/') != std::wstring::npos)
        return false;
    std::wstring prefix = Lower(folder) + L"\\";
    std::wstring p = Lower(path);
    return p.size() > prefix.size() && p.compare(0, prefix.size(), prefix) == 0;
}

// The folder: a drive's full path ("C:\..."), nothing cmd.exe would read as more than a name
static bool UsableFolder(const std::wstring& system_dir)
{
    if (system_dir.size() < 4 || system_dir.size() > 200 || system_dir[1] != L':' || system_dir[2] != L'\\'
        || system_dir.back() == L'\\' || system_dir.back() == L'/')
        return false;
    for (wchar_t c : system_dir)
        if (c < 0x20 || c == L'"' || c == L'&' || c == L'|' || c == L'<' || c == L'>' || c == L'^' || c == L'%' || c == L'!')
            return false;
    return true;
}

// One process by its id, only while that id is still `exe` in `in_session`
static std::wstring Process(uint32_t pid, const wchar_t* exe, uint32_t in_session)
{
    return L" /PID " + std::to_wstring(pid) + L" /FI \"IMAGENAME eq " + exe + L"\" /FI \"SESSION eq " + std::to_wstring(in_session)
        + L"\"";
}

std::wstring StopCommand(const std::wstring& system_dir, const std::vector<Ref>& windows, const std::vector<Ref>& services,
                         uint32_t session)
{
    if (!UsableFolder(system_dir))
        return {};
    const auto& table = Table();
    auto tool = [&](const wchar_t* exe) { return L"\"" + system_dir + L"\\" + exe + L"\""; };
    auto process = Process;

    std::vector<std::wstring> steps;
    // Windows: asked to close, then, 5 s later, ended
    std::vector<std::wstring> asks, ends;
    for (const Ref& r : windows) {
        if (r.program >= table.size() || r.index >= table[r.program].windows.size() || r.pid == 0)
            return {};
        const wchar_t* exe = table[r.program].windows[r.index];
        if (!Plain(exe))
            return {};
        asks.push_back(tool(L"taskkill.exe") + process(r.pid, exe, session) + L" >nul 2>&1");
        ends.push_back(tool(L"taskkill.exe") + L" /F" + process(r.pid, exe, session) + L" >nul 2>&1");
    }
    if (!asks.empty()) {
        steps.insert(steps.end(), asks.begin(), asks.end());
        steps.push_back(tool(L"timeout.exe") + L" /t 5 /nobreak >nul");
        steps.insert(steps.end(), ends.begin(), ends.end());
    }
    // Services in the table's order (a watcher before what it watches), a moment between two
    std::vector<std::wstring> service_ends;
    bool stopped_one = false;
    for (size_t p = 0; p < table.size(); p++)
        for (size_t i = 0; i < table[p].services.size(); i++) {
            const Ref* wanted = nullptr;
            for (const Ref& r : services) {
                if (r.program >= table.size() || r.index >= table[r.program].services.size())
                    return {};
                if (r.program == p && r.index == i)
                    wanted = &r;
            }
            if (!wanted)
                continue;
            const Service& s = table[p].services[i];
            if (!Plain(s.name) || (s.image && !Plain(s.image)))
                return {};
            // (so that a watcher is gone before what it watches stops)
            if (stopped_one)
                steps.push_back(tool(L"timeout.exe") + L" /t 2 /nobreak >nul");
            steps.push_back(tool(L"sc.exe") + L" stop \"" + s.name + L"\" >nul");
            stopped_one = true;
            // (services run in session 0; one that has stopped has no process left to match)
            if (s.image && wanted->pid)
                service_ends.push_back(tool(L"taskkill.exe") + L" /F" + process(wanted->pid, s.image, 0) + L" >nul 2>&1");
        }
    // A service whose process still runs 3 s after its stop is hung: that process is ended
    if (!service_ends.empty()) {
        steps.push_back(tool(L"timeout.exe") + L" /t 3 /nobreak >nul");
        steps.insert(steps.end(), service_ends.begin(), service_ends.end());
    }
    if (steps.empty())
        return {};
    std::wstring command = L"/d /c \"";
    for (size_t i = 0; i < steps.size(); i++)
        command += (i ? L" & " : L"") + steps[i];
    return command + L"\"";
}

std::wstring RestartCommand(const std::wstring& system_dir, const wchar_t* service)
{
    if (!UsableFolder(system_dir) || !Plain(service))
        return {};
    auto tool = [&](const wchar_t* exe) { return L"\"" + system_dir + L"\\" + exe + L"\""; };
    // The process that holds the service when the line gets there, with the processes it started
    // (a service run through a wrapper program has OpenRGB.exe as the wrapper's child); none once
    // the service has stopped
    std::wstring end = L" /T /FI \"SERVICES eq " + std::wstring(service) + L"\"";
    return L"/d /c \"" + tool(L"sc.exe") + L" stop \"" + service + L"\" & " + tool(L"timeout.exe") + L" /t 3 /nobreak >nul & "
        + tool(L"taskkill.exe") + L" /F" + end + L" >nul 2>&1 & " + tool(L"timeout.exe") + L" /t 2 /nobreak >nul & " + tool(L"sc.exe")
        + L" start \"" + service + L"\"\"";
}

} // namespace vendor_programs
