// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "Brightness.hpp"

#include "lighting/NvidiaDdc.hpp"
#include "lighting/Log.hpp"
#include "SdrNotice.hpp"
#include "SilentMonitors.hpp"
#include "Theme.hpp"
#include "WinBuild.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cwctype>
#include <set>
#include <tuple>

#include <objbase.h>
#include <oleauto.h>
#include <wbemidl.h>
#include <physicalmonitorenumerationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <cfgmgr32.h>

namespace brightness {

using clock = std::chrono::steady_clock;

// Minimal COM smart pointer
template<typename T> class ComPtr
{
    T* p = nullptr;

public:
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ~ComPtr() { Reset(); }
    void Reset()
    {
        if (p)
            p->Release();
        p = nullptr;
    }
    T** operator&()
    {
        Reset();
        return &p;
    }
    T* operator->() const { return p; }
    T* Get() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

class Bstr
{
    BSTR str;

public:
    Bstr(const wchar_t* s) : str(SysAllocString(s)) { }
    ~Bstr() { SysFreeString(str); }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    operator BSTR() const { return str; }
};

class Variant
{
public:
    VARIANT v;
    Variant() { VariantInit(&v); }
    ~Variant() { VariantClear(&v); }
    Variant(const Variant&) = delete;
    Variant& operator=(const Variant&) = delete;
};

static constexpr BYTE VCP_BRIGHTNESS = 0x10;
// Minimum time between DDC/CI commands to the same monitor (per MCCS spec, 50ms)
static constexpr auto ddc_command_interval = std::chrono::milliseconds(50);

static std::wstring ToUpper(std::wstring s)
{
    for (auto& c : s)
        c = static_cast<wchar_t>(std::towupper(c));
    return s;
}

/* Turn a monitor device interface path ("\\?\DISPLAY#DEL41A3#5&1234&0&UID4353#{e6f07b5f-...}")
 * into a device instance ID ("DISPLAY\DEL41A3\5&1234&0&UID4353"), as used for WMI instance names. */
static std::wstring DevicePathToInstanceId(const std::wstring& path)
{
    std::wstring s = path;
    if (s.starts_with(L"\\\\?\\"))
        s = s.substr(4);
    auto guid_pos = s.rfind(L"#{");
    if (guid_pos != std::wstring::npos)
        s = s.substr(0, guid_pos);
    std::replace(s.begin(), s.end(), L'#', L'\\');
    return ToUpper(s);
}

/// The display's graphics adapter is NVIDIA's (PCI vendor 10DE); false when its path is unknown
static bool OnNvidia(const hdrctl::Screen& screen)
{
    return ToUpper(screen.adapter_device_path).find(L"VEN_10DE") != std::wstring::npos;
}

/// The connection a display's driver reports, for the log
static const wchar_t* ConnectionName(std::uint32_t technology)
{
    switch (DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY(technology)) {
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_OTHER: return L"other";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HD15: return L"VGA";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_SVIDEO: return L"S-Video";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_COMPOSITE_VIDEO: return L"composite";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_COMPONENT_VIDEO: return L"component";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DVI: return L"DVI";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI: return L"HDMI";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS: return L"LVDS";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_D_JPN: return L"D-Jpn";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_SDI: return L"SDI";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EXTERNAL: return L"DisplayPort";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED: return L"embedded DisplayPort";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EXTERNAL: return L"UDI";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED: return L"embedded UDI";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_SDTVDONGLE: return L"SDTV dongle";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_MIRACAST: return L"Miracast";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_WIRED: return L"indirect wired";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_VIRTUAL: return L"indirect virtual";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_USB_TUNNEL: return L"DisplayPort over USB";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL: return L"internal";
    default: return L"unknown";
    }
}

/* WMI instance names look like "DISPLAY\BOE0900\4&1234&0&UID8388688_0"; strip the "_0" suffix */
static std::wstring WmiInstanceToInstanceId(const std::wstring& name)
{
    std::wstring s = name;
    auto underscore = s.rfind(L'_');
    if (underscore != std::wstring::npos && underscore > s.rfind(L'\\'))
        s = s.substr(0, underscore);
    return ToUpper(s);
}

struct Service::Worker
{
    /* A detection's lines about one display, held back until it is known whether anything
     * about that display differs from the last detection: a detection runs at every display
     * change and HDR switch, and the log says a state when it changes, not each time it is
     * looked at again. */
    std::vector<std::string>* held_lines = nullptr;
    std::map<std::wstring, std::string> last_found; ///< display key -> what the last detection found

    void Say(const char* format, ...)
#if defined(__GNUC__) || defined(__clang__)
        __attribute__((format(printf, 2, 3)))
#endif
    {
        char buf[1024];
        va_list args;
        va_start(args, format);
        hdrlog::VFormat(buf, sizeof(buf), format, args);
        va_end(args);
        if (held_lines)
            held_lines->push_back(buf);
        else
            hdrlog::Write("%s", buf);
    }

    /// The held lines go to the log when `found` differs from the display's last detection
    void SayIfChanged(const std::wstring& key, std::string found)
    {
        if (!held_lines)
            return;
        auto& last = last_found[key];
        if (last != found)
            for (const auto& line : *held_lines)
                hdrlog::Write("%s", line.c_str());
        last = std::move(found);
        held_lines->clear();
    }

    struct Display
    {
        hdrctl::Screen info;
        std::wstring key;

        // DDC/CI
        HANDLE physical_monitor = nullptr;
        bool ddc_ok = false;
        DWORD ddc_max = 100;
        std::optional<int> ddc_percent; // Value read during detection
        bool duplicated = false; // left alone: it can't be told from the display that shows the same picture
        clock::time_point ddc_last_command;
        /* Some monitors ignore DDC/CI brightness in HDR mode (eg Alienware QD-OLEDs in
         * "HDR Peak 1000"): writes fail or don't stick. Where the backlight is written in HDR at
         * all (an opt-in setting), such a monitor's backlight slider then goes while HDR is on,
         * until the next detection. */
        int ddc_hdr_failures = 0;
        bool ddc_hdr_locked = false;
        /* Windows' monitor API has failed on a monitor that answers the same DDC/CI request
         * through the NVIDIA driver's I2C route (nvapi); then the raw route is used instead. */
        bool ddc_via_nv = false;
        nvddc::Display nv;
        /* "SDR content brightness" is written with a request Windows doesn't document; where a
         * build, driver or remote session refuses it, the display is shown as not adjustable
         * (until the next detection) instead of a slider that snaps back. */
        bool sdr_write_failed = false;

        // WMI
        std::wstring wmi_instance;
        unsigned wmi_steps = 100; ///< from its darkest level to its brightest

        std::optional<int> percent;     // backlight
        std::optional<int> sdr_percent; // SDR content brightness
        float nits = 0;
        bool primary = false;

        /// A monitor that answered DDC/CI earlier in this run, asked again and silent this time
        bool silent = false;
        /// Looks at it since it lost its brightness route (every few, NVIDIA's list is read again)
        int lost_probes = 0;
    };
    std::vector<Display> displays;
    /// Whether Windows named every display it listed at the last detection
    bool listing_complete = false;

    /* Every monitor that has answered DDC/CI in this run, by key, with the route it answered on
     * last. Only these can be judged switched off by their silence: a monitor that never
     * answered may be one without DDC/CI, and that one cannot be told apart from one that is
     * on. (A display with no monitor device behind it needs no answer: see NoMonitorDevice.) */
    struct Known
    {
        std::wstring name;
        bool via_nv = false;
        nvddc::Display nv;
        bool nv_valid = false; ///< `nv` is a handle of this run (a remembered monitor has none yet)
        bool this_run = false; ///< it answered in this run (else it is remembered from an earlier one)
    };
    std::map<std::wstring, Known> answered;
    /// Displays the NVIDIA route was refused for, as not on an NVIDIA adapter (said once a run)
    std::set<std::wstring> nv_refused;
    /// The knowledge is stored for the next run (the program itself; never a diagnostic mode)
    bool remember = false;

    /* Monitors that answered in earlier runs are remembered, so that a start with the monitors
     * already switched off still knows them: HKCU\Software\Lightswitch\Brightness, value
     * AnsweringMonitors (REG_MULTI_SZ), one string per monitor, "route<TAB>name<TAB>key", the
     * route "windows" or "nvidia", the key its monitor device path. Only monitors with a device
     * path are stored: the other keys are Windows' display numbers, which can change. */
    static constexpr wchar_t kStoreKey[] = L"Software\\Lightswitch\\Brightness";
    static constexpr wchar_t kStoreValue[] = L"AnsweringMonitors";
    static constexpr size_t kStoreMax = 32;

    void LoadKnown()
    {
        DWORD size = 0;
        if (RegGetValueW(settings::UserHive(), kStoreKey, kStoreValue, RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS
            || size == 0 || size > 64 * 1024)
            return;
        std::wstring data(size / sizeof(wchar_t) + 1, L'\0');
        if (RegGetValueW(settings::UserHive(), kStoreKey, kStoreValue, RRF_RT_REG_MULTI_SZ, nullptr, data.data(), &size)
            != ERROR_SUCCESS)
            return;
        for (const wchar_t* p = data.c_str(); *p && answered.size() < kStoreMax; p += wcslen(p) + 1) {
            std::wstring entry = p;
            size_t tab1 = entry.find(L'\t'), tab2 = tab1 == std::wstring::npos ? tab1 : entry.find(L'\t', tab1 + 1);
            if (tab2 == std::wstring::npos)
                continue;
            std::wstring route = entry.substr(0, tab1), key = entry.substr(tab2 + 1);
            if ((route != L"windows" && route != L"nvidia") || key.empty())
                continue;
            Known& known = answered[key];
            known.name = entry.substr(tab1 + 1, tab2 - tab1 - 1);
            known.via_nv = route == L"nvidia";
        }
    }

    void SaveKnown() const
    {
        if (!remember)
            return;
        std::wstring data;
        size_t stored = 0;
        for (const auto& [key, known] : answered) {
            if (key.starts_with(L"\\\\.\\") || stored++ >= kStoreMax)
                continue; // (a display number, see above)
            data += (known.via_nv ? L"nvidia\t" : L"windows\t") + known.name + L"\t" + key;
            data.push_back(L'\0');
        }
        data.push_back(L'\0');
        RegSetKeyValueW(settings::UserHive(), kStoreKey, kStoreValue, REG_MULTI_SZ, data.data(), DWORD(data.size() * sizeof(wchar_t)));
    }

    /* The knowledge about a listed display: by its key, or, when Windows gives no device path
     * for it (as it does for a monitor that is switched off), by its name */
    Known* FindKnown(const Display& d)
    {
        if (auto it = answered.find(d.key); it != answered.end())
            return &it->second;
        if (d.info.monitor_device_path.empty())
            for (auto& [key, known] : answered)
                if (known.name == d.info.name)
                    return &known;
        return nullptr;
    }
    bool Lists(const std::wstring& key, const Known& known) const
    {
        return std::any_of(displays.begin(), displays.end(), [&](const Display& d) {
            return d.key == key || (d.info.monitor_device_path.empty() && d.info.name == known.name);
        });
    }

    void Answered(Display& d)
    {
        d.silent = false;
        d.lost_probes = 0;
        Known* found = FindKnown(d);
        bool fresh = !found;
        Known& known = found ? *found : answered[d.key];
        bool route_changed = !fresh && known.via_nv != d.ddc_via_nv;
        known.name = d.info.name;
        known.via_nv = d.ddc_via_nv;
        known.this_run = true;
        if (d.ddc_via_nv) {
            known.nv = d.nv;
            known.nv_valid = true;
        }
        // Written only when something new was learned: a first answer, or another route
        if (fresh || route_changed)
            SaveKnown();
    }

    /// A look (Probe) found something the flyout shows changed: a brightness, a control back
    bool shown_changed = false;

    /// Windows took an SDR content brightness write (see SdrNotice.hpp)
    bool sdr_written = false;

    // Whether any display counts as on (see Judge). A first "none on" is confirmed by a second
    // one at least confirm_after later: a monitor busy with an HDR or mode switch is silent for
    // a moment, and several detections follow such a switch.
    static constexpr auto confirm_after = std::chrono::seconds(3);
    int dark_rounds = 0;
    clock::time_point dark_since;
    bool none_on = false;
    SilentMonitors silent_monitors;
    std::wstring why;

    static std::wstring KeyOf(const hdrctl::Screen& info)
    {
        return !info.monitor_device_path.empty() ? info.monitor_device_path
                                                 : info.gdi_device_name + L"/" + std::to_wstring(info.id.target_id);
    }

    /* A display Windows lists with no monitor device behind it. A monitor that is plugged in
     * and on always has one (one without an EDID gets a generic one), so this is a connector
     * with nothing awake on it: a DisplayPort monitor switched off with its own button drops
     * off the link, and Windows can keep the display it had listed, still under the monitor's
     * name. Nothing is asked of it. When the monitor comes back, its device path becomes the
     * display's key (see KeyOf), so the next look finds the list changed and detects again. */
    static bool NoMonitorDevice(const hdrctl::Screen& info) { return info.monitor_device_path.empty(); }

    /// Write an external monitor's backlight while HDR is on (copied from the service before each round)
    bool backlight_in_hdr = false;
    std::vector<PHYSICAL_MONITOR> physical_monitors;

    bool com_initialized = false;
    /// The last connection to WMI that failed: tried again no sooner than 30 s after it
    std::optional<clock::time_point> wmi_failed_at;
    ComPtr<IWbemServices> wmi;
    ComPtr<IWbemClassObject> wmi_set_brightness_params;

    Worker()
    {
        com_initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        if (com_initialized) {
            // Ignore failure: may have been called already
            CoInitializeSecurity(nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE,
                                 nullptr, EOAC_NONE, nullptr);
        }
    }

    ~Worker()
    {
        ReleasePhysicalMonitors();
        wmi_set_brightness_params.Reset();
        wmi.Reset();
        if (com_initialized)
            CoUninitialize();
    }

    void ReleasePhysicalMonitors()
    {
        if (!physical_monitors.empty())
            DestroyPhysicalMonitors(static_cast<DWORD>(physical_monitors.size()), physical_monitors.data());
        physical_monitors.clear();
        for (auto& d : displays)
            d.physical_monitor = nullptr;
    }

    //-----------------------------------------------------------------------
    // WMI

    bool ConnectWMI()
    {
        if (wmi)
            return true;
        // A failed connection is tried again after a while (the WMI service may not have been
        // ready yet, or was restarted), not at every detection: each attempt can take seconds
        if (!com_initialized || (wmi_failed_at && clock::now() - *wmi_failed_at < std::chrono::seconds(30)))
            return false;

        ComPtr<IWbemLocator> locator;
        HRESULT hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator,
                                      reinterpret_cast<void**>(&locator));
        if (SUCCEEDED(hr)) {
            Bstr ns(L"ROOT\\WMI");
            hr = locator->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &wmi);
        }
        if (FAILED(hr)) {
            wmi.Reset();
            if (!wmi_failed_at)
                hdrlog::Write("Brightness: no connection to WMI (0x%08lX); tried again after 30 s",
                              static_cast<unsigned long>(hr));
            wmi_failed_at = clock::now();
            return false;
        }
        wmi_failed_at.reset();
        CoSetProxyBlanket(wmi.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                          RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
        return true;
    }

    /// A call to WMI failed because the connection is gone (the service was restarted): it is
    /// let go, so the next call connects again
    void DropWMIIfLost(HRESULT hr)
    {
        if (hr == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) || hr == RPC_E_DISCONNECTED || hr == WBEM_E_TRANSPORT_FAILURE) {
            hdrlog::Write("Brightness: the connection to WMI was lost (0x%08lX); connecting again", static_cast<unsigned long>(hr));
            wmi_set_brightness_params.Reset();
            wmi.Reset();
        }
    }

    // Query instance names and current brightness of all WMI-controllable displays; `steps`: how
    // many steps each has, in the same order
    std::vector<std::pair<std::wstring, int>> QueryWMIBrightness(std::vector<unsigned>* steps = nullptr)
    {
        std::vector<std::pair<std::wstring, int>> result;
        if (!ConnectWMI())
            return result;

        ComPtr<IEnumWbemClassObject> enumerator;
        Bstr wql(L"WQL");
        Bstr query(L"SELECT InstanceName, CurrentBrightness, Active, Levels FROM WmiMonitorBrightness");
        HRESULT hr = wmi->ExecQuery(wql, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &enumerator);
        if (FAILED(hr)) {
            DropWMIIfLost(hr);
            return result;
        }
        CoSetProxyBlanket(enumerator.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                          RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);

        for (;;) {
            ComPtr<IWbemClassObject> obj;
            ULONG returned = 0;
            hr = enumerator->Next(5000, 1, &obj, &returned);
            if (hr != WBEM_S_NO_ERROR || returned == 0) {
                DropWMIIfLost(hr);
                break;
            }

            Variant name, value, active, levels;
            if (FAILED(obj->Get(L"InstanceName", 0, &name.v, nullptr, nullptr)) || name.v.vt != VT_BSTR)
                continue;
            if (SUCCEEDED(obj->Get(L"Active", 0, &active.v, nullptr, nullptr)) && active.v.vt == VT_BOOL
                && active.v.boolVal == VARIANT_FALSE)
                continue;
            if (FAILED(obj->Get(L"CurrentBrightness", 0, &value.v, nullptr, nullptr)))
                continue;
            if (FAILED(VariantChangeType(&value.v, &value.v, 0, VT_I4)))
                continue;
            result.emplace_back(name.v.bstrVal, static_cast<int>(value.v.lVal));
            if (steps) {
                bool known = SUCCEEDED(obj->Get(L"Levels", 0, &levels.v, nullptr, nullptr))
                    && SUCCEEDED(VariantChangeType(&levels.v, &levels.v, 0, VT_I4)) && levels.v.lVal > 1;
                steps->push_back(known ? unsigned(levels.v.lVal - 1) : 100u);
            }
        }
        return result;
    }

    bool SetWMIBrightness(const std::wstring& instance, int percent)
    {
        if (!ConnectWMI())
            return false;

        if (!wmi_set_brightness_params) {
            ComPtr<IWbemClassObject> cls;
            Bstr cls_name(L"WmiMonitorBrightnessMethods");
            if (HRESULT hr = wmi->GetObject(cls_name, 0, nullptr, &cls, nullptr); FAILED(hr)) {
                DropWMIIfLost(hr);
                return false;
            }
            ComPtr<IWbemClassObject> in_signature;
            if (FAILED(cls->GetMethod(L"WmiSetBrightness", 0, &in_signature, nullptr)) || !in_signature)
                return false;
            if (FAILED(in_signature->SpawnInstance(0, &wmi_set_brightness_params)))
                return false;
        }

        // Find the object path of the methods instance for this display
        ComPtr<IEnumWbemClassObject> enumerator;
        Bstr wql(L"WQL");
        Bstr query(L"SELECT __PATH, InstanceName FROM WmiMonitorBrightnessMethods");
        HRESULT hr = wmi->ExecQuery(wql, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &enumerator);
        if (FAILED(hr)) {
            DropWMIIfLost(hr);
            return false;
        }
        CoSetProxyBlanket(enumerator.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                          RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);

        bool success = false;
        for (;;) {
            ComPtr<IWbemClassObject> obj;
            ULONG returned = 0;
            hr = enumerator->Next(5000, 1, &obj, &returned);
            if (hr != WBEM_S_NO_ERROR || returned == 0) {
                DropWMIIfLost(hr);
                break;
            }
            Variant name, path;
            if (FAILED(obj->Get(L"InstanceName", 0, &name.v, nullptr, nullptr)) || name.v.vt != VT_BSTR)
                continue;
            if (_wcsicmp(name.v.bstrVal, instance.c_str()) != 0)
                continue;
            if (FAILED(obj->Get(L"__PATH", 0, &path.v, nullptr, nullptr)) || path.v.vt != VT_BSTR)
                continue;

            Variant timeout, brightness;
            timeout.v.vt = VT_I4;
            timeout.v.lVal = 0;
            brightness.v.vt = VT_UI1;
            brightness.v.bVal = static_cast<BYTE>(std::clamp(percent, 0, 100));
            wmi_set_brightness_params->Put(L"Timeout", 0, &timeout.v, 0);
            wmi_set_brightness_params->Put(L"Brightness", 0, &brightness.v, 0);
            Bstr method(L"WmiSetBrightness");
            hr = wmi->ExecMethod(path.v.bstrVal, method, 0, nullptr, wmi_set_brightness_params.Get(), nullptr, nullptr);
            success = SUCCEEDED(hr);
            if (!success)
                DropWMIIfLost(hr);
            break;
        }
        return success;
    }

    //-----------------------------------------------------------------------
    // DDC/CI

    void WaitDDC(Display& d)
    {
        auto next = d.ddc_last_command + ddc_command_interval;
        auto now = clock::now();
        if (now < next)
            std::this_thread::sleep_for(next - now);
    }

    //-- Raw DDC/CI through the NVIDIA driver (MCCS "Get VCP Feature" / "Set VCP Feature")

    /// One "Get VCP Feature" request for the brightness, and the reply as read; false when the
    /// driver refused either (`status`: its NvAPI status)
    static bool NvAskVCP(const nvddc::Display& nv, uint8_t (&reply)[12], int& status)
    {
        uint8_t msg[] = { 0x82, 0x01, VCP_BRIGHTNESS, 0x00 };
        uint8_t chk = 0x6E ^ 0x51;
        for (size_t i = 0; i + 1 < sizeof(msg); i++)
            chk ^= msg[i];
        msg[3] = chk;
        status = nvddc::Write(nv, msg, sizeof(msg));
        if (status != 0)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(45));
        status = nvddc::Read(nv, reply, sizeof(reply));
        return status == 0;
    }

