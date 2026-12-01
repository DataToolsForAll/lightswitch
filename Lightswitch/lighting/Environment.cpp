// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Environment.hpp"

#include "WinSdk.h"
#include "Log.hpp"

#include <setupapi.h>
#include <cfgmgr32.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <set>

namespace environment {

static std::wstring Lower(std::wstring s)
{
    for (auto& c : s)
        c = static_cast<wchar_t>(towlower(c));
    return s;
}

namespace {
struct Known
{
    const wchar_t* name;
    const wchar_t* holds;
    const wchar_t* advice;
    std::vector<const wchar_t*> processes; ///< exe names, lower case; "*word" matches a part of the name
    std::vector<const wchar_t*> services;  ///< service names, lower case
    std::vector<const wchar_t*> brands;
    bool board_suite;
    bool everything;
};
} // namespace

/* The programs, with the process and service names they are known to run under. A program
 * that isn't found under any of these simply isn't mentioned: this only ever helps. */
static const std::vector<Known>& Table()
{
    static const std::vector<Known> table = {
        { L"Corsair iCUE", L"Corsair devices, and Corsair memory and coolers",
          L"Quit iCUE from its tray icon (or turn off its control of those devices), then press Rescan.",
          { L"icue.exe", L"corsair.service.exe", L"icuedevicepluginhost.exe" }, { L"corsairservice", L"corsairllaservice" },
          { L"corsair" }, false, false },
        { L"ASUS Armoury Crate", L"ASUS motherboard, graphics card and memory lighting, and ROG devices",
          L"Turn its lighting (Aura Sync) off, or quit Armoury Crate and its LightingService, then press Rescan.",
          { L"armourycrate.exe", L"armourycrate.service.exe", L"lightingservice.exe", L"aurawallpaperservice.exe" },
          { L"lightingservice", L"armourycrateservice" }, { L"asus", L"rog ", L"aura" }, true, false },
        { L"MSI Center / Mystic Light", L"MSI motherboard, graphics card and memory lighting",
          L"Remove or turn off Mystic Light in MSI Center (or quit it), then press Rescan.",
          { L"msi center.exe", L"msi.centralserver.exe", L"mysticlight.exe", L"mysticlight2.exe", L"ledkeeper2.exe" },
          { L"mystic_light_service", L"msi_central_service", L"msi_center_service" }, { L"msi", L"mystic" }, true, false },
        { L"GIGABYTE Control Center / RGB Fusion", L"GIGABYTE and AORUS motherboard, graphics card and memory lighting",
          L"Turn off RGB Fusion in GIGABYTE Control Center (or quit it), then press Rescan.",
          { L"gcc.exe", L"gigabytecontrolcenter.exe", L"rgbfusion.exe", L"rgbfusion2.exe", L"aorusengine.exe" }, {},
          { L"gigabyte", L"aorus" }, true, false },
        { L"ASRock Polychrome RGB", L"ASRock motherboard lighting", L"Quit Polychrome RGB, then press Rescan.",
          { L"*polychrome" }, {}, { L"asrock" }, true, false },
        { L"Razer Synapse", L"Razer keyboards, mice, mats and headsets",
          L"Lightswitch drives Razer devices itself and keeps Synapse's lighting out of the way. If one keeps going back "
          L"to Synapse's effect, turn its lighting off in Synapse.",
          { L"razer synapse 3.exe", L"razer synapse service.exe", L"razerappengine.exe", L"rzsynapse.exe", L"razer central.exe" },
          { L"razer synapse service" }, { L"razer" }, false, false },
        { L"Logitech G HUB", L"Logitech keyboards, mice and headsets",
          L"Quit G HUB (or turn its lighting off for those devices), then press Rescan.",
          { L"lghub.exe", L"lghub_agent.exe", L"lghub_system_tray.exe" }, { L"lghubupdaterservice" }, { L"logitech" }, false, false },
        { L"SteelSeries GG", L"SteelSeries keyboards, mice and headsets",
          L"Quit SteelSeries GG (or its Engine/Prism lighting), then press Rescan.",
          { L"steelseriesgg.exe", L"steelseriesggclient.exe", L"steelseriesengine.exe", L"steelseriesprism.exe" }, {},
          { L"steelseries" }, false, false },
        { L"NZXT CAM", L"NZXT coolers, fans, hubs and cases", L"Quit NZXT CAM, then press Rescan.",
          { L"nzxt cam.exe", L"nzxt.cam.exe" }, {}, { L"nzxt", L"kraken" }, false, false },
        { L"Lian Li L-Connect", L"Lian Li fans, Strimers and the Universal Screen",
          L"Quit L-Connect (it keeps the wireless dongle and the screen to itself), then press Rescan.",
          { L"*l-connect", L"*lconnect" }, {}, { L"lian li", L"strimer", L"universal screen", L"uni fan" }, false, false },
        { L"Alienware Command Center", L"Alienware monitor and PC lighting",
          L"Turn its lighting (AlienFX) off for those devices, or quit it, then press Rescan.",
          { L"awcc.exe", L"awcc.background.server.exe" }, { L"awccservice" }, { L"alienware", L"aw3", L"aw2" }, false, false },
        { L"SignalRGB", L"any RGB device it supports", L"Quit SignalRGB, or remove the devices from it, then press Rescan.",
          { L"signalrgb.exe", L"signalrgblauncher.exe" }, {}, {}, false, true },
    };
    return table;
}

std::vector<VendorApp> FindVendorApps()
{
    std::set<std::wstring> processes, services;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe = { sizeof(pe) };
        for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
            processes.insert(Lower(pe.szExeFile));
        CloseHandle(snap);
    }
    if (SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE)) {
        DWORD needed = 0, count = 0, resume = 0;
        EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_ACTIVE, nullptr, 0, &needed, &count, &resume,
                              nullptr);
        if (needed > 0 && needed < 8 * 1024 * 1024) {
            std::vector<BYTE> buf(needed);
            resume = 0;
            if (EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_ACTIVE, buf.data(), DWORD(buf.size()),
                                      &needed, &count, &resume, nullptr)) {
                auto* list = reinterpret_cast<ENUM_SERVICE_STATUS_PROCESSW*>(buf.data());
                for (DWORD i = 0; i < count; i++)
                    services.insert(Lower(list[i].lpServiceName));
            }
        }
        CloseServiceHandle(scm);
    }
    std::vector<VendorApp> result;
    for (const Known& k : Table()) {
        std::wstring found;
        for (const wchar_t* p : k.processes) {
            if (p[0] == L'*') {
                for (const auto& name : processes)
                    if (name.find(p + 1) != std::wstring::npos) {
                        found = name;
                        break;
                    }
            } else if (processes.count(p)) {
                found = p;
            }
            if (!found.empty())
                break;
        }
        for (const wchar_t* s : k.services) {
            if (!found.empty())
                break;
            if (services.count(s))
                found = std::wstring(s) + L" (service)";
        }
        if (found.empty())
            continue;
        VendorApp a;
        a.name = k.name;
        a.holds = k.holds;
        a.advice = k.advice;
        for (const wchar_t* b : k.brands)
            a.brands.push_back(b);
        a.board_suite = k.board_suite;
        a.everything = k.everything;
        a.found_as = found;
        result.push_back(std::move(a));
    }
    return result;
}

