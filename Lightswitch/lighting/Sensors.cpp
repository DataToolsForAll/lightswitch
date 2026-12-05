// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Sensors.hpp"

#include "WinSdk.h"
#include "Log.hpp"

#include <wbemidl.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <string>
#include <vector>

namespace sensors {

namespace {

std::wstring Lower(std::wstring s)
{
    for (auto& c : s)
        c = static_cast<wchar_t>(towlower(c));
    return s;
}

std::string LowerA(std::string s)
{
    for (auto& c : s)
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

/// Position of `label` in a priority list, or a large number
int Rank(const std::string& label, const char* const* list, int count)
{
    std::string l = LowerA(label);
    for (int i = 0; i < count; i++)
        if (l == LowerA(list[i]))
            return i;
    return 1000;
}

// What the programs call the die temperature, best first
const char* const cpu_labels[] = { "CPU (Tctl/Tdie)", "Core (Tctl/Tdie)", "CPU Package", "CPU Die (average)", "Core Average",
                                   "CPU IA Cores", "Core Max", "CPU Cores", "CPU CCD1 (Tdie)", "CPU Tctl", "CPU" };
const char* const gpu_labels[] = { "GPU Temperature", "GPU Core", "GPU Edge", "GPU Temperature (Edge)", "GPU" };

/// How likely a fan on the mainboard's sensor chip is the CPU's (lower is better; 1000: not it).
/// Boards the programs know by model name it "CPU Fan"; on others the first header is the CPU's.
int CpuFanRank(const std::string& label)
{
    std::string l = LowerA(label);
    bool cpu = l.find("cpu") != std::string::npos;
    if (l == "cpu fan")
        return 0;
    if (cpu && l.find("opt") == std::string::npos && l.find("pump") == std::string::npos)
        return 1;
    if (cpu)
        return 2;
    if (l == "fan #1")
        return 3;
    return 1000;
}

/// How likely a fan control on the mainboard's sensor chip is the CPU's second header, where an
/// AIO pump usually sits (lower is better; 1000: not it). The same order as the sensor helper's
/// board table: "CPU Optional Fan" (CPU_OPT) first, then "AIO Pump", then a plain pump header. A
/// system header that may also drive a pump ("System Fan #3 / Pump") is not the CPU's.
int PumpRank(const std::string& label)
{
    std::string l = LowerA(label);
    if (l.rfind("cpu opt", 0) == 0 || l.rfind("cpu_opt", 0) == 0)
        return 0;
    if (l.find("aio pump") != std::string::npos)
        return 1;
    if (l == "water pump" || l == "w_pump" || l == "pump fan" || l == "pump")
        return 2;
    return 1000;
}

/// LibreHardwareMonitor / Open Hardware Monitor through their WMI namespaces
struct MonitorWmi
{
    IWbemServices* wmi = nullptr;
    const wchar_t* which = nullptr;
    uint64_t next_connect = 0;
    int current = 0;  ///< the namespace connected to (0 LibreHardwareMonitor, 1 Open Hardware Monitor)
    int last = -1;    ///< the one that last answered with no sensors or failed: tried after the other

    ~MonitorWmi()
    {
        Close();
    }

    void Close()
    {
        if (wmi)
            wmi->Release();
        wmi = nullptr;
    }

    bool Connect()
    {
        if (wmi)
            return true;
        uint64_t now = GetTickCount64();
        if (now < next_connect)
            return false;
        next_connect = now + 15000;
        IWbemLocator* locator = nullptr;
        if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator,
                                    reinterpret_cast<void**>(&locator))))
            return false;
        const wchar_t* spaces[] = { L"ROOT\\LibreHardwareMonitor", L"ROOT\\OpenHardwareMonitor" };
        for (int i = 0; i < 2; i++) {
            int k = last == 0 ? 1 - i : i;
            const wchar_t* ns = spaces[k];
            BSTR b = SysAllocString(ns);
            IWbemServices* svc = nullptr;
            HRESULT hr = locator->ConnectServer(b, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc);
            SysFreeString(b);
            if (SUCCEEDED(hr) && svc) {
                CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                                  RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
                wmi = svc;
                current = k;
                which = k == 0 ? L"LibreHardwareMonitor" : L"Open Hardware Monitor";
                break;
            }
        }
        locator->Release();
        return wmi != nullptr;
    }

