// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "AmdGpu.hpp"

#include "WinSdk.h"
#include "Log.hpp"

#include <cstdlib>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace amdgpu {

namespace {

// The parts of AMD's ADL interface this needs, declared here (the library is loaded by name)
typedef void* AdlContext;
typedef void* (__stdcall* AdlAlloc)(int);

#pragma pack(push, 4)
struct AdapterInfo
{
    int size;
    int adapter_index;
    char udid[256];
    int bus, device, function;
    int vendor_id;
    char adapter_name[256];
    char display_name[256];
    int present;
    int exist;
    char driver_path[256];
    char driver_path_ext[256];
    char pnp_string[256];
    int os_display_index;
};
static_assert(sizeof(AdapterInfo) == 1572);

struct AdlTemperature
{
    int size;
    int temperature; // millidegrees
};

struct AdlPmActivity
{
    int size;
    int engine_clock; // 10 kHz
    int memory_clock; // 10 kHz
    int vddc;
    int activity_percent;
    int performance_level;
    int bus_speed, bus_lanes, max_bus_lanes;
    int reserved;
};

struct AdlSensorData
{
    int supported;
    int value;
};
struct AdlPmLogDataOutput
{
    int size;
    AdlSensorData data[256];
};
#pragma pack(pop)

// Sensor ids in ADL's PM log (ADL_PMLOG_SENSORS)
enum
{
    PMLOG_CLK_GFXCLK = 1,
    PMLOG_CLK_MEMCLK = 2,
    PMLOG_TEMPERATURE_EDGE = 8,
    PMLOG_FAN_RPM = 14,
    PMLOG_FAN_PERCENTAGE = 15, // (ADL SDK adl_defines.h: ADL_PMLOG_FAN_PERCENTAGE)
    PMLOG_INFO_ACTIVITY_GFX = 19,
};

typedef int (*Create_t)(AdlAlloc, int, AdlContext*);
typedef int (*Destroy_t)(AdlContext);
typedef int (*NumAdapters_t)(AdlContext, int*);
typedef int (*AdapterInfoGet_t)(AdlContext, AdapterInfo*, int);
typedef int (*Od5Temp_t)(AdlContext, int, int, AdlTemperature*);
typedef int (*Od5Activity_t)(AdlContext, int, AdlPmActivity*);
typedef int (*OdNTemp_t)(AdlContext, int, int, int*);
typedef int (*PmLog_t)(AdlContext, int, AdlPmLogDataOutput*);

void* __stdcall Alloc(int size)
{
    return malloc(size_t(size));
}

struct Api
{
    bool tried = false, ok = false;
    HMODULE lib = nullptr;
    AdlContext ctx = nullptr;
    int adapter = -1;
    std::vector<std::pair<int, unsigned>> radeons; // every present one: adapter index, PCI device id
    Od5Temp_t od5_temp = nullptr;
    Od5Activity_t od5_activity = nullptr;
    OdNTemp_t odn_temp = nullptr;
    PmLog_t pmlog = nullptr;