static DWORD WindowsBuild()
{
    wchar_t build[32] = {};
    DWORD size = sizeof(build) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber",
                     RRF_RT_REG_SZ, nullptr, build, &size)
        != ERROR_SUCCESS)
        return 0;
    return wcstoul(build, nullptr, 10);
}

DynamicLighting GetDynamicLighting()
{
    // Dynamic Lighting came with Windows 11 22H2 (build 22621)
    if (WindowsBuild() < 22621)
        return DynamicLighting::Unavailable;
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Lighting", L"AmbientLightingEnabled", RRF_RT_REG_DWORD, nullptr,
                     &value, &size)
        != ERROR_SUCCESS)
        return DynamicLighting::Unknown;
    return value ? DynamicLighting::On : DynamicLighting::Off;
}

/// Memory part numbers that mean RGB lighting (from the SMBIOS memory device records)
static std::vector<std::string> RgbMemory()
{
    std::vector<std::string> found;
    UINT size = GetSystemFirmwareTable('RSMB', 0, nullptr, 0);
    if (size < 8 || size > 4 * 1024 * 1024)
        return found;
    std::vector<uint8_t> buf(size);
    if (GetSystemFirmwareTable('RSMB', 0, buf.data(), size) != size)
        return found;
    // RawSMBIOSData: 4 bytes of version, a DWORD length, then the table
    uint32_t length = 0;
    memcpy(&length, buf.data() + 4, 4);
    const uint8_t* p = buf.data() + 8;
    const uint8_t* end = buf.data() + std::min<size_t>(size, 8 + size_t(length));
    while (p + 4 <= end) {
        uint8_t type = p[0], len = p[1];
        if (len < 4 || p + len > end)
            break;
        // The strings follow the formatted part, each NUL-terminated, the set ends with a double NUL
        std::vector<std::string> strings;
        const uint8_t* s = p + len;
        while (s < end && *s) {
            const uint8_t* e = s;
            while (e < end && *e)
                e++;
            strings.emplace_back(reinterpret_cast<const char*>(s), e - s);
            s = e + 1;
        }
        const uint8_t* next = s + 1;
        if (s == p + len)
            next = s + 2; // no strings: two NULs
        if (type == 17 && len > 0x1A) {
            uint8_t index = p[0x1A]; // part number
            if (index >= 1 && index <= strings.size()) {
                std::string part = strings[index - 1];
                while (!part.empty() && part.back() == ' ')
                    part.pop_back();
                std::string u = part;
                for (auto& c : u)
                    c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
                auto has = [&](const char* w) { return u.find(w) != std::string::npos; };
                bool rgb = false;
                // G.SKILL Trident Z RGB / Neo / Z5 RGB / Z5 Neo / Z5 CK
                if ((u.rfind("F4-", 0) == 0 || u.rfind("F5-", 0) == 0)
                    && (has("TZR") || has("TZN") || has("TZ5R") || has("TZ5N") || has("TZ5C") || has("TZ5RK")))
                    rgb = true;
                // Corsair Vengeance RGB (Pro, RT, DDR5) and Dominator Platinum RGB
                if (u.rfind("CMW", 0) == 0 || u.rfind("CMH", 0) == 0 || u.rfind("CMG", 0) == 0 || u.rfind("CMT", 0) == 0)
                    rgb = true;
                // Kingston FURY Beast / Renegade RGB
                if (u.rfind("KF", 0) == 0 && (has("BBA") || has("BWA") || has("RSA") || has("RWA") || has("RSBA")))
                    rgb = true;
                // TeamGroup T-Force Delta RGB
                if (u.rfind("TF3D", 0) == 0 || u.rfind("TF4D", 0) == 0 || u.rfind("FF3D", 0) == 0 || u.rfind("FF4D", 0) == 0)
                    rgb = true;
                if (rgb && std::find(found.begin(), found.end(), part) == found.end())
                    found.push_back(part);
            }
        }
        if (type == 127)
            break;
        p = next;
    }
    return found;
}

