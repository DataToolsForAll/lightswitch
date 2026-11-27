// SPDX-License-Identifier: GPL-3.0-or-later
#include "Sensors.hpp"

#include "WinSdk.h"
#include "Log.hpp"

#include <wbemidl.h>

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

/// LibreHardwareMonitor / Open Hardware Monitor through their WMI namespaces
struct MonitorWmi
{
    IWbemServices* wmi = nullptr;
    const wchar_t* which = nullptr;
    uint64_t next_connect = 0;

    ~MonitorWmi()
    {
        if (wmi)
            wmi->Release();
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
        for (const wchar_t* ns : { L"ROOT\\LibreHardwareMonitor", L"ROOT\\OpenHardwareMonitor" }) {
            BSTR b = SysAllocString(ns);
            IWbemServices* svc = nullptr;
            HRESULT hr = locator->ConnectServer(b, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc);
            SysFreeString(b);
            if (SUCCEEDED(hr) && svc) {
                CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                                  RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
                wmi = svc;
                which = ns[5] == L'L' ? L"LibreHardwareMonitor" : L"Open Hardware Monitor";
                break;
            }
        }
        locator->Release();
        return wmi != nullptr;
    }

    bool Read(int& cpu, int& gpu)
    {
        if (!Connect())
            return false;
        BSTR wql = SysAllocString(L"WQL");
        BSTR q = SysAllocString(L"SELECT Name, Value, Parent FROM Sensor WHERE SensorType='Temperature'");
        IEnumWbemClassObject* e = nullptr;
        HRESULT hr = wmi->ExecQuery(wql, q, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &e);
        SysFreeString(wql);
        SysFreeString(q);
        if (FAILED(hr) || !e) {
            // The program quit: its namespace answers no more
            wmi->Release();
            wmi = nullptr;
            return false;
        }
        int best_cpu = 1000, best_gpu = 1000, found = 0;
        IWbemClassObject* obj = nullptr;
        ULONG got = 0;
        while (e->Next(2000, 1, &obj, &got) == WBEM_S_NO_ERROR && got) {
            VARIANT name, value, parent;
            VariantInit(&name);
            VariantInit(&value);
            VariantInit(&parent);
            if (SUCCEEDED(obj->Get(L"Name", 0, &name, nullptr, nullptr)) && name.vt == VT_BSTR && name.bstrVal
                && SUCCEEDED(obj->Get(L"Value", 0, &value, nullptr, nullptr)) && (value.vt == VT_R4 || value.vt == VT_R8)
                && SUCCEEDED(obj->Get(L"Parent", 0, &parent, nullptr, nullptr)) && parent.vt == VT_BSTR && parent.bstrVal) {
                double d = value.vt == VT_R4 ? value.fltVal : value.dblVal;
                std::wstring p = Lower(parent.bstrVal);
                std::wstring n = name.bstrVal;
                std::string label(n.begin(), n.end());
                found++;
                if (d > -100 && d < 300) {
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
            obj->Release();
        }
        e->Release();
        return found > 0;
    }
};

} // namespace

struct External::Impl
{
    MonitorWmi wmi;
    int cpu = -1, gpu = -1;
    const wchar_t* source = L"";
    uint64_t next_read = 0;
    bool logged = false;

    void Refresh()
    {
        uint64_t now = GetTickCount64();
        if (now < next_read)
            return;
        next_read = now + 1000;
        int c = -1, g = -1;
        const wchar_t* src = L"";
        if (wmi.Read(c, g))
            src = wmi.which;
        cpu = c;
        gpu = g;
        if (src[0] && !logged) {
            logged = true;
            hdrlog::Write("Sensors: temperatures from %ls (CPU %d, GPU %d)", src, c, g);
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

const wchar_t* External::Source()
{
    impl->Refresh();
    return impl->source;
}

} // namespace sensors
