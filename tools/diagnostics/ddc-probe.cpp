// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
// ddc-probe: reads DDC/CI brightness on every monitor through the Windows monitor API (with the
// Win32 error of each failing call) and, on NVIDIA, through the driver's raw I2C route.
// Read-only: it sends "Get VCP" requests and changes no monitor setting.
//
//   ddc-probe [-caps]     -caps also reads the capabilities string (slow)
//
// Build (from the repository root, llvm-mingw on PATH):
//   x86_64-w64-mingw32-clang++ -std=c++20 -O2 -DUNICODE -D_UNICODE -I common -I Lightswitch
//       tools/diagnostics/ddc-probe.cpp Lightswitch/lighting/NvidiaDdc.cpp -ldxva2 -static -o ddc-probe.exe
#include <windows.h>
#include <highlevelmonitorconfigurationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "lighting/NvidiaDdc.hpp"

namespace hdrlog {
void Write(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    printf("    [log] ");
    vprintf(format, args);
    printf("\n");
    va_end(args);
}
} // namespace hdrlog

static bool want_caps = false;

static BOOL CALLBACK OnMonitor(HMONITOR mon, HDC, LPRECT, LPARAM)
{
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    DWORD num = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(mon, &num)) {
        printf("%ls: GetNumberOfPhysicalMonitors failed (error %lu)\n", mi.szDevice, GetLastError());
        return TRUE;
    }
    std::vector<PHYSICAL_MONITOR> pm(num);
    if (!GetPhysicalMonitorsFromHMONITOR(mon, num, pm.data())) {
        printf("%ls: GetPhysicalMonitors failed (error %lu)\n", mi.szDevice, GetLastError());
        return TRUE;
    }
    for (auto& m : pm) {
        printf("%ls: physical monitor '%ls'\n", mi.szDevice, m.szPhysicalMonitorDescription);
        for (int attempt = 0; attempt < 3; attempt++) {
            DWORD cur = 0, max = 0;
            MC_VCP_CODE_TYPE type;
            SetLastError(0);
            BOOL ok = GetVCPFeatureAndVCPFeatureReply(m.hPhysicalMonitor, 0x10, &type, &cur, &max);
            printf("    GetVCP 0x10 attempt %d: %s cur %lu max %lu (error %lu)\n", attempt, ok ? "ok" : "FAILED", cur, max,
                   GetLastError());
            if (ok)
                break;
            Sleep(60);
        }
        DWORD minb = 0, curb = 0, maxb = 0;
        SetLastError(0);
        BOOL ok = GetMonitorBrightness(m.hPhysicalMonitor, &minb, &curb, &maxb);
        printf("    GetMonitorBrightness: %s %lu/%lu/%lu (error %lu)\n", ok ? "ok" : "FAILED", minb, curb, maxb, GetLastError());
        DWORD caps = 0, colors = 0;
        SetLastError(0);
        ok = GetMonitorCapabilities(m.hPhysicalMonitor, &caps, &colors);
        printf("    GetMonitorCapabilities: %s caps 0x%lx (error %lu)\n", ok ? "ok" : "FAILED", caps, GetLastError());
        if (want_caps) {
            DWORD len = 0;
            SetLastError(0);
            ok = GetCapabilitiesStringLength(m.hPhysicalMonitor, &len);
            printf("    GetCapabilitiesStringLength: %s %lu (error %lu)\n", ok ? "ok" : "FAILED", len, GetLastError());
            if (ok && len) {
                std::string s(len, '\0');
                if (CapabilitiesRequestAndCapabilitiesReply(m.hPhysicalMonitor, s.data(), len))
                    printf("    caps: %.300s\n", s.c_str());
            }
        }
    }
    DestroyPhysicalMonitors(num, pm.data());
    return TRUE;
}

int main(int argc, char** argv)
{
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "-caps"))
            want_caps = true;
    printf("== Windows monitor configuration API\n");
    EnumDisplayMonitors(nullptr, nullptr, OnMonitor, 0);

    printf("\n== NVIDIA I2C route\n");
    if (!nvddc::Available()) {
        printf("no NvAPI\n");
        return 0;
    }
    for (const auto& d : nvddc::List()) {
        printf("display '%ls' (%s) output 0x%x%s\n", d.name.c_str(), d.edid_id.c_str(), d.output, d.active ? "" : " (inactive)");
        for (int attempt = 0; attempt < 3; attempt++) {
            // Get VCP 0x10: 6E 51 82 01 10 chk  (bytes after 0x51, checksum included)
            uint8_t msg[] = { 0x82, 0x01, 0x10, 0x00 };
            uint8_t chk = 0x6E ^ 0x51;
            for (size_t i = 0; i + 1 < sizeof(msg); i++)
                chk ^= msg[i];
            msg[3] = chk;
            int st = nvddc::Write(d, msg, sizeof(msg));
            Sleep(50);
            uint8_t reply[12] = {};
            int rd = nvddc::Read(d, reply, sizeof(reply));
            printf("    attempt %d: write status %d, read status %d, reply: ", attempt, st, rd);
            for (auto b : reply)
                printf("%02x ", b);
            if (rd == 0 && reply[0] == 0x6E && reply[2] == 0x02 && reply[4] == 0x10) {
                unsigned max = reply[6] << 8 | reply[7], cur = reply[8] << 8 | reply[9];
                printf(" -> brightness %u of %u", cur, max);
            }
            printf("\n");
            if (rd == 0 && reply[0] == 0x6E)
                break;
            Sleep(100);
        }
    }
    return 0;
}