    static std::optional<std::pair<DWORD, DWORD>> NvReadVCP(const nvddc::Display& nv, int& status)
    {
        uint8_t reply[12] = {};
        if (!NvAskVCP(nv, reply, status))
            return std::nullopt;
        // 6E 88 02 rc 10 type maxH maxL curH curL chk
        if (reply[0] != 0x6E || reply[2] != 0x02 || reply[3] != 0x00 || reply[4] != VCP_BRIGHTNESS)
            return std::nullopt;
        /* The length byte, and the checksum: the host's address (50) XOR every byte before it.
         * A reply that fails either is asked for once more and taken only when the second is
         * the same, byte for byte: a monitor whose firmware always sends a wrong checksum keeps
         * working, and a reply garbled on the way is not taken. */
        uint8_t chk = 0x50;
        for (int i = 0; i < 10; i++)
            chk ^= reply[i];
        if (reply[1] != 0x88 || chk != reply[10]) {
            uint8_t again[12] = {};
            std::this_thread::sleep_for(ddc_command_interval);
            if (!NvAskVCP(nv, again, status) || !std::equal(reply, reply + 11, again))
                return std::nullopt;
        }
        DWORD maximum = DWORD(reply[6]) << 8 | reply[7], current = DWORD(reply[8]) << 8 | reply[9];
        if (maximum == 0)
            return std::nullopt;
        return std::make_pair(current, maximum);
    }