std::wstring OpenRGBHardwareHint()
{
    // USB vendor ids of RGB controller makers that only OpenRGB reaches here. Kept to makers whose
    // USB devices are mostly lighting or lit peripherals (not Logitech, HP/HyperX or Kingston,
    // whose ids cover plenty without lighting). Razer, Lian Li's dongle and screen and
    // Alienware's monitors are driven by Lightswitch itself.
    static const struct
    {
        uint16_t vid;
        int pid; ///< -1: any
        const wchar_t* maker;
    } makers[] = {
        { 0x1B1C, -1, L"Corsair" },     { 0x0B05, -1, L"ASUS" },          { 0x1462, -1, L"MSI" },
        { 0x048D, 0x5702, L"GIGABYTE" }, { 0x048D, 0x8297, L"GIGABYTE" }, { 0x048D, 0x5711, L"GIGABYTE" },
        { 0x1044, -1, L"GIGABYTE" },     { 0x1E71, -1, L"NZXT" },          { 0x1038, -1, L"SteelSeries" },
        { 0x2516, -1, L"Cooler Master" }, { 0x264A, -1, L"Thermaltake" },  { 0x0CF2, -1, L"Lian Li hub (ENE)" },
        { 0x3842, -1, L"EVGA" },         { 0x26CE, -1, L"ASRock" },        { 0x1E7D, -1, L"ROCCAT" },
    };
    std::set<std::wstring> seen;
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (set != INVALID_HANDLE_VALUE) {
        SP_DEVINFO_DATA dev = { sizeof(dev) };
        for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dev); i++) {
            wchar_t id[MAX_DEVICE_ID_LEN] = {};
            if (CM_Get_Device_IDW(dev.DevInst, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS)
                continue;
            std::wstring u = id;
            for (auto& c : u)
                c = static_cast<wchar_t>(towupper(c));
            size_t v = u.find(L"VID_"), p = u.find(L"PID_");
            if (v == std::wstring::npos || p == std::wstring::npos)
                continue;
            unsigned vid = wcstoul(u.c_str() + v + 4, nullptr, 16), pid = wcstoul(u.c_str() + p + 4, nullptr, 16);
            for (const auto& m : makers)
                if (m.vid == vid && (m.pid < 0 || unsigned(m.pid) == pid))
                    seen.insert(m.maker);
        }
        SetupDiDestroyDeviceInfoList(set);
    }
    std::wstring text;
    for (const auto& m : seen)
        text += (text.empty() ? L"" : L", ") + m;
    if (!RgbMemory().empty())
        text += (text.empty() ? L"" : L", ") + std::wstring(L"RGB memory");
    return text;
}

template<typename S> static S Clean(S name, size_t max)
{
    for (auto& c : name)
        if ((c >= 0 && c < 0x20) || c == 0x7F)
            c = ' ';
    while (!name.empty() && name.back() == ' ')
        name.pop_back();
    size_t first = name.find_first_not_of(' ');
    name.erase(0, first == S::npos ? name.size() : first);
    if (name.size() > max)
        name.resize(max);
    return name;
}

std::wstring CleanName(std::wstring name, size_t max)
{
    return Clean(std::move(name), max);
}

std::string CleanName(std::string name, size_t max)
{
    // (bytes of UTF-8 above 0x7F are kept as they are; a cut may split one, which shows as U+FFFD)
    for (auto& c : name)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F)
            c = ' ';
    return Clean(std::move(name), max);
}

std::string ShortHash(const std::string& text)
{
    uint32_t h = 2166136261u;
    for (unsigned char c : text) {
        h ^= c;
        h *= 16777619u;
    }
    char buf[12];
    snprintf(buf, sizeof(buf), "%08x", h);
    return buf;
}

} // namespace environment
