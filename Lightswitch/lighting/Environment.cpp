// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Environment.hpp"

#include "WinSdk.h"
#include "WinBuild.h"
#include "Log.hpp"
#include "../Lang.hpp"

#include <setupapi.h>
#include <cfgmgr32.h>
#include <tlhelp32.h>
#include <wtsapi32.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <set>

namespace environment {

std::vector<vendor_programs::Process> RunningProcesses()
{
    std::vector<vendor_programs::Process> processes;
    DWORD own = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &own);
    /* Windows' process list says each process's session without opening it, so a process in
     * this session that this one may not look into (one the system runs here, say) counts as in
     * it. Without that list, each process is asked, and one that does not answer is not counted. */
    WTS_PROCESS_INFOW* list = nullptr;
    DWORD count = 0;
    if (WTSEnumerateProcessesW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &list, &count)) {
        for (DWORD i = 0; i < count; i++)
            if (list[i].pProcessName)
                processes.push_back({ list[i].pProcessName, list[i].ProcessId, list[i].SessionId == own });
        WTSFreeMemory(list);
        return processes;
    }
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe = { sizeof(pe) };
        for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
            DWORD session = ~0u;
            bool mine = ProcessIdToSessionId(pe.th32ProcessID, &session) && session == own;
            processes.push_back({ pe.szExeFile, pe.th32ProcessID, mine });
        }
        CloseHandle(snap);
    }
    return processes;
}

std::vector<std::wstring> RunningServices()
{
    std::vector<std::wstring> services;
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
                    services.push_back(list[i].lpServiceName);
            }
        }
        CloseServiceHandle(scm);
    }
    return services;
}

std::vector<VendorApp> FindVendorApps()
{
    return VendorApps(RunningProcesses(), RunningServices());
}

std::vector<VendorApp> VendorApps(const std::vector<vendor_programs::Process>& processes, const std::vector<std::wstring>& services)
{
    std::vector<VendorApp> result;
    const auto& table = vendor_programs::Table();
    for (auto& m : vendor_programs::Find(processes, services)) {
        const auto& k = table[m.program];
        VendorApp a;
        a.program = m.program;
        a.name = k.name;
        a.holds = k.holds;
        a.advice = k.advice ? k.advice : L"";
        for (const wchar_t* b : k.brands)
            a.brands.push_back(b);
        a.board_suite = k.board_suite;
        a.everything = k.everything;
        a.closable = k.closable;
        a.has_window = m.HasWindow();
        // Each name once (a program often runs as several processes of one file)
        for (const auto& f : m.found)
            if (std::find(a.names.begin(), a.names.end(), f.name) == a.names.end()) {
                a.names.push_back(f.name);
                a.found_as += (a.found_as.empty() ? L"" : L", ") + f.name
                    + (f.kind == vendor_programs::Kind::Service ? L" (service)" : L"");
            }
        a.found = std::move(m.found);
        result.push_back(std::move(a));
    }
    return result;
}

DynamicLighting GetDynamicLighting()
{
    // Dynamic Lighting came with Windows 11 22H2 (build 22621; the number read once a run)
    if (winbuild::Current() < winbuild::Win11_22H2)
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
        text += (text.empty() ? L"" : T(L", ")) + m;
    if (!RgbMemory().empty())
        text += (text.empty() ? L"" : T(L", ")) + std::wstring(T(L"RGB memory"));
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

std::wstring WithMaker(const std::wstring& maker, const std::wstring& name)
{
    const bool has = _wcsnicmp(name.c_str(), maker.c_str(), maker.size()) == 0 && (name.size() == maker.size() || name[maker.size()] == L' ');
    return has ? name : maker + L" " + name;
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
