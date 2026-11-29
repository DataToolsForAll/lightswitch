// SPDX-License-Identifier: GPL-3.0-or-later
#include "NvidiaDdc.hpp"

#include "WinSdk.h"
#include "Log.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>

namespace nvddc {

namespace {

// NvAPI, called through nvapi_QueryInterface with the function ids from NVIDIA's public
// nvapi_interface.h (the SDK's import library does the same thing internally)
using NvHandle = void*;
using NvStatus = int;

struct I2cInfo // NV_I2C_INFO_V3 (64 bytes on x64)
{
    uint32_t version;
    uint32_t display_mask;
    uint8_t is_ddc_port;
    uint8_t device_address; // 8-bit (shifted) address, eg 0x6E for DDC/CI
    uint8_t* reg_address;
    uint32_t reg_address_size;
    uint8_t* data;
    uint32_t size;
    uint32_t speed; // deprecated: 0xFFFF = default
    int32_t speed_khz;
    uint8_t port_id;
    uint32_t is_port_id_set;
};
static_assert(sizeof(I2cInfo) == 64, "NV_I2C_INFO_V3 layout");

struct DisplayIds // NV_GPU_DISPLAYIDS (version 3)
{
    uint32_t version;
    int32_t connector_type;
    uint32_t display_id;
    uint32_t flags;
};
static_assert(sizeof(DisplayIds) == 16, "NV_GPU_DISPLAYIDS layout");

struct Edid // NV_EDID_V3
{
    uint32_t version;
    uint8_t data[256];
    uint32_t size;
    uint32_t edid_id;
    uint32_t offset;
};
static_assert(sizeof(Edid) == 272, "NV_EDID_V3 layout");

template<typename T>
constexpr uint32_t Version(uint32_t v)
{
    return uint32_t(sizeof(T)) | (v << 16);
}

constexpr uint32_t FLAG_ACTIVE = 1u << 2;
constexpr uint32_t CONNECTED_UNCACHED = 1;

struct Api
{
    bool tried = false, ok = false;
    void* (*query)(uint32_t) = nullptr;
    NvStatus (*initialize)() = nullptr;
    NvStatus (*enum_gpus)(NvHandle*, uint32_t*) = nullptr;
    NvStatus (*connected_ids)(NvHandle, DisplayIds*, uint32_t*, uint32_t) = nullptr;
    NvStatus (*gpu_and_output)(uint32_t, NvHandle*, uint32_t*) = nullptr;
    NvStatus (*get_edid)(NvHandle, uint32_t, Edid*) = nullptr;
    NvStatus (*i2c_write)(NvHandle, I2cInfo*) = nullptr;
    NvStatus (*i2c_read)(NvHandle, I2cInfo*) = nullptr;
    // Optional, for the stats page
    NvStatus (*pstates)(NvHandle, void*) = nullptr;
    NvStatus (*thermal)(NvHandle, uint32_t, void*) = nullptr;
    NvStatus (*memory_info)(NvHandle, void*) = nullptr;
    NvStatus (*full_name)(NvHandle, char*) = nullptr;
    NvStatus (*clocks)(NvHandle, void*) = nullptr;
    NvStatus (*fan_status)(NvHandle, void*) = nullptr;
    NvStatus (*tach)(NvHandle, uint32_t*) = nullptr;
};

struct ClockFrequencies // NV_GPU_CLOCK_FREQUENCIES_V2
{
    uint32_t version;
    uint32_t clock_type; // 0 = current
    struct
    {
        uint32_t present;
        uint32_t frequency_khz;
    } domain[32];
};
static_assert(sizeof(ClockFrequencies) == 264, "NV_GPU_CLOCK_FREQUENCIES_V2 layout");

struct PStatesInfoEx // NV_GPU_DYNAMIC_PSTATES_INFO_EX
{
    uint32_t version;
    uint32_t flags;
    struct
    {
        uint32_t present;
        uint32_t percentage;
    } utilization[8];
};
static_assert(sizeof(PStatesInfoEx) == 72, "NV_GPU_DYNAMIC_PSTATES_INFO_EX layout");

struct ThermalSettings // NV_GPU_THERMAL_SETTINGS_V2
{
    uint32_t version;
    uint32_t count;
    struct
    {
        uint32_t controller;
        int32_t default_min, default_max, current;
        uint32_t target;
    } sensor[3];
};
static_assert(sizeof(ThermalSettings) == 68, "NV_GPU_THERMAL_SETTINGS_V2 layout");

struct MemoryInfo // NV_DISPLAY_DRIVER_MEMORY_INFO_V2, kilobytes
{
    uint32_t version;
    uint32_t dedicated, available_dedicated, system, shared, cur_available_dedicated;
};
static_assert(sizeof(MemoryInfo) == 24, "NV_DISPLAY_DRIVER_MEMORY_INFO_V2 layout");

/* The fans of a card, as the driver's own control panel reads them. Not in NVIDIA's public
 * headers; the layout is the one the open monitoring programs use (LibreHardwareMonitor's
 * NvFanCoolersStatus). Cards before the RTX 20 series answer the older tachometer call. */
struct FanCoolersStatus
{
    uint32_t version;
    uint32_t count;
    uint64_t reserved[4];
    struct
    {
        uint32_t id, rpm, min_level, max_level, level;
        uint32_t reserved[8];
    } item[32];
};
static_assert(sizeof(FanCoolersStatus) == 1704, "fan coolers status layout");

std::mutex api_mutex;
Api api;

template<typename F>
void Load(F& fn, uint32_t id)
{
    fn = reinterpret_cast<F>(api.query(id));
}

bool Init()
{
    std::lock_guard lock(api_mutex);
    if (api.tried)
        return api.ok;
    api.tried = true;
    HMODULE lib = LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) {
        hdrlog::Write("NVIDIA DDC: nvapi64.dll not available (no NVIDIA driver)");
        return false;
    }
    api.query = reinterpret_cast<void* (*)(uint32_t)>(GetProcAddress(lib, "nvapi_QueryInterface"));
    if (!api.query)
        return false;
    Load(api.initialize, 0x0150E828);    // NvAPI_Initialize
    Load(api.enum_gpus, 0xE5AC921F);     // NvAPI_EnumPhysicalGPUs
    Load(api.connected_ids, 0x0078DBA2); // NvAPI_GPU_GetConnectedDisplayIds
    Load(api.gpu_and_output, 0x112BA1A5); // NvAPI_SYS_GetGpuAndOutputIdFromDisplayId
    Load(api.get_edid, 0x37D32E69);      // NvAPI_GPU_GetEDID
    Load(api.i2c_write, 0xE812EB07);     // NvAPI_I2CWrite
    Load(api.i2c_read, 0x2FDE12C5);      // NvAPI_I2CRead
    Load(api.pstates, 0x60DED2ED);       // NvAPI_GPU_GetDynamicPstatesInfoEx
    Load(api.thermal, 0xE3640A56);       // NvAPI_GPU_GetThermalSettings
    Load(api.memory_info, 0x07F9B368);   // NvAPI_GPU_GetMemoryInfo
    Load(api.full_name, 0xCEEE8E9F);     // NvAPI_GPU_GetFullName
    Load(api.clocks, 0xDCB616C3);        // NvAPI_GPU_GetAllClockFrequencies
    Load(api.fan_status, 0x35AED5E8);    // NvAPI_GPU_ClientFanCoolersGetStatus
    Load(api.tach, 0x5F608315);          // NvAPI_GPU_GetTachReading
    if (!api.initialize || !api.enum_gpus || !api.connected_ids || !api.gpu_and_output || !api.get_edid || !api.i2c_write
        || !api.i2c_read) {
        hdrlog::Write("NVIDIA DDC: this driver's NvAPI lacks a needed function");
        return false;
    }
    NvStatus st = api.initialize();
    if (st != 0) {
        hdrlog::Write("NVIDIA DDC: NvAPI_Initialize failed (%d)", st);
        return false;
    }
    api.ok = true;
    return true;
}

/// Monitor name (descriptor tag 0xFC) and PnP id from a 128+ byte EDID
void ParseEdid(const uint8_t* e, size_t size, std::wstring& name, std::string& id)
{
    if (size < 128)
        return;
    uint16_t mfg = uint16_t(e[8] << 8 | e[9]);
    char pnp[16];
    snprintf(pnp, sizeof(pnp), "%c%c%c%02X%02X", 'A' + ((mfg >> 10) & 0x1F) - 1, 'A' + ((mfg >> 5) & 0x1F) - 1,
             'A' + (mfg & 0x1F) - 1, e[11], e[10]);
    id = pnp;
    for (int d = 0; d < 4; d++) {
        const uint8_t* desc = e + 54 + d * 18;
        if (desc[0] == 0 && desc[1] == 0 && desc[2] == 0 && desc[3] == 0xFC) {
            std::string text(reinterpret_cast<const char*>(desc + 5), 13);
            auto nl = text.find('\n');
            if (nl != std::string::npos)
                text.resize(nl);
            while (!text.empty() && (text.back() == ' ' || text.back() == '\0'))
                text.pop_back();
            for (char& c : text)
                if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E)
                    c = ' '; // the EDID name is printable ASCII
            name.assign(text.begin(), text.end());
        }
    }
}

} // namespace