    bool Init()
    {
        if (tried)
            return ok;
        tried = true;
        lib = LoadLibraryExW(L"atiadlxx.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!lib)
            return false;
        auto create = reinterpret_cast<Create_t>(GetProcAddress(lib, "ADL2_Main_Control_Create"));
        auto num = reinterpret_cast<NumAdapters_t>(GetProcAddress(lib, "ADL2_Adapter_NumberOfAdapters_Get"));
        auto info = reinterpret_cast<AdapterInfoGet_t>(GetProcAddress(lib, "ADL2_Adapter_AdapterInfo_Get"));
        od5_temp = reinterpret_cast<Od5Temp_t>(GetProcAddress(lib, "ADL2_Overdrive5_Temperature_Get"));
        od5_activity = reinterpret_cast<Od5Activity_t>(GetProcAddress(lib, "ADL2_Overdrive5_CurrentActivity_Get"));
        odn_temp = reinterpret_cast<OdNTemp_t>(GetProcAddress(lib, "ADL2_OverdriveN_Temperature_Get"));
        pmlog = reinterpret_cast<PmLog_t>(GetProcAddress(lib, "ADL2_New_QueryPMLogData_Get"));
        if (!create || !num || !info) {
            hdrlog::Write("AMD: atiadlxx.dll is there but lacks the ADL2 entry points");
            return false;
        }
        if (create(Alloc, 1, &ctx) != 0 || !ctx) {
            hdrlog::Write("AMD: ADL wouldn't start");
            return false;
        }
        int count = 0;
        if (num(ctx, &count) != 0 || count <= 0) {
            hdrlog::Write("AMD: ADL reports no adapters");
            return false;
        }
        std::vector<AdapterInfo> adapters(static_cast<size_t>(count));
        for (auto& a : adapters)
            a.size = sizeof(AdapterInfo);
        if (info(ctx, adapters.data(), int(adapters.size() * sizeof(AdapterInfo))) != 0) {
            hdrlog::Write("AMD: ADL adapter list unavailable");
            return false;
        }
        for (const auto& a : adapters) {
            if (a.present && a.vendor_id == 1002) {
                // The device id from the unique id ("PCI_VEN_1002&DEV_744C&..."): an iGPU and a
                // card each have their own
                unsigned dev = 0;
                for (size_t i = 0; i + 8 <= sizeof(a.udid) && a.udid[i]; i++)
                    if (_strnicmp(a.udid + i, "DEV_", 4) == 0) {
                        dev = unsigned(strtoul(std::string(a.udid + i + 4, 4).c_str(), nullptr, 16));
                        break;
                    }
                radeons.push_back({ a.adapter_index, dev });
                if (adapter >= 0)
                    continue;
                adapter = a.adapter_index;
                hdrlog::Write("AMD: ADL adapter %d: %.*s (PM log %s, OverdriveN %s, Overdrive5 %s)", adapter,
                              int(strnlen(a.adapter_name, sizeof(a.adapter_name))), a.adapter_name,
                              pmlog ? "yes" : "no", odn_temp ? "yes" : "no", od5_temp ? "yes" : "no");
            }
        }
        ok = adapter >= 0;
        return ok;
    }
};

Api api;
std::mutex api_mutex;

} // namespace

bool GetGpuStats(nvddc::GpuStats& out, unsigned device)
{
    std::lock_guard lock(api_mutex);
    if (!api.Init())
        return false;
    // The card asked for (the one DXGI names on the Universal Screen), not an iGPU listed first
    int adapter = api.adapter;
    for (const auto& [index, dev] : api.radeons)
        if (device && dev == device) {
            adapter = index;
            break;
        }
    bool any = false;
    if (api.pmlog) {
        auto* log = new AdlPmLogDataOutput {};
        log->size = sizeof(AdlPmLogDataOutput);
        if (api.pmlog(api.ctx, adapter, log) == 0) {
            if (log->data[PMLOG_TEMPERATURE_EDGE].supported) {
                out.temperature = log->data[PMLOG_TEMPERATURE_EDGE].value;
                any = true;
            }
            if (log->data[PMLOG_CLK_GFXCLK].supported) {
                out.core_mhz = log->data[PMLOG_CLK_GFXCLK].value;
                any = true;
            }
            if (log->data[PMLOG_CLK_MEMCLK].supported) {
                out.memory_mhz = log->data[PMLOG_CLK_MEMCLK].value;
                out.memory_is_data_rate = false;
                any = true;
            }
            if (log->data[PMLOG_FAN_RPM].supported && log->data[PMLOG_FAN_RPM].value >= 0
                && log->data[PMLOG_FAN_RPM].value < 20000) {
                out.fan_rpm = log->data[PMLOG_FAN_RPM].value;
                any = true;
            }
            if (log->data[PMLOG_FAN_PERCENTAGE].supported && log->data[PMLOG_FAN_PERCENTAGE].value >= 0
                && log->data[PMLOG_FAN_PERCENTAGE].value <= 100) {
                out.fan_percent = log->data[PMLOG_FAN_PERCENTAGE].value;
                any = true;
            }
            if (log->data[PMLOG_INFO_ACTIVITY_GFX].supported) {
                out.utilization = log->data[PMLOG_INFO_ACTIVITY_GFX].value;
                any = true;
            }
        }
        delete log;
    }
    if (out.temperature < 0 && api.odn_temp) {
        int t = 0;
        if (api.odn_temp(api.ctx, adapter, 1 /* edge */, &t) == 0 && t > 0) {
            out.temperature = t >= 1000 ? t / 1000 : t;
            any = true;
        }
    }
    if (out.temperature < 0 && api.od5_temp) {
        AdlTemperature t { sizeof(AdlTemperature), 0 };
        if (api.od5_temp(api.ctx, adapter, 0, &t) == 0 && t.temperature > 0) {
            out.temperature = t.temperature / 1000;
            any = true;
        }
    }
    if ((out.core_mhz < 0 || out.utilization < 0) && api.od5_activity) {
        AdlPmActivity a {};
        a.size = sizeof(a);
        if (api.od5_activity(api.ctx, adapter, &a) == 0) {
            if (out.core_mhz < 0 && a.engine_clock > 0)
                out.core_mhz = a.engine_clock / 100;
            if (out.memory_mhz < 0 && a.memory_clock > 0) {
                out.memory_mhz = a.memory_clock / 100;
                out.memory_is_data_rate = false;
            }
            if (out.utilization < 0 && a.activity_percent >= 0)
                out.utilization = a.activity_percent;
            any = true;
        }
    }
    return any;
}

} // namespace amdgpu