    /// Fan control values (their "Control" sensors), percent
    struct Controls
    {
        int cpu_fan = -1, pump = -1, gpu = -1;
    };

    bool Read(int& cpu, int& gpu, int& cpu_fan, int& gpu_fan, Controls& controls)
    {
        if (!Connect())
            return false;
        BSTR wql = SysAllocString(L"WQL");
        BSTR q = SysAllocString(L"SELECT Name, Value, Parent, SensorType FROM Sensor WHERE SensorType='Temperature' OR SensorType='Fan' OR SensorType='Control'");
        IEnumWbemClassObject* e = nullptr;
        HRESULT hr = wmi->ExecQuery(wql, q, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &e);
        SysFreeString(wql);
        SysFreeString(q);
        if (FAILED(hr) || !e) {
            // The program quit: its namespace answers no more (the other is tried first next time)
            wmi->Release();
            wmi = nullptr;
            last = current;
            return false;
        }
        int best_cpu = 1000, best_gpu = 1000, best_cpu_fan = 1000, best_fan_control = 1000, best_pump = 1000, found = 0;
        int best_pump_fan = 1000, pump_rpm = -1; // the pump header's speed, to judge its control's 0
        IWbemClassObject* obj = nullptr;
        ULONG got = 0;
        while (e->Next(2000, 1, &obj, &got) == WBEM_S_NO_ERROR && got) {
            VARIANT name, value, parent, type;
            VariantInit(&name);
            VariantInit(&value);
            VariantInit(&parent);
            VariantInit(&type);
            if (SUCCEEDED(obj->Get(L"Name", 0, &name, nullptr, nullptr)) && name.vt == VT_BSTR && name.bstrVal
                && SUCCEEDED(obj->Get(L"Value", 0, &value, nullptr, nullptr)) && (value.vt == VT_R4 || value.vt == VT_R8)
                && SUCCEEDED(obj->Get(L"Parent", 0, &parent, nullptr, nullptr)) && parent.vt == VT_BSTR && parent.bstrVal
                && SUCCEEDED(obj->Get(L"SensorType", 0, &type, nullptr, nullptr)) && type.vt == VT_BSTR && type.bstrVal) {
                double d = value.vt == VT_R4 ? value.fltVal : value.dblVal;
                std::wstring p = Lower(parent.bstrVal);
                std::wstring n = name.bstrVal;
                std::string label(n.begin(), n.end());
                found++;
                std::wstring kind = Lower(type.bstrVal);
                if (kind == L"control") {
                    /* The card's highest; on the mainboard's sensor chip the CPU fan's and the
                     * pump's, named as their fans are. Through WMI a control the program can't read
                     * (the board's own automatic mode) reads 0 (Open Hardware Monitor writes 0 for
                     * no value), so a 0 is judged against the fan's speed below. The generic name
                     * "Fan #1" counts only on an ITE chip, whose first header is the CPU's; on
                     * other makers' chips header 1 is often a system fan. */
                    if (d >= 0 && d <= 100) {
                        int v = int(std::lround(d));
                        if (p.find(L"gpu") != std::wstring::npos) {
                            controls.gpu = std::max(controls.gpu, v);
                        } else if (p.find(L"lpc") != std::wstring::npos || p.find(L"motherboard") != std::wstring::npos) {
                            int rank = CpuFanRank(label);
                            if (rank == 3 && p.find(L"/lpc/it") == std::wstring::npos)
                                rank = 1000;
                            if (rank != 2 && rank < best_fan_control) {
                                best_fan_control = rank;
                                controls.cpu_fan = v;
                            }
                            int pump = PumpRank(label);
                            if (pump < best_pump) {
                                best_pump = pump;
                                controls.pump = v;
                            }
                        }
                    }
                } else if (kind == L"fan") {
                    // The card's fastest fan; the CPU's among those of the mainboard's sensor chip
                    if (d >= 0 && d < 20000) {
                        int v = int(std::lround(d));
                        if (p.find(L"gpu") != std::wstring::npos) {
                            gpu_fan = std::max(gpu_fan, v);
                        } else if (p.find(L"lpc") != std::wstring::npos || p.find(L"motherboard") != std::wstring::npos) {
                            int rank = CpuFanRank(label);
                            if (rank < best_cpu_fan && (rank < 3 || v > 0)) {
                                best_cpu_fan = rank;
                                cpu_fan = v;
                            }
                            int pump = PumpRank(label);
                            if (pump < best_pump_fan) {
                                best_pump_fan = pump;
                                pump_rpm = v;
                            }
                        }
                    }
                } else if (d > -100 && d < 300) {
                    int v = int(std::lround(d));
                    if (p.find(L"cpu") != std::wstring::npos) {
                        int rank = Rank(label, cpu_labels, int(std::size(cpu_labels)));
                        if (rank < best_cpu) {
                            best_cpu = rank;
                            cpu = v;
                        }
                    } else if (p.find(L"gpu") != std::wstring::npos) {
                        int rank = Rank(label, gpu_labels, int(std::size(gpu_labels)));
                        if (rank < best_gpu) {
                            best_gpu = rank;
                            gpu = v;
                        }
                    }
                }
            }
            VariantClear(&name);
            VariantClear(&value);
            VariantClear(&parent);
            VariantClear(&type);
            obj->Release();
        }
        e->Release();
        if (!found) {
            /* A namespace can stay registered after its program quits and answer with no sensors:
             * let go of it, and the next try to connect, 15 s later, asks the other program's
             * namespace first */
            Close();
            which = nullptr;
            last = current;
            return false;
        }
        // A control at 0 % beside a fan that turns is a control that couldn't be read: not known
        if (controls.cpu_fan == 0 && cpu_fan > 0)
            controls.cpu_fan = -1;
        if (controls.pump == 0 && pump_rpm > 0)
            controls.pump = -1;
        if (controls.gpu == 0 && gpu_fan > 0)
            controls.gpu = -1;
        return found > 0;
    }
};

} // namespace