bool Available()
{
    return Init();
}

std::vector<Display> List()
{
    std::vector<Display> found;
    if (!Init())
        return found;
    NvHandle gpus[64] = {};
    uint32_t gpu_count = 0;
    if (api.enum_gpus(gpus, &gpu_count) != 0)
        return found;
    for (uint32_t g = 0; g < gpu_count && g < 64; g++) {
        uint32_t count = 0;
        if (api.connected_ids(gpus[g], nullptr, &count, CONNECTED_UNCACHED) != 0 || count == 0)
            continue;
        std::vector<DisplayIds> ids(count);
        for (auto& id : ids)
            id.version = Version<DisplayIds>(3);
        if (api.connected_ids(gpus[g], ids.data(), &count, CONNECTED_UNCACHED) != 0)
            continue;
        ids.resize(std::min<size_t>(count, ids.size()));
        for (const auto& id : ids) {
            Display d;
            NvHandle gpu = nullptr;
            if (api.gpu_and_output(id.display_id, &gpu, &d.output) != 0)
                continue;
            d.gpu = gpu;
            d.active = (id.flags & FLAG_ACTIVE) != 0;
            Edid edid {};
            edid.version = Version<Edid>(3);
            if (api.get_edid(gpu, d.output, &edid) == 0)
                ParseEdid(edid.data, edid.size ? std::min<size_t>(edid.size, 256) : 128, d.name, d.edid_id);
            found.push_back(std::move(d));
        }
    }
    return found;
}