    /// The NvAPI status (0: ok)
    static int NvWriteVCP(const nvddc::Display& nv, DWORD value)
    {
        uint8_t msg[] = { 0x84, 0x03, VCP_BRIGHTNESS, uint8_t(value >> 8), uint8_t(value), 0x00 };
        uint8_t chk = 0x6E ^ 0x51;
        for (size_t i = 0; i + 1 < sizeof(msg); i++)
            chk ^= msg[i];
        msg[5] = chk;
        return nvddc::Write(nv, msg, sizeof(msg));
    }

    /* Windows' route failed: is the monitor reachable over the GPU driver's I2C? (NVIDIA only:
     * only a display on an NVIDIA graphics adapter is tried.)
     * NVIDIA's list is matched by the EDID name. Two monitors of the same model have the same
     * name, so then the EDID's PnP id must match this display's device path as well, and an
     * output another display already uses is never taken twice. Still more than one: no guess.
     * One output left is no guess either while another display of this name on an NVIDIA
     * adapter is not bound through this route: the output may be that display's.
     * `quiet`: a failure isn't logged (the looks at a switched-off monitor, every few seconds).
     * `said`: what came of it, for the detection's line about this display. */
    enum class NvSaid
    {
        NoDriver,  ///< no NVIDIA driver: not asked
        NotNvidia, ///< the display is not on an NVIDIA graphics adapter: not asked
        NoOutput,  ///< NVIDIA lists no active output with this name: not asked
        Ambiguous, ///< more than one output could be it: not asked
        NoAnswer,  ///< asked, and it didn't answer
        Answers,
    };
    bool TryNvRoute(Display& d, bool quiet = false, NvSaid* said = nullptr, int* status_out = nullptr)
    {
        NvSaid ignored;
        NvSaid& result = said ? *said : ignored;
        result = NvSaid::NoDriver;
        if (!nvddc::Available())
            return false;
        if (!OnNvidia(d.info)) {
            result = NvSaid::NotNvidia;
            if (nv_refused.insert(d.key).second) {
                std::wstring adapter = d.info.adapter_device_path.empty() ? L"unknown" : DevicePathToInstanceId(d.info.adapter_device_path);
                Say("Brightness: %ls is not on an NVIDIA graphics adapter (adapter %ls); the NVIDIA I2C route is not tried for it",
                    d.info.name.c_str(), adapter.c_str());
            }
            return false;
        }
        result = NvSaid::NoOutput;
        std::vector<nvddc::Display> candidates;
        for (const auto& disp : nvddc::List()) {
            if (!disp.active || disp.name.empty() || disp.name != d.info.name)
                continue;
            bool taken = std::any_of(displays.begin(), displays.end(), [&](const Display& o) {
                return &o != &d && o.ddc_via_nv && o.nv.gpu == disp.gpu && o.nv.output == disp.output;
            });
            if (!taken)
                candidates.push_back(disp);
        }
        if (candidates.size() > 1) {
            std::vector<nvddc::Display> same_id;
            std::wstring path = ToUpper(d.info.monitor_device_path);
            for (const auto& disp : candidates) {
                std::wstring pnp(disp.edid_id.begin(), disp.edid_id.end());
                if (!pnp.empty() && path.find(L"#" + ToUpper(pnp) + L"#") != std::wstring::npos)
                    same_id.push_back(disp);
            }
            if (same_id.size() != 1) {
                if (!quiet)
                    Say("Brightness: %ls: %zu NVIDIA outputs with this name; not guessing which", d.info.name.c_str(),
                        candidates.size());
                result = NvSaid::Ambiguous;
                return false;
            }
            candidates = std::move(same_id);
        }
        if (candidates.size() == 1) {
            std::wstring pnp(candidates[0].edid_id.begin(), candidates[0].edid_id.end());
            std::wstring tag = pnp.empty() ? std::wstring() : L"#" + ToUpper(pnp) + L"#";
            bool other = std::any_of(displays.begin(), displays.end(), [&](const Display& o) {
                if (&o == &d || o.info.name != d.info.name || o.ddc_via_nv || !OnNvidia(o.info))
                    return false;
                std::wstring path = ToUpper(o.info.monitor_device_path);
                return tag.empty() || path.empty() || path.find(tag) != std::wstring::npos;
            });
            if (other) {
                if (!quiet)
                    Say("Brightness: %ls: another display of this name is on an NVIDIA adapter; not guessing which the NVIDIA output is",
                        d.info.name.c_str());
                result = NvSaid::Ambiguous;
                return false;
            }
        }
        for (const auto& disp : candidates) {
            /* A monitor busy with something else (the mode change of an HDR switch, which starts
             * a detection) can answer with something that is not a brightness reply: the I2C
             * transfer succeeds (status 0) and the reply is refused. Asked up to three times, as
             * Windows' route is; a quiet look (a monitor that may be switched off) asks once. */
            int status = 0;
            auto value = NvReadVCP(disp, status);
            for (int attempt = 1; attempt < 3 && !value && !quiet; attempt++) {
                std::this_thread::sleep_for(ddc_command_interval);
                value = NvReadVCP(disp, status);
            }
            if (status_out)
                *status_out = status;
            result = value ? NvSaid::Answers : NvSaid::NoAnswer;
            if (!value) {
                if (!quiet)
                    Say("Brightness: %ls doesn't answer over the NVIDIA I2C route either (status %d)", d.info.name.c_str(), status);
                return false;
            }
            d.nv = disp;
            d.ddc_via_nv = true;
            d.ddc_ok = true;
            d.ddc_max = value->second;
            d.ddc_percent = DdcToPercent(value->first, value->second);
            Say("Brightness: %ls answers DDC/CI over the NVIDIA I2C route (%d of %lu); using that", d.info.name.c_str(),
                *d.ddc_percent, d.ddc_max);
            return true;
        }
        return false;
    }