struct External::Impl
{
    MonitorWmi wmi;
    int cpu = -1, gpu = -1, cpu_fan = -1, gpu_fan = -1;
    MonitorWmi::Controls controls;
    const wchar_t* source = L"";
    uint64_t next_read = 0;
    bool logged = false;

    void Refresh()
    {
        uint64_t now = GetTickCount64();
        if (now < next_read)
            return;
        next_read = now + 1000;
        int c = -1, g = -1, cf = -1, gf = -1;
        MonitorWmi::Controls ctl;
        const wchar_t* src = L"";
        if (wmi.Read(c, g, cf, gf, ctl))
            src = wmi.which;
        controls = ctl;
        cpu = c;
        gpu = g;
        cpu_fan = cf;
        gpu_fan = gf;
        if (src[0] && !logged) {
            logged = true;
            hdrlog::Write("Sensors: readings from %ls (CPU %d degrees, GPU %d; fans: CPU %d, GPU %d turns a minute; controls: "
                          "CPU fan %d %%, pump %d %%, GPU %d %%)",
                          src, c, g, cf, gf, ctl.cpu_fan, ctl.pump, ctl.gpu);
        }
        if (!src[0] && logged) {
            logged = false;
            hdrlog::Write("Sensors: %ls no longer running", source);
        }
        source = src;
    }
};

External::External() : impl(std::make_unique<Impl>()) { }
External::~External() = default;

int External::CpuTemperature()
{
    impl->Refresh();
    return impl->cpu;
}

int External::GpuTemperature()
{
    impl->Refresh();
    return impl->gpu;
}

int External::CpuFanRpm()
{
    impl->Refresh();
    return impl->cpu_fan;
}

int External::GpuFanRpm()
{
    impl->Refresh();
    return impl->gpu_fan;
}

int External::CpuFanPercent()
{
    impl->Refresh();
    return impl->controls.cpu_fan;
}

int External::CpuPumpPercent()
{
    impl->Refresh();
    return impl->controls.pump;
}

int External::GpuFanPercent()
{
    impl->Refresh();
    return impl->controls.gpu;
}

const wchar_t* External::Source()
{
    impl->Refresh();
    return impl->source;
}

void External::Close()
{
    impl->wmi.Close();
}

} // namespace sensors