int Write(const Display& display, const uint8_t* data, size_t length)
{
    if (!Init())
        return -2;
    uint8_t source = 0x51; // host address, sent as the "register" byte before the data
    I2cInfo info {};
    info.version = Version<I2cInfo>(3);
    info.display_mask = display.output;
    info.is_ddc_port = 1;
    info.device_address = 0x6E;
    info.reg_address = &source;
    info.reg_address_size = 1;
    info.data = const_cast<uint8_t*>(data);
    info.size = uint32_t(length);
    info.speed = 0xFFFF;
    return api.i2c_write(static_cast<NvHandle>(display.gpu), &info);
}

int Read(const Display& display, uint8_t* data, size_t length)
{
    if (!Init())
        return -2;
    I2cInfo info {};
    info.version = Version<I2cInfo>(3);
    info.display_mask = display.output;
    info.is_ddc_port = 1;
    info.device_address = 0x6E;
    info.data = data;
    info.size = uint32_t(length);
    info.speed = 0xFFFF;
    return api.i2c_read(static_cast<NvHandle>(display.gpu), &info);
}

bool GetGpuStats(GpuStats& out)
{
    if (!Init())
        return false;
    NvHandle gpus[64] = {};
    uint32_t gpu_count = 0;
    if (api.enum_gpus(gpus, &gpu_count) != 0 || gpu_count == 0)
        return false;
    NvHandle gpu = gpus[0];
    if (api.full_name) {
        char name[64] = {};
        if (api.full_name(gpu, name) == 0)
            out.name.assign(name, name + strnlen(name, sizeof(name) - 1));
    }
    if (api.pstates) {
        PStatesInfoEx p {};
        p.version = Version<PStatesInfoEx>(1);
        if (api.pstates(gpu, &p) == 0 && (p.utilization[0].present & 1))
            out.utilization = int(p.utilization[0].percentage);
    }
    if (api.thermal) {
        ThermalSettings t {};
        t.version = Version<ThermalSettings>(2);
        if (api.thermal(gpu, 15 /* all targets */, &t) == 0 && t.count > 0) {
            // Prefer the GPU core sensor (target 1), else the first one
            out.temperature = t.sensor[0].current;
            for (uint32_t i = 0; i < t.count && i < 3; i++)
                if (t.sensor[i].target == 1)
                    out.temperature = t.sensor[i].current;
        }
    }
    if (api.clocks) {
        ClockFrequencies c {};
        c.version = Version<ClockFrequencies>(2);
        c.clock_type = 0; // current
        if (api.clocks(gpu, &c) == 0) {
            if (c.domain[0].present & 1) // NVAPI_GPU_PUBLIC_CLOCK_GRAPHICS
                out.core_mhz = int(c.domain[0].frequency_khz / 1000);
            if (c.domain[4].present & 1) // NVAPI_GPU_PUBLIC_CLOCK_MEMORY
                out.memory_mhz = int(c.domain[4].frequency_khz / 1000);
        }
    }
    if (api.memory_info) {
        MemoryInfo m {};
        m.version = Version<MemoryInfo>(2);
        if (api.memory_info(gpu, &m) == 0 && m.dedicated) {
            out.memory_total_mb = int(m.dedicated / 1024);
            out.memory_used_mb = int((m.dedicated - std::min(m.cur_available_dedicated, m.dedicated)) / 1024);
        }
    }
    if (api.fan_status) {
        auto status = std::make_unique<FanCoolersStatus>();
        status->version = Version<FanCoolersStatus>(1);
        if (api.fan_status(gpu, status.get()) == 0) {
            // Each controller in the card's order: by cooler id (the driver lists them so already;
            // an RTX 5080 with driver 621.40 answers three, ids 1, 2 and 3)
            uint32_t n = std::min<uint32_t>(status->count, 32), order[32];
            for (uint32_t i = 0; i < n; i++)
                order[i] = i;
            std::stable_sort(order, order + n, [&](uint32_t a, uint32_t b) { return status->item[a].id < status->item[b].id; });
            for (uint32_t k = 0; k < n; k++) {
                const auto& item = status->item[order[k]];
                // (a fan that is not there can read as garbage)
                int rpm = item.rpm < 20000 ? int(item.rpm) : -1;
                // Its current level in percent, what LibreHardwareMonitor shows as the card's fan
                // control (NvidiaGpu.cs, CurrentLevel)
                int level = item.level <= 100 ? int(item.level) : -1;
                if (level >= 0) { // (one without a believable level is left out, as from the highest)
                    out.fan_rpms.push_back(rpm);
                    out.fan_percents.push_back(level);
                }
                out.fan_rpm = std::max(out.fan_rpm, rpm);
                out.fan_percent = std::max(out.fan_percent, level);
            }
            // Once, and again when the list changes: how many controllers the driver lists
            static std::mutex logged_mutex;
            static uint32_t logged = UINT32_MAX;
            std::lock_guard lock(logged_mutex);
            if (n != logged) {
                logged = n;
                std::string ids;
                for (uint32_t k = 0; k < n; k++)
                    ids += (k ? ", " : "") + std::to_string(status->item[order[k]].id);
                hdrlog::Write("Screen: the graphics card's driver lists %u fan controller%s%s%s", n, n == 1 ? "" : "s",
                              n ? " (cooler ids " : "", n ? (ids + ")").c_str() : "");
            }
        }
    }
    if (out.fan_rpm < 0 && api.tach) {
        uint32_t rpm = 0;
        if (api.tach(gpu, &rpm) == 0 && rpm < 20000)
            out.fan_rpm = int(rpm);
    }
    return true;
}

} // namespace nvddc