    std::optional<std::pair<DWORD, DWORD>> ReadDDC(Display& d, DWORD* last_error = nullptr)
    {
        if (d.ddc_via_nv) {
            for (int attempt = 0; attempt < 3; attempt++) {
                WaitDDC(d);
                int status = 0;
                auto value = NvReadVCP(d.nv, status);
                d.ddc_last_command = clock::now();
                if (value)
                    return value;
            }
            return std::nullopt;
        }
        if (!d.physical_monitor)
            return std::nullopt;
        // DDC/CI is notoriously flaky; retry a few times
        for (int attempt = 0; attempt < 3; attempt++) {
            WaitDDC(d);
            DWORD current = 0, maximum = 0;
            SetLastError(0);
            BOOL ok = GetVCPFeatureAndVCPFeatureReply(d.physical_monitor, VCP_BRIGHTNESS, nullptr, &current, &maximum);
            if (!ok && last_error)
                *last_error = GetLastError();
            d.ddc_last_command = clock::now();
            if (ok && maximum > 0)
                return std::make_pair(current, maximum);
        }
        return std::nullopt;
    }

    /// `why`: what failed, for the log ("status 1", "error 31")
    bool WriteDDC(Display& d, int percent, std::string* why = nullptr)
    {
        DWORD value = DdcFromPercent(percent, d.ddc_max);
        if (d.ddc_via_nv) {
            int status = 0;
            for (int attempt = 0; attempt < 2; attempt++) {
                WaitDDC(d);
                status = NvWriteVCP(d.nv, value);
                d.ddc_last_command = clock::now();
                if (status == 0)
                    return true;
            }
            if (why)
                *why = "status " + std::to_string(status);
            return false;
        }
        if (!d.physical_monitor) {
            if (why)
                *why = "no physical monitor handle";
            return false;
        }
        DWORD error = 0;
        for (int attempt = 0; attempt < 2; attempt++) {
            WaitDDC(d);
            SetLastError(0);
            BOOL ok = SetVCPFeature(d.physical_monitor, VCP_BRIGHTNESS, value);
            error = ok ? 0 : GetLastError();
            d.ddc_last_command = clock::now();
            if (ok)
                return true;
        }
        if (why)
            *why = "error " + std::to_string(error);
        return false;
    }

    //-----------------------------------------------------------------------

    /// An external monitor without any brightness route after the last detection (monitors
    /// coming out of standby, or still handshaking at logon, often answer a little later)
    bool ddc_missing = false;

    void Detect()
    {
        // Keep previously known values, so the UI doesn't flicker
        std::map<std::wstring, std::pair<std::optional<int>, std::optional<int>>> old_percent;
        for (const auto& d : displays)
            old_percent[d.key] = { d.percent, d.sdr_percent };

        ReleasePhysicalMonitors();
        displays.clear();
        ddc_missing = false;

        for (auto& info : hdrctl::ListScreens(&listing_complete)) {
            Display d;
            d.key = KeyOf(info);
            d.info = std::move(info);
            if (auto it = old_percent.find(d.key); it != old_percent.end())
                std::tie(d.percent, d.sdr_percent) = it->second;
            displays.push_back(std::move(d));
        }

        // Physical monitors for DDC/CI, keyed by GDI device name
        struct EnumContext
        {
            Worker* self;
            std::map<std::wstring, std::vector<HANDLE>> physical_by_device;
            std::wstring primary_device; ///< the GDI name of the primary display
        } ctx { this, {}, {} };
        EnumDisplayMonitors(
            nullptr, nullptr,
            [](HMONITOR monitor, HDC, LPRECT, LPARAM param) -> BOOL {
                auto* ctx = reinterpret_cast<EnumContext*>(param);
                MONITORINFOEXW mi = {};
                mi.cbSize = sizeof(mi);
                if (!GetMonitorInfoW(monitor, &mi))
                    return TRUE;
                // Windows' primary display: the one at the desktop's origin
                if (mi.dwFlags & MONITORINFOF_PRIMARY)
                    ctx->primary_device = ToUpper(mi.szDevice);
                DWORD num = 0;
                if (!GetNumberOfPhysicalMonitorsFromHMONITOR(monitor, &num) || num == 0)
                    return TRUE;
                std::vector<PHYSICAL_MONITOR> pm(num);
                if (!GetPhysicalMonitorsFromHMONITOR(monitor, num, pm.data()))
                    return TRUE;
                auto& handles = ctx->physical_by_device[ToUpper(mi.szDevice)];
                for (const auto& m : pm) {
                    ctx->self->physical_monitors.push_back(m);
                    handles.push_back(m.hPhysicalMonitor);
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&ctx));
        auto& physical_by_device = ctx.physical_by_device;
        for (auto& d : displays)
            d.primary = !ctx.primary_device.empty() && ToUpper(d.info.gdi_device_name) == ctx.primary_device;

        /* Each listed display, one line each about what was found, whatever it is: a start or
         * a detection with the monitors switched off must say what it saw. Said again only when
         * something in it changed (SayIfChanged); a display that went is forgotten, so it is
         * said again when it comes back. */
        std::vector<std::string> lines;
        held_lines = &lines;
        struct StopHolding
        {
            std::vector<std::string>*& held;
            ~StopHolding() { held = nullptr; }
        } stop_holding { held_lines };
        std::erase_if(last_found, [&](const auto& e) {
            return std::none_of(displays.begin(), displays.end(), [&](const Display& d) { return d.key == e.first; });
        });
        for (auto& d : displays) {
            const Known* before = FindKnown(d);
            const char* remembered = !before ? "no" : before->this_run ? "yes, in this run" : "yes, from an earlier run";
            // What Windows says of it: whether a monitor is behind it, the connection, virtual or not
            bool no_monitor = NoMonitorDevice(d.info);
            std::wstring about = no_monitor ? L"monitor device none" : L"monitor device listed";
            // The number only where the connection has no name
            const wchar_t* connection = ConnectionName(d.info.output_technology);
            about += L", connection " + std::wstring(connection);
            if (!wcscmp(connection, L"unknown"))
                about += L" (" + std::to_wstring(d.info.output_technology) + L")";
            if (!d.info.virtual_display)
                about += L", not virtual";
            else if (d.info.output_technology == UINT32(DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_VIRTUAL))
                about += L", virtual (indirect virtual)";
            else
                about += L", virtual (adapter enumerated by software: " + DevicePathToInstanceId(d.info.adapter_device_path) + L")";
            if (d.info.internal) {
                Say("Brightness: found %ls: %ls; built in (Windows' own brightness, no DDC/CI)", d.info.name.c_str(), about.c_str());
                SayIfChanged(d.key, "built in");
                continue;
            }
            /* No entry at all from Windows' physical monitor list is no reason to skip the
             * NVIDIA route: a monitor switched off can be listed by Windows without one (the
             * detection then used to say nothing at all about it). A display with no monitor
             * device is not asked on either route: nothing is there to answer. */
            const char* handle = "none (no physical monitor listed for it)";
            const char* through_windows = "not asked";
            DWORD windows_error = 0;
            auto it = physical_by_device.find(ToUpper(d.info.gdi_device_name));
            /* Displays that duplicate one another share one GDI device, and Windows does not say
             * which of its physical monitors is which: a display there gets only the one whose
             * description is its name, when no other handle and no other display there has that
             * name; else none (no DDC/CI through Windows), rather than another monitor's */
            auto same_device = [&](const Display& o) { return ToUpper(o.info.gdi_device_name) == ToUpper(d.info.gdi_device_name); };
            bool duplicated = std::count_if(displays.begin(), displays.end(), same_device) > 1;
            HANDLE by_name = nullptr;
            auto same_name = [&](const Display& o) { return same_device(o) && o.info.name == d.info.name; };
            if (duplicated && it != physical_by_device.end() && std::count_if(displays.begin(), displays.end(), same_name) == 1) {
                int matches = 0;
                for (const auto& m : physical_monitors)
                    if (std::find(it->second.begin(), it->second.end(), m.hPhysicalMonitor) != it->second.end()
                        && d.info.name == m.szPhysicalMonitorDescription) {
                        by_name = m.hPhysicalMonitor;
                        matches++;
                    }
                if (matches != 1)
                    by_name = nullptr;
            }
            if (no_monitor) {
                if (it != physical_by_device.end() && !it->second.empty())
                    handle = "listed for its display, not used (no monitor device)";
            } else if (duplicated && !by_name) {
                if (it != physical_by_device.end() && !it->second.empty())
                    handle = "not used (displays duplicate one another, and none is named as this one)";
                d.duplicated = true;
            } else if (it != physical_by_device.end() && !it->second.empty()) {
                d.physical_monitor = duplicated ? by_name : it->second.front();
                if (!duplicated)
                    it->second.erase(it->second.begin());
                handle = d.physical_monitor ? "given" : "null";

                DWORD error = 0;
                auto started = clock::now();
                if (auto value = ReadDDC(d, &error)) {
                    d.ddc_ok = true;
                    d.ddc_max = value->second;
                    d.ddc_percent = DdcToPercent(value->first, value->second);
                }
                auto took = std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - started).count();
                windows_error = error;
                if (d.ddc_ok)
                    Say("Brightness: %ls hdr=%d DDC/CI ok (%d of %lu)", d.info.name.c_str(), int(d.info.state == hdrctl::State::On),
                        *d.ddc_percent, d.ddc_max);
                else
                    Say("Brightness: %ls hdr=%d DDC/CI not available through Windows (error %lu after %lld ms%s)", d.info.name.c_str(),
                        int(d.info.state == hdrctl::State::On), error, static_cast<long long>(took),
                        d.physical_monitor ? "" : "; GetPhysicalMonitorsFromHMONITOR gave a null handle for it");
                if (d.physical_monitor)
                    through_windows = d.ddc_ok ? "answers" : "no answer";
            }
            std::string nv_text = "not tried (Windows' route answers)";
            NvSaid said = NvSaid::NoDriver;
            if (no_monitor) {
                nv_text = "not tried (no monitor device)";
            } else if (!d.ddc_ok) {
                int status = 0;
                TryNvRoute(d, false, &said, &status);
                switch (said) {
                case NvSaid::NoDriver: nv_text = "not tried (no NVIDIA driver)"; break;
                case NvSaid::NotNvidia: nv_text = "not tried (not on an NVIDIA adapter)"; break;
                case NvSaid::NoOutput: nv_text = "tried: NVIDIA lists no active output with this name"; break;
                case NvSaid::Ambiguous: nv_text = "tried: more than one NVIDIA output could be it, not guessed"; break;
                case NvSaid::NoAnswer: nv_text = "tried: no answer (status " + std::to_string(status) + ")"; break;
                case NvSaid::Answers: nv_text = "tried: answers"; break;
                }
            }
            if (!d.ddc_ok)
                ddc_missing = true;
            Say("Brightness: found %ls: %ls; physical monitor handle %s, DDC/CI through Windows %s, NVIDIA route %s; "
                "remembered as answering: %s",
                d.info.name.c_str(), about.c_str(), handle, through_windows, nv_text.c_str(), remembered);
            // What was found, without the times and the brightness, which change at every look
            char found[64];
            snprintf(found, sizeof(found), "hdr %d, error %lu, %s", int(d.info.state == hdrctl::State::On), windows_error,
                     d.ddc_via_nv ? "nvidia" : "");
            SayIfChanged(d.key, lines.empty() ? std::string() : lines.back() + found);
            if (d.ddc_ok) {
                Answered(d);
            } else if (before && !no_monitor) {
                /* Silent counts only when it was asked on the route it answered on: a monitor
                 * that answers only over NVIDIA's route says nothing through Windows even when
                 * it is on. NVIDIA no longer listing it (switched off) counts as asked. */
                bool nv_asked = said == NvSaid::NoAnswer || said == NvSaid::NoOutput;
                d.silent = before->via_nv ? nv_asked : d.physical_monitor != nullptr;
            }
        }

        // WMI brightness (built-in displays)
        std::vector<unsigned> wmi_steps;
        auto wmi_values = QueryWMIBrightness(&wmi_steps);
        std::vector<bool> wmi_used(wmi_values.size());
        for (auto& d : displays) {
            auto instance_id = DevicePathToInstanceId(d.info.monitor_device_path);
            for (size_t i = 0; i < wmi_values.size(); i++) {
                if (!wmi_used[i] && WmiInstanceToInstanceId(wmi_values[i].first) == instance_id) {
                    d.wmi_instance = wmi_values[i].first;
                    d.wmi_steps = wmi_steps[i];
                    wmi_used[i] = true;
                    break;
                }
            }
        }
        // Fallback: if the instance names couldn't be matched, assume they belong to built-in displays
        for (auto& d : displays) {
            if (!d.info.internal || !d.wmi_instance.empty())
                continue;
            for (size_t i = 0; i < wmi_values.size(); i++) {
                if (!wmi_used[i]) {
                    d.wmi_instance = wmi_values[i].first;
                    d.wmi_steps = wmi_steps[i];
                    wmi_used[i] = true;
                    break;
                }
            }
        }
    }

