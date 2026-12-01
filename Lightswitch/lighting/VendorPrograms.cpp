// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "VendorPrograms.hpp"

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
 * only where it was seen or its maker documents it. */
const std::vector<Program>& Table()
{
    static const std::vector<Program> table = {
        { L"Corsair iCUE", L"Corsair devices, and Corsair memory and coolers",
          L"Quit iCUE from its tray icon (or turn off its control of those devices), then press Rescan.",
          { L"iCUE.exe", L"Corsair.Service.exe", L"iCUEDevicePluginHost.exe" },
          { { L"CorsairService", L"CorsairService", nullptr }, { L"CorsairLLAService", L"CorsairLLAService", nullptr } }, nullptr,
          { L"corsair" }, false, false, false, nullptr },
        { L"ASUS Armoury Crate", L"ASUS motherboard, graphics card and memory lighting, and ROG devices",
          L"Turn its lighting (Aura Sync) off, or quit Armoury Crate and its LightingService, then press Rescan.",
          { L"ArmouryCrate.exe", L"ArmouryCrate.Service.exe", L"LightingService.exe", L"AuraWallpaperService.exe" },
          { { L"LightingService", L"LightingService", nullptr }, { L"ArmouryCrateService", L"ArmouryCrateService", nullptr } },
          nullptr, { L"asus", L"rog ", L"aura" }, true, false, false, nullptr },
        { L"MSI Center / Mystic Light", L"MSI motherboard, graphics card and memory lighting",
          L"Remove or turn off Mystic Light in MSI Center (or quit it), then press Rescan.",
          { L"MSI Center.exe", L"MSI.CentralServer.exe", L"MysticLight.exe", L"MysticLight2.exe", L"LEDKeeper2.exe" },
          { { L"Mystic_Light_Service", L"Mystic_Light_Service", nullptr }, { L"MSI_Central_Service", L"MSI_Central_Service", nullptr },
            { L"MSI_Center_Service", L"MSI_Center_Service", nullptr } },
          nullptr, { L"msi", L"mystic" }, true, false, false, nullptr },
        { L"GIGABYTE Control Center / RGB Fusion", L"GIGABYTE and AORUS motherboard, graphics card and memory lighting",
          L"Turn off RGB Fusion in GIGABYTE Control Center (or quit it), then press Rescan.",
          { L"GCC.exe", L"GigabyteControlCenter.exe", L"RGBFusion.exe", L"RGBFusion2.exe", L"AorusEngine.exe" }, {}, nullptr,
          { L"gigabyte", L"aorus" }, true, false, false, nullptr },
        // (its file name isn't known for certain: any with "polychrome" in it)
        { L"ASRock Polychrome RGB", L"ASRock motherboard lighting", L"Quit Polychrome RGB, then press Rescan.", {}, {},
          L"polychrome", { L"asrock" }, true, false, false, nullptr },
        { L"Razer Synapse", L"Razer keyboards, mice, mats and headsets",
          L"Synapse also repaints its devices; switch Razer to Synapse's Chroma SDK in Lighting setup, or quit Synapse.",
          { L"Razer Synapse 3.exe", L"Razer Synapse Service.exe", L"RazerAppEngine.exe", L"RzSynapse.exe", L"Razer Central.exe" },
          { { L"Razer Synapse Service", L"Razer Synapse Service", nullptr } }, nullptr, { L"razer" }, false, false, false, nullptr },
        { L"Logitech G HUB", L"Logitech keyboards, mice and headsets",
          L"Quit G HUB (or turn its lighting off for those devices), then press Rescan.",
          { L"lghub.exe", L"lghub_agent.exe", L"lghub_system_tray.exe" },
          { { L"LGHUBUpdaterService", L"LGHUBUpdaterService", nullptr } }, nullptr, { L"logitech" }, false, false, false, nullptr },
        { L"SteelSeries GG", L"SteelSeries keyboards, mice and headsets",
          L"Quit SteelSeries GG (or its Engine/Prism lighting), then press Rescan.",
          { L"SteelSeriesGG.exe", L"SteelSeriesGGClient.exe", L"SteelSeriesEngine.exe", L"SteelSeriesPrism.exe" }, {}, nullptr,
          { L"steelseries" }, false, false, false, nullptr },
        { L"NZXT CAM", L"NZXT coolers, fans, hubs and cases", L"Quit NZXT CAM, then press Rescan.",
          { L"NZXT CAM.exe", L"NZXT.CAM.exe" }, {}, nullptr, { L"nzxt", L"kraken" }, false, false, false, nullptr },
        /* L-Connect 3: its window, and two services that run whether the window is open or not
         * (the watcher starts the other again when it stops: stopped first) */
        { L"Lian Li L-Connect", L"Lian Li fans, Strimers and the Universal Screen", nullptr,
          { L"L-Connect 3.exe", L"L-Connect Editor.exe", L"L-Connect ScreenAnimationEditor.exe", L"L-Connect Smart Media Search.exe" },
          { { L"LConnectServiceWatcher", L"L-Connect Service Watcher", L"L-Connect-Service-Watcher.exe" },
            { L"LConnectService", L"L-Connect Service", L"L-Connect-Service.exe" } },
          nullptr, { L"lian li", L"strimer", L"universal screen", L"uni fan" }, false, false, true,
          L"Fans keep the speed they have now until L-Connect runs again." },
        { L"Alienware Command Center", L"Alienware monitor and PC lighting",
          L"Turn its lighting (AlienFX) off for those devices, or quit it, then press Rescan.",
          { L"AWCC.exe", L"AWCC.Background.Server.exe" }, { { L"AWCCService", L"AWCCService", nullptr } }, nullptr,
          { L"alienware", L"aw3", L"aw2" }, false, false, false, nullptr },
        { L"SignalRGB", L"any RGB device it supports", nullptr, { L"SignalRgb.exe", L"SignalRgbLauncher.exe" }, {}, nullptr, {}, false,
          true, true, nullptr },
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
        for (size_t i = 0; i < program.services.size(); i++)
            for (const auto& s : services)
                if (Same(s, program.services[i].name)) {
                    m.found.push_back({ Kind::Service, i, program.services[i].display, 0 });
                    break;
                }
        if (!m.found.empty())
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

std::wstring StopCommand(const std::wstring& system_dir, const std::vector<Ref>& windows, const std::vector<Ref>& services)
{
    // The folder: a drive's path, nothing cmd.exe would read as more than a name
    if (system_dir.size() < 3 || system_dir.size() > 200 || system_dir[1] != L':' || system_dir.back() == L'\\')
        return {};
    for (wchar_t c : system_dir)
        if (c < 0x20 || c == L'"' || c == L'&' || c == L'|' || c == L'<' || c == L'>' || c == L'^' || c == L'%' || c == L'!')
            return {};
    const auto& table = Table();
    auto tool = [&](const wchar_t* exe) { return L"\"" + system_dir + L"\\" + exe + L"\""; };
    auto quoted = [](const wchar_t* name) { return std::wstring(L"\"") + name + L"\""; };

    std::vector<std::wstring> steps;
    // Windows: asked to close, then, 5 s later, ended
    std::wstring images;
    for (const Ref& r : windows) {
        if (r.program >= table.size() || r.index >= table[r.program].windows.size())
            return {};
        const wchar_t* exe = table[r.program].windows[r.index];
        if (!Plain(exe))
            return {};
        images += L" /IM " + quoted(exe);
    }
    if (!images.empty()) {
        steps.push_back(tool(L"taskkill.exe") + images + L" >nul 2>&1");
        steps.push_back(tool(L"timeout.exe") + L" /t 5 /nobreak >nul");
        steps.push_back(tool(L"taskkill.exe") + L" /F" + images + L" >nul 2>&1");
    }
    // Services in the table's order (a watcher before what it watches), a moment between two
    std::wstring service_images;
    bool stopped_one = false;
    for (size_t p = 0; p < table.size(); p++)
        for (size_t i = 0; i < table[p].services.size(); i++) {
            bool wanted = false;
            for (const Ref& r : services) {
                if (r.program >= table.size() || r.index >= table[r.program].services.size())
                    return {};
                wanted |= r.program == p && r.index == i;
            }
            if (!wanted)
                continue;
            const Service& s = table[p].services[i];
            if (!Plain(s.name) || (s.image && !Plain(s.image)))
                return {};
            // (so that a watcher is gone before what it watches stops)
            if (stopped_one)
                steps.push_back(tool(L"timeout.exe") + L" /t 2 /nobreak >nul");
            steps.push_back(tool(L"sc.exe") + L" stop " + quoted(s.name) + L" >nul");
            stopped_one = true;
            if (s.image)
                service_images += L" /IM " + quoted(s.image);
        }
    // A service that has not stopped by now is hung: its program is ended
    if (!service_images.empty()) {
        steps.push_back(tool(L"timeout.exe") + L" /t 3 /nobreak >nul");
        steps.push_back(tool(L"taskkill.exe") + L" /F" + service_images + L" >nul 2>&1");
    }
    if (steps.empty())
        return {};
    std::wstring command = L"/d /c \"";
    for (size_t i = 0; i < steps.size(); i++)
        command += (i ? L" & " : L"") + steps[i];
    return command + L"\"";
}

} // namespace vendor_programs