    /// A laptop's panel without its brightness: WMI may not have been ready yet (right after signing
    /// in, or a lid just opened), so a detection is owed as for a monitor that didn't answer
    bool PanelMissing() const
    {
        return std::any_of(displays.begin(), displays.end(), [](const Display& d) { return d.info.internal && d.wmi_instance.empty(); });
    }

    /* An external monitor that can do HDR has two controls, whatever the HDR state: its
     * backlight (DDC/CI) and the SDR content brightness. Which of them does something depends
     * on the state (Applies). Built-in displays keep the one they have always had, Windows'
     * own brightness. */
    Method GetMethod(const Display& d, Kind kind) const
    {
        if (kind == Kind::SdrContent)
            return d.info.state != hdrctl::State::Unavailable && d.wmi_instance.empty() && !d.sdr_write_failed
                ? Method::SdrWhite
                : Method::None;
        if (!d.wmi_instance.empty())
            return Method::WMI;
        if (d.ddc_ok)
            return Method::DDC;
        return Method::None;
    }

    /* SDR content brightness only means something while HDR is on. A monitor's backlight with
     * HDR on: most monitors ignore it in HDR (they run their panel at full power and map the
     * picture themselves), so it is only written when the user asked for that, and not on a
     * monitor that was then seen to ignore it. */
    bool Applies(const Display& d, Kind kind) const
    {
        bool hdr_on = d.info.state == hdrctl::State::On;
        switch (GetMethod(d, kind)) {
        case Method::SdrWhite:
            return hdr_on;
        case Method::DDC:
            return !hdr_on || (backlight_in_hdr && !d.ddc_hdr_locked);
        case Method::WMI:
            return true;
        case Method::None:
            break;
        }
        return false;
    }

    void ReadAll()
    {
        struct ClearProbed
        {
            std::vector<Display>& displays;
            ~ClearProbed()
            {
                for (auto& d : displays)
                    d.ddc_percent.reset();
            }
        } clear_probed { displays };

        std::vector<std::pair<std::wstring, int>> wmi_values;
        bool wmi_queried = false;

        /* Each display's own HDR state, read again: one display can be switched (in Windows'
         * settings, by a game) while the PC as a whole stays "on", which starts no detection */
        for (const auto& screen : hdrctl::ListScreens()) {
            for (auto& d : displays)
                if (d.info.id == screen.id)
                    d.info.state = screen.state;
        }

        for (auto& d : displays) {
            switch (GetMethod(d, Kind::Backlight)) {
            case Method::None:
                d.percent.reset();
                break;
            case Method::WMI:
                if (!wmi_queried) {
                    wmi_values = QueryWMIBrightness();
                    wmi_queried = true;
                }
                for (const auto& [name, value] : wmi_values) {
                    if (name == d.wmi_instance)
                        d.percent = std::clamp(value, 0, 100);
                }
                break;
            case Method::DDC:
                if (d.ddc_percent) {
                    // Just read during detection
                    d.percent = d.ddc_percent;
                } else if (auto value = ReadDDC(d)) {
                    d.ddc_max = value->second;
                    d.percent = DdcToPercent(value->first, value->second);
                    Answered(d);
                }
                break;
            case Method::SdrWhite:
                break;
            }
            // (with HDR off the level Windows keeps is read where it can be; else the last one stays)
            if (GetMethod(d, Kind::SdrContent) != Method::SdrWhite) {
                d.sdr_percent.reset();
            } else if (auto nits = hdrctl::ReadSdrWhite(d.info.id)) {
                d.nits = *nits;
                d.sdr_percent = std::clamp(static_cast<int>(std::lround((*nits - hdrctl::kSdrWhiteMinNits) * 100.f
                                                                         / (hdrctl::kSdrWhiteMaxNits - hdrctl::kSdrWhiteMinNits))),
                                           0, 100);
            }
        }
    }

    /// `missed`: a linked slider's value that did not reach this display when it was set
    bool Apply(const std::wstring& key, Kind kind, int percent, bool missed = false)
    {
        percent = std::clamp(percent, 0, 100);
        for (auto& d : displays) {
            if (d.key != key)
                continue;
            if (!Applies(d, kind))
                return false; // not shown: nothing is written
            bool ok = false;
            std::string why = "failed";
            const char* route = "";
            switch (GetMethod(d, kind)) {
            case Method::None:
                break;
            case Method::WMI:
                route = " through Windows' own brightness";
                ok = SetWMIBrightness(d.wmi_instance, percent);
                break;
            case Method::DDC:
                route = d.ddc_via_nv ? " over the NVIDIA I2C route" : " over DDC/CI through Windows";
                if (!WriteDDC(d, percent, &why))
                    why = "failed (" + why + ")";
                else
                    ok = true;
                if (d.info.state == hdrctl::State::On) {
                    // Check the monitor actually took the value
                    auto back = ok ? ReadDDC(d) : std::nullopt;
                    int got = back ? DdcToPercent(back->first, back->second) : -1;
                    bool stuck = !ok || (back && !DdcTaken(percent, d.ddc_max, back->first, back->second));
                    if (stuck) {
                        hdrlog::Write("Brightness: %ls DDC/CI in HDR: wrote %d%%, %s %d%%", d.info.name.c_str(), percent,
                                      ok ? "read back" : "write failed, last", got);
                        /* Then its backlight slider goes while HDR is on; the SDR content
                         * brightness stays */
                        if (++d.ddc_hdr_failures >= 2) {
                            d.ddc_hdr_locked = true;
                            hdrlog::Write("Brightness: %ls ignores DDC/CI brightness in HDR mode, backlight slider left out in HDR",
                                          d.info.name.c_str());
                        }
                        if (ok)
                            why = "not taken (read back " + std::to_string(got) + "%)";
                        ok = false;
                    } else {
                        d.ddc_hdr_failures = 0;
                    }
                } else if (ok && missed) {
                    /* (a monitor whose control has just come back may still be busy with a mode
                     * change: the transfer goes through and the command is dropped, so the value
                     * counts as reached only once it is read back) */
                    auto back = ReadDDC(d);
                    int got = back ? DdcToPercent(back->first, back->second) : -1;
                    if (!back || !DdcTaken(percent, d.ddc_max, back->first, back->second)) {
                        why = back ? "not taken (read back " + std::to_string(got) + "%)" : "not read back";
                        ok = false;
                    }
                }
                break;
            case Method::SdrWhite:
                {
                    float nits = hdrctl::kSdrWhiteMinNits + percent * (hdrctl::kSdrWhiteMaxNits - hdrctl::kSdrWhiteMinNits) / 100.f;
                    ok = hdrctl::WriteSdrWhite(d.info.id, nits);
                    why = "refused by Windows";
                    if (ok) {
                        d.nits = nits;
                        sdr_written = true;
                    } else if (!d.sdr_write_failed) {
                        d.sdr_write_failed = true;
                        hdrlog::Write("Brightness: %ls: Windows refused the SDR content brightness request (build %lu); "
                                      "shown as not adjustable",
                                      d.info.name.c_str(), winbuild::Current());
                    }
                }
                break;
            }
            if (ok)
                (kind == Kind::SdrContent ? d.sdr_percent : d.percent) = percent;
            NoteWrite(d, kind, percent, route, !ok,
                      (ok ? std::string("ok") : why) + (missed ? " (the linked value, which it missed while it had no control)" : ""));
            return ok;
        }
        return false;
    }

    /* What the latest write of each display and kind did, said in the log once the writes to
     * it have stopped for a moment (a slider let go, the last turn of the wheel), never once
     * per step of a drag; a write that fails is said at once, the first of a row of them, as
     * that is the line a report needs. */
    struct Written
    {
        std::string line;
        std::string said; ///< the line last said for it (a failure said at once isn't said twice)
        bool failed = false;
        clock::time_point at;
    };
    std::map<std::pair<std::wstring, Kind>, Written> written;
    static constexpr auto write_quiet = std::chrono::seconds(1);

    void NoteWrite(const Display& d, Kind kind, int percent, const char* route, bool failed, const std::string& outcome)
    {
        char line[512];
        if (kind == Kind::SdrContent)
            snprintf(line, sizeof(line), "Brightness: %ls SDR content brightness set to %d%% (%ld nits): %s", d.info.name.c_str(), percent,
                     std::lround(hdrctl::kSdrWhiteMinNits + percent * (hdrctl::kSdrWhiteMaxNits - hdrctl::kSdrWhiteMinNits) / 100.f),
                     outcome.c_str());
        else
            snprintf(line, sizeof(line), "Brightness: %ls backlight set to %d%%%s: %s", d.info.name.c_str(), percent, route,
                     outcome.c_str());
        auto& w = written[{ d.key, kind }];
        w.line = line;
        w.at = clock::now();
        if (failed && !w.failed) {
            hdrlog::Write("%s", line);
            w.said = line;
        }
        w.failed = failed;
    }

    /// When the next quiet write is due to be said
    std::optional<clock::time_point> SayWrittenAt() const
    {
        std::optional<clock::time_point> at;
        for (const auto& [target, w] : written)
            if (!at || w.at + write_quiet < *at)
                at = w.at + write_quiet;
        return at;
    }

    void SayWritten()
    {
        auto now = clock::now();
        std::erase_if(written, [&](const auto& e) {
            const Written& w = e.second;
            if (now - w.at < write_quiet)
                return false;
            if (w.line != w.said)
                hdrlog::Write("%s", w.line.c_str());
            return true;
        });
    }

    //-----------------------------------------------------------------------
    // Whether any display is on ("lights out" for monitors switched off with their own buttons)

    /* A known monitor that had no brightness route at the last detection, asked again on the
     * route it answered on last. NVIDIA's list is read again every fifth time, as its handles
     * change when cables do, and every time for a monitor remembered from an earlier run (no
     * handle of this run yet). When it answers, its brightness control is back as after a
     * detection. Nothing: it could not be asked (no handle for it), so nothing is known. */
    std::optional<bool> LookAgain(Display& d, const Known& known)
    {
        d.lost_probes++;
        std::optional<std::pair<DWORD, DWORD>> value;
        const char* route = "";
        if (known.via_nv) {
            if (!known.nv_valid || d.lost_probes % 5 == 0) {
                NvSaid said = NvSaid::NoDriver;
                if (TryNvRoute(d, true, &said)) {
                    d.percent = std::exchange(d.ddc_percent, std::nullopt);
                    return true; // (TryNvRoute has logged it)
                }
                if (!known.nv_valid) {
                    // (NVIDIA no longer listing it counts as silent, as in a detection)
                    if (said == NvSaid::NoAnswer || said == NvSaid::NoOutput)
                        return false;
                    return std::nullopt;
                }
                // The output it had is no longer listed with its name: that output may now be
                // another monitor's, so it is not asked
                if (said == NvSaid::NoOutput)
                    return false;
                if (said == NvSaid::NotNvidia)
                    return std::nullopt;
            }
            d.nv = known.nv;
            d.ddc_via_nv = true;
            value = ReadDDC(d);
            route = " over the NVIDIA I2C route";
            if (!value) {
                d.ddc_via_nv = false;
                d.nv = {};
            }
        } else {
            if (!d.physical_monitor)
                return std::nullopt;
            value = ReadDDC(d);
        }
        if (!value)
            return false;
        d.ddc_ok = true;
        d.ddc_max = value->second;
        d.percent = DdcToPercent(value->first, value->second);
        hdrlog::Write("Brightness: %ls answers DDC/CI%s again (%d of %lu)", d.info.name.c_str(), route, *d.percent, d.ddc_max);
        return true;
    }

    /* One look at whether the monitors are still there, between detections: Windows' list of
     * displays (no DDC/CI for that), then one brightness read from each listed monitor known to
     * answer (ReadDDC retries a failed read twice). It only reads: nothing on a monitor is
     * changed. False: the list is no longer the one detected last, and a detection follows.
     * A list Windows could not give in full is judged "something is on" with no detection, so
     * a display Windows can't name doesn't bring one every few seconds. */
    bool Probe()
    {
        bool complete = false;
        auto screens = hdrctl::ListScreens(&complete);
        listing_complete = complete;
        if (!complete)
            return true;
        if (screens.size() != displays.size())
            return false;
        for (const auto& screen : screens) {
            std::wstring key = KeyOf(screen);
            if (std::none_of(displays.begin(), displays.end(), [&](const Display& d) { return d.key == key; }))
                return false;
        }
        for (auto& d : displays) {
            const Known* known = FindKnown(d);
            if (d.info.internal || !known || NoMonitorDevice(d.info))
                continue;
            std::optional<bool> answers;
            if (d.ddc_ok) {
                auto value = ReadDDC(d);
                if (value) {
                    d.ddc_max = value->second;
                    int percent = DdcToPercent(value->first, value->second);
                    shown_changed |= d.percent != percent; // (changed with the monitor's own buttons)
                    d.percent = percent;
                }
                answers = value.has_value();
            } else {
                answers = LookAgain(d, *known);
                shown_changed |= answers.value_or(false); // its brightness control is back
            }
            if (answers.value_or(false))
                Answered(d);
            else
                d.silent = answers.has_value(); // not asked: nothing known, it counts as on
        }
        return true;
    }

    /* The judgement after a detection or a look. A display counts as on unless it is virtual
     * (see ListScreens), is listed with no monitor device behind it (see NoMonitorDevice), or
     * is a monitor that answered DDC/CI earlier (in this run or an earlier one) and was silent
     * when asked this time; a monitor never seen answering always counts as on, as nothing can
     * be known about it. A list Windows could not give in full counts as "something is on".
     * "None on" only holds once it has been seen in two looks in a row, at least a few seconds
     * apart, so one hiccup does nothing; one display counting as on ends it at once. Where it
     * rests on a monitor's silence, nobody may be using the PC meanwhile. */
    void Judge(bool complete)
    {
        bool any_silent = false;
        std::wstring on_because;
        std::vector<std::wstring> off_because;
        bool dark = complete;
        if (!complete)
            on_because = L"Windows' list of displays could not be read in full";
        if (displays.empty())
            off_because.push_back(L"Windows lists no display");
        for (const auto& d : displays) {
            if (d.info.virtual_display) {
                off_because.push_back(d.info.name + L" is virtual");
                continue;
            }
            if (NoMonitorDevice(d.info)) {
                off_because.push_back(d.info.name + L" is listed with no monitor behind it");
                continue;
            }
            if (d.silent) {
                any_silent = true;
                off_because.push_back(d.info.name + L" does not answer");
                continue;
            }
            dark = false;
            if (on_because.empty())
                on_because = !FindKnown(d) ? d.info.name + L" is listed (never seen answering DDC/CI, so it counts as on)"
                    : d.ddc_ok             ? d.info.name + L" answers again"
                                           : d.info.name + L" could not be asked, so it counts as on";
        }
        // (a monitor remembered from an earlier run and not listed now may be long gone: not named)
        for (const auto& [key, known] : answered) {
            if (known.this_run && !Lists(key, known))
                off_because.push_back(known.name + L" is gone");
        }

        if (!dark) {
            dark_rounds = 0;
            if (none_on) {
                none_on = false;
                why = on_because;
            }
            return;
        }
        auto now = clock::now();
        uint64_t now_ms = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count());
        if (dark_rounds++ == 0) {
            dark_since = now;
            silent_monitors.Start(now_ms);
        }
        if (any_silent) {
            LASTINPUTINFO input = { sizeof(input) };
            uint64_t age = GetLastInputInfo(&input) ? GetTickCount() - input.dwTime : SilentMonitors::kQuiet;
            switch (silent_monitors.Look(now_ms, age)) {
            case SilentMonitors::Says::Off:
                break;
            case SilentMonitors::Says::Wait:
                return;
            case SilentMonitors::Says::InUse:
                ForgetSilent();
                dark_rounds = 0;
                if (none_on) {
                    none_on = false;
                    why = L"the PC is being used, so a silent monitor counts as on";
                }
                return;
            }
        }
        if (!none_on && dark_rounds >= 2 && now - dark_since >= confirm_after) {
            none_on = true;
            why.clear();
            for (const auto& part : off_because)
                why += (why.empty() ? L"" : L", ") + part;
        }
    }

    /* Silent monitors while the PC is being used are not switched off: DDC/CI was switched off in
     * their menu, or a KVM switch, dock or adapter does not pass it on (see SilentMonitors). They
     * are forgotten (and so is what was stored), so they count as on from now on, as ones never
     * seen answering do; each is remembered again when it answers. */
    void ForgetSilent()
    {
        for (auto& d : displays) {
            if (!d.silent)
                continue;
            d.silent = false;
            if (const Known* known = FindKnown(d)) {
                hdrlog::Write("Brightness: %ls does not answer DDC/CI while the PC is being used; no longer counted as switched off",
                              d.info.name.c_str());
                std::erase_if(answered, [&](const auto& e) { return &e.second == known; });
            }
        }
        SaveKnown();
    }

    /// The judgement starts afresh (the watch was switched): every display counts as on again,
    /// or, with `dark`, none does (Windows' list said so: see NoDisplayOn) until a look finds one
    void ForgetPresence(bool dark)
    {
        dark_rounds = 0;
        none_on = dark;
        why.clear();
    }

    std::vector<DisplayState> BuildState() const
    {
        std::vector<DisplayState> result;
        for (const auto& d : displays) {
            DisplayState s;
            s.key = d.key;
            s.name = d.info.name;
            s.internal = d.info.internal;
            s.virtual_display = d.info.virtual_display;
            s.duplicated = d.duplicated && !d.ddc_ok;
            s.primary = d.primary;
            s.hdr_state = d.info.state;
            s.backlight.method = GetMethod(d, Kind::Backlight);
            s.backlight.percent = s.backlight.method != Method::None ? d.percent : std::nullopt;
            s.backlight.applies = Applies(d, Kind::Backlight);
            s.backlight.steps = s.backlight.method == Method::DDC ? d.ddc_max
                : s.backlight.method == Method::WMI               ? d.wmi_steps
                                                                  : 100;
            s.sdr.method = GetMethod(d, Kind::SdrContent);
            s.sdr.percent = s.sdr.method != Method::None ? d.sdr_percent : std::nullopt;
            s.sdr.applies = Applies(d, Kind::SdrContent);
            s.nits = d.nits;
            result.push_back(std::move(s));
        }
        return result;
    }
};

Service::Service(HWND notify_wnd, UINT notify_msg, bool remember)
    : notify_wnd(notify_wnd), notify_msg(notify_msg), remember(remember)
{
    thread = std::thread([this]() { ThreadFunc(); });
}

Service::~Service()
{
    {
        std::lock_guard lock(mutex);
        quit = true;
    }
    cond.notify_all();
    if (thread.joinable())
        thread.join();
}

void Service::Refresh(bool redetect)
{
    {
        std::lock_guard lock(mutex);
        want_refresh = true;
        want_redetect |= redetect;
    }
    cond.notify_all();
}

void Service::SetBrightness(const std::wstring& key, Kind kind, int percent)
{
    {
        std::lock_guard lock(mutex);
        pending[{ key, kind }] = percent;
        // Optimistically update the state, so readers see the new value right away
        for (auto& s : state) {
            if (s.key == key && s.Of(kind).method != Method::None && s.Of(kind).applies)
                s.Of(kind).percent = percent;
        }
    }
    cond.notify_all();
}

void Service::SetBrightnessAll(Kind kind, int percent)
{
    {
        std::lock_guard lock(mutex);
        std::erase_if(pending, [kind](const auto& p) { return p.first.second == kind; });
        pending_all[kind] = percent;
        for (auto& s : state) {
            if (s.Of(kind).method != Method::None && s.Of(kind).applies)
                s.Of(kind).percent = percent;
        }
    }
    cond.notify_all();
}

void Service::SetBacklightInHdr(bool on)
{
    {
        std::lock_guard lock(mutex);
        if (backlight_in_hdr == on)
            return;
        backlight_in_hdr = on;
        want_refresh = true; // (the state says what applies: published again)
    }
    cond.notify_all();
}

void Service::SetWatch(Watch new_watch, bool none_on)
{
    {
        std::lock_guard lock(mutex);
        if (watch == new_watch)
            return;
        // Normal and Quick only differ in how often; starting or stopping starts afresh
        if (watch == Watch::Off || new_watch == Watch::Off) {
            watch_epoch++;
            start_none_on = new_watch != Watch::Off && none_on;
            presence = {};
            presence.none_on = start_none_on;
        }
        watch = new_watch;
    }
    cond.notify_all();
}

Presence Service::GetPresence() const
{
    std::lock_guard lock(mutex);
    return presence;
}

std::vector<DisplayState> Service::GetState() const
{
    std::lock_guard lock(mutex);
    return state;
}

bool Service::IsReady() const
{
    std::lock_guard lock(mutex);
    return ready;
}

void Service::PublishState(std::vector<DisplayState> new_state)
{
    {
        std::lock_guard lock(mutex);
        // Values that are still pending take precedence over what was read from the hardware
        for (auto& s : new_state) {
            for (Kind kind : { Kind::Backlight, Kind::SdrContent }) {
                auto& control = s.Of(kind);
                if (control.method == Method::None || !control.applies)
                    continue;
                if (auto it = pending.find({ s.key, kind }); it != pending.end())
                    control.percent = it->second;
                else if (auto all = pending_all.find(kind); all != pending_all.end())
                    control.percent = all->second;
                else if (auto flying = in_flight.find({ s.key, kind }); flying != in_flight.end())
                    control.percent = flying->second;
            }
        }
        state = std::move(new_state);
        ready = true;
    }
    PostMessageW(notify_wnd, notify_msg, 0, 0);
}

void Service::ThreadFunc()
{
    SetThreadDescription(GetCurrentThread(), L"Lightswitch brightness");
    worker = std::make_unique<Worker>();
    worker->remember = remember;
    worker->LoadKnown();

    // A monitor that had no brightness route gets another look a little later (twice per
    // requested detection)
    int late_retries = 0;
    std::optional<clock::time_point> retry_at;

    /* "Lights out" for monitors switched off with their own buttons: while it is watched, one
     * look every few seconds (Probe: Windows' list, and one read from each monitor known to
     * answer), more often while the lights are out for it, so they come back quickly. Two
     * silent looks at least 3 s apart put them out. While a first silent look waits to be
     * confirmed, the next look is due 3 s after it (or sooner, at the usual pace), and a
     * detection in between does not put it off: a switch-off brings several detections in a
     * burst, and each used to push the look 5 s further, so the lights went out 4 to 8 s after
     * the monitors. Now they go out about 3 s after Windows reports the change; a monitor
     * switched on again is judged within about 2 s. */
    static constexpr auto look_interval = std::chrono::seconds(5);
    static constexpr auto quick_look_interval = std::chrono::seconds(2);
    std::optional<clock::time_point> look_at;
    unsigned seen_epoch = 0;
    Watch seen_watch = Watch::Off;

    /* A linked slider's value is kept for a while for the displays it did not reach: one that
     * had no brightness control of that kind just then gets it as soon as the control is back.
     * Within seconds of an HDR switch the displays are detected several times, and a monitor
     * still busy with the mode change can drop out of one of them (its DDC/CI silent, or
     * answering on another route); a slider moved then used to set only the other displays,
     * which then stayed apart until each was set on its own. The time covers the late looks
     * after a detection (8 s, and 30 s after that); a display set on its own is left alone.
     * Only the displays listed when it was set wait for it, each in the HDR state it had then
     * (one switched to the other state, or plugged in later, never asked for that value); a
     * write that failed is tried again in the later rounds of that time. */
    struct LinkedSet
    {
        int percent = 0;
        clock::time_point at;
        std::map<std::wstring, hdrctl::State> waiting; ///< display keys it hasn't reached yet, with their HDR state then
    };
    std::map<Kind, LinkedSet> linked_sets;
    static constexpr auto linked_hold = std::chrono::seconds(45);

    /* An SDR content brightness change is told to Chromium-based programs as a work area setting
     * change (see SdrNotice.hpp), sent only to their hidden top-level windows (class names
     * beginning with "Chrome_WidgetWin_"): each browser process reads the level again on the one
     * it watches display changes on, while a visible one would only recalculate its frame. While
     * the slider moves only the programs with such a window on screen (visible, not minimised)
     * are told; once it rests, all of them. Nothing goes to any other program: no other is known
     * to read the level again on it, and sent to every program it cost Explorer alone about
     * 0.4 s of CPU each time. SendNotifyMessage hands it to other threads' windows without
     * waiting for them, so a hung window holds up nothing here; no window is activated by it. */
    SdrNotice sdr_notice;
    bool sdr_notice_said = false;
    auto announce_sdr = [&](SdrNotice::Send to) {
        if (to == SdrNotice::Send::none)
            return;
        if (!std::exchange(sdr_notice_said, true))
            hdrlog::Write("Brightness: SDR content brightness changes are told to Chromium-based programs as a work area "
                          "change, sent only to their hidden windows: about four times a second while the slider moves to "
                          "those with a window on screen, and to all of them once it has rested (Windows announces none, "
                          "and such a program reads the level again only on such a message or when it is clicked)");
        struct Window
        {
            HWND hwnd;
            DWORD process;
            bool visible, on_screen;
        };
        std::vector<Window> windows;
        EnumWindows(
            [](HWND hwnd, LPARAM param) -> BOOL {
                static constexpr wchar_t prefix[] = L"Chrome_WidgetWin_";
                wchar_t name[64];
                int len = GetClassNameW(hwnd, name, static_cast<int>(std::size(name)));
                if (len >= static_cast<int>(std::size(prefix)) - 1 && wcsncmp(name, prefix, std::size(prefix) - 1) == 0) {
                    DWORD process = 0;
                    GetWindowThreadProcessId(hwnd, &process);
                    bool visible = IsWindowVisible(hwnd);
                    reinterpret_cast<std::vector<Window>*>(param)->push_back({ hwnd, process, visible, visible && !IsIconic(hwnd) });
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&windows));
        // (while it moves: the processes with a Chromium window on screen)
        std::vector<DWORD> on_screen;
        if (to == SdrNotice::Send::moving)
            for (const auto& w : windows)
                if (w.on_screen)
                    on_screen.push_back(w.process);
        for (const auto& w : windows) {
            if (w.visible)
                continue;
            if (to == SdrNotice::Send::moving && std::find(on_screen.begin(), on_screen.end(), w.process) == on_screen.end())
                continue;
            SendNotifyMessageW(w.hwnd, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
        }
    };

    for (;;) {
        std::unique_lock lock(mutex);
        auto wake = [&]() {
            return quit || want_redetect || want_refresh || !pending.empty() || !pending_all.empty() || watch_epoch != seen_epoch
                || watch != seen_watch;
        };
        bool from_retry = false, from_look = false, timed_out = false;
        std::optional<clock::time_point> deadline = retry_at;
        if (look_at && (!deadline || *look_at < *deadline))
            deadline = look_at;
        // (the writes of a slider let go are said in the log a moment later)
        if (auto say_at = worker->SayWrittenAt(); say_at && (!deadline || *say_at < *deadline))
            deadline = say_at;
        if (auto notice_at = sdr_notice.DueAt(); notice_at && (!deadline || *notice_at < *deadline))
            deadline = notice_at;
        if (deadline) {
            if (!cond.wait_until(lock, *deadline, wake)) {
                timed_out = true;
                auto now = clock::now();
                if (retry_at && *retry_at <= now) {
                    retry_at.reset();
                    want_redetect = true;
                    from_retry = true;
                    hdrlog::Write("Brightness: looking again for a monitor that had no brightness control");
                }
                if (look_at && *look_at <= now)
                    from_look = true;
            }
        } else {
            cond.wait(lock, wake);
        }
        if (quit)
            break;
        if (want_redetect && !from_retry)
            late_retries = 2; // a requested detection: allow the late looks again

        bool redetect = std::exchange(want_redetect, false);
        bool refresh = std::exchange(want_refresh, false);
        auto sets = std::move(pending);
        pending.clear();
        auto set_all = std::move(pending_all);
        pending_all.clear();
        worker->backlight_in_hdr = backlight_in_hdr;
        bool watch_restarted = watch_epoch != seen_epoch;
        bool watch_changed = watch != seen_watch;
        bool restart_none_on = start_none_on;
        seen_epoch = watch_epoch;
        seen_watch = watch;
        lock.unlock();

        if (watch_restarted)
            worker->ForgetPresence(restart_none_on);
        if (watch_changed) {
            if (seen_watch == Watch::Off)
                hdrlog::Write("Brightness: no longer watching whether any display is on");
            else
                hdrlog::Write("Brightness: watching whether any display is on: a look every %lld s%s, %zu monitor(s) known to answer DDC/CI",
                              static_cast<long long>((seen_watch == Watch::Quick ? quick_look_interval : look_interval).count()),
                              seen_watch == Watch::Quick ? " (the lights are out for it)" : "", worker->answered.size());
        }
        if (watch_changed || watch_restarted)
            look_at.reset(); // scheduled again below, at the new pace
        // A look that finds Windows' list of displays changed becomes a detection
        bool judged = false;
        if (from_look && !redetect && seen_watch != Watch::Off) {
            if (worker->Probe())
                judged = true;
            else
                redetect = true;
        }
        if (redetect) {
            worker->Detect();
            refresh = true;
            judged = true;
            if ((worker->ddc_missing || worker->PanelMissing()) && late_retries > 0) {
                late_retries--;
                // (the second after WMI's own pause of 30 seconds since it last failed)
                retry_at = clock::now() + std::chrono::seconds(late_retries == 1 ? 8 : 32);
            } else {
                retry_at.reset();
            }
        }
        if (judged && seen_watch != Watch::Off)
            worker->Judge(worker->listing_complete);
        if (seen_watch == Watch::Off)
            look_at.reset();
        else if (judged || !look_at) {
            auto now = clock::now();
            look_at = now + (seen_watch == Watch::Quick ? quick_look_interval : look_interval);
            // (a first "none on" is confirmed by the look due confirm_after after it, whatever
            // was detected in between)
            if (worker->dark_rounds > 0 && !worker->none_on) {
                auto confirm = worker->dark_since + Worker::confirm_after;
                // (past it already: somebody is using the PC, and the next looks tell more)
                look_at = std::min(*look_at, now < confirm ? confirm : now + quick_look_interval);
            }
        }
        bool presence_changed = false;
        if (judged && seen_watch != Watch::Off) {
            std::lock_guard relock(mutex);
            // (a judgement made before the watch was stopped or started again is dropped)
            if (watch_epoch == seen_epoch && presence.none_on != worker->none_on) {
                presence = { worker->none_on, worker->why };
                presence_changed = true;
            }
        }
        worker->SayWritten();
        announce_sdr(sdr_notice.Take(clock::now()));
        // A look (or the log's moment) alone that changed nothing to be seen tells nobody
        bool shown_changed = std::exchange(worker->shown_changed, false);
        if (timed_out && !redetect && !refresh && sets.empty() && set_all.empty() && !presence_changed && !shown_changed)
            continue;
        if (refresh)
            worker->ReadAll();

        auto now = clock::now();
        std::erase_if(linked_sets, [&](const auto& e) { return now - e.second.at > linked_hold || e.second.waiting.empty(); });
        // (a display set on its own waits for no linked value)
        for (const auto& [target, percent] : sets)
            if (auto it = linked_sets.find(target.second); it != linked_sets.end())
                it->second.waiting.erase(target.first);
        for (const auto& [kind, percent] : set_all) {
            auto& linked = linked_sets[kind];
            linked = { percent, now, {} };
            for (const auto& d : worker->displays) {
                // Any per-display entry already in `sets` arrived after SetBrightnessAll (which
                // erased older ones from `pending`), so it keeps its value and does not wait
                if (sets.try_emplace({ d.key, kind }, percent).second)
                    linked.waiting[d.key] = d.info.state;
            }
        }
        // A display a linked value didn't reach, that has the control now, gets it
        std::set<std::pair<std::wstring, Kind>> missed;
        for (auto& [kind, linked] : linked_sets) {
            for (const auto& d : worker->displays) {
                auto it = linked.waiting.find(d.key);
                if (it == linked.waiting.end())
                    continue;
                if (it->second != d.info.state) {
                    linked.waiting.erase(it); // (switched to the other HDR state since: the value wasn't for that)
                    continue;
                }
                if (worker->Applies(d, kind) && sets.try_emplace({ d.key, kind }, linked.percent).second)
                    missed.insert({ d.key, kind });
            }
        }
        {
            std::lock_guard lock(mutex);
            in_flight = sets;
        }
        for (const auto& [target, percent] : sets) {
            bool ok = worker->Apply(target.first, target.second, percent, missed.contains(target));
            {
                // Written (or refused): what the worker now knows of it counts
                std::lock_guard lock(mutex);
                in_flight.erase(target);
            }
            if (auto it = linked_sets.find(target.second); it != linked_sets.end() && ok)
                it->second.waiting.erase(target.first);
            /* Publish after each slow change (DDC/CI or WMI, up to a fraction of a second each),
             * for quicker feedback with several slow displays. Not after an SDR content write:
             * it takes milliseconds, so the state after the whole round follows soon enough. A
             * state published mid-round can still show one display new and another old (a
             * backlight write may fall between two SDR content writes); the flyout keeps the
             * mark of a slider being moved, so such a state makes it write nothing again. */
            if (sets.size() > 1 && target.second == Kind::Backlight)
                PublishState(worker->BuildState());
        }
        if (std::exchange(worker->sdr_written, false))
            sdr_notice.Written(clock::now());

        PublishState(worker->BuildState());
    }
    // A change not yet followed by a "rested" notice gets it on the way out, or an idle window
    // would keep the old level until it is clicked
    if (sdr_notice.RestedOwed())
        announce_sdr(SdrNotice::Send::rested);

    worker.reset();
}

bool NoDisplayOn(std::wstring& why)
{
    bool complete = false;
    auto screens = hdrctl::ListScreens(&complete);
    if (!complete || screens.empty())
        return false;
    why.clear();
    for (const auto& screen : screens) {
        std::wstring part;
        if (screen.virtual_display)
            part = screen.name + L" is virtual";
        else if (screen.monitor_device_path.empty())
            part = screen.name + L" is listed with no monitor behind it";
        else
            return false;
        why += (why.empty() ? L"" : L", ") + part;
    }
    return true;
}

std::wstring MonitorList()
{
    // GUID_DEVINTERFACE_MONITOR
    static GUID monitor = { 0xe6f07b5f, 0xee97, 0x4a90, { 0xb0, 0x76, 0x33, 0xf5, 0x7b, 0xf4, 0xea, 0xa7 } };
    for (int attempt = 0; attempt < 3; attempt++) {
        ULONG chars = 0;
        if (CM_Get_Device_Interface_List_SizeW(&chars, &monitor, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
            return {};
        std::wstring list(chars, L'\0');
        CONFIGRET cr = CM_Get_Device_Interface_ListW(&monitor, nullptr, list.data(), chars, CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
        if (cr == CR_SUCCESS)
            return list;
        if (cr != CR_BUFFER_SMALL)
            return {};
    }
    return {};
}

} // namespace brightness
