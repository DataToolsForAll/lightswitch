// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "Audio.hpp"

#include "AudioChoices.hpp"
#include "Lang.hpp"
#include "NovaLite.hpp"
#include "Settings.hpp"
#include "lighting/Log.hpp"

#include "ShellRun.hpp"
#include "WinBuild.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <map>
#include <mutex>
#include <set>
#include <utility>

#include <objbase.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <propsys.h>
#include <inspectable.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <winver.h>
#include <wrl/client.h>

namespace audio {

namespace {

using Microsoft::WRL::ComPtr;

template<typename T> void** Out(ComPtr<T>& p)
{
    return reinterpret_cast<void**>(p.ReleaseAndGetAddressOf());
}

// ---------------------------------------------------------------------------------------------
// Property keys and ids, defined here rather than taken from the SDK's DEFINE_PROPERTYKEY, which
// needs one source file to own the definitions and a library to link them from

constexpr GUID kDeviceKeys = { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } };
constexpr GUID kInterfaceKeys = { 0x026e516e, 0xb814, 0x414b, { 0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22 } };
constexpr GUID kEndpointKeys = { 0x1da5d803, 0xd492, 0x4edd, { 0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e } };
constexpr GUID kEffectKeys = { 0xd04e05a6, 0x594b, 0x4fb6, { 0xa8, 0x0d, 0x01, 0xaf, 0x5e, 0xed, 0x7d, 0x1d } };
/// The spatial sound formats Windows lists for an endpoint, one blob each from pid 2 on
constexpr GUID kSpatialListKeys = { 0xa45429a4, 0xaa63, 0x4480, { 0xb7, 0xf8, 0x3f, 0x25, 0x52, 0xda, 0xee, 0x93 } };
/// Changes when an endpoint's spatial sound setting changes (only watched, never read)
constexpr GUID kSpatialStateKeys = { 0x8a845654, 0xd6c3, 0x4cd7, { 0xb4, 0xeb, 0x24, 0x3d, 0x4b, 0xd9, 0x90, 0x32 } };

constexpr PROPERTYKEY kDeviceDesc = { kDeviceKeys, 2 };
constexpr PROPERTYKEY kDeviceFriendlyName = { kDeviceKeys, 14 };
constexpr PROPERTYKEY kContainerId = { { 0x8c7ed206, 0x3f8a, 0x4827, { 0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c } }, 2 };
/// The bus the device's hardware is found on ("HDAUDIO", "USB", "BTHENUM"); "ROOT" or "SWD" for a
/// driver with no hardware (Steam's streaming devices, virtual cables)
constexpr PROPERTYKEY kDeviceEnumerator = { kDeviceKeys, 24 };
constexpr PROPERTYKEY kInterfaceFriendlyName = { kInterfaceKeys, 2 };
/// The device behind the endpoint, "{1}.USB\VID_1038&PID_12E0&MI_00\..." (not documented, but the
/// same since Windows Vista)
constexpr PROPERTYKEY kDevicePath = { { 0xb3f8fa53, 0x0004, 0x438e, { 0x90, 0x03, 0x51, 0xa4, 0x6e, 0x13, 0x9b, 0xfc } }, 2 };
constexpr PROPERTYKEY kFormFactor = { kEndpointKeys, 0 };
constexpr PROPERTYKEY kDisableSysFx = { kEndpointKeys, 5 };
constexpr PROPERTYKEY kSpatialState = { kSpatialStateKeys, 2 };
/// Pre-mix and post-mix effect CLSIDs (Windows 7's LFX and GFX, which older drivers still
/// register), stream, mode and endpoint effect CLSIDs, then their composite forms: a device that
/// has any of them has enhancements to switch
constexpr DWORD kEffectPids[] = { 1, 2, 5, 6, 7, 13, 14, 15 };

/// The all-zero id (the SDK's GUID_NULL needs a library linked for it)
constexpr GUID kNoGuid = {};

/// Marks our own volume and mute changes, so the callback for the default devices can skip them
/// (the snapshot is updated as they are made)
constexpr GUID kOwnChange = { 0x6c1f3a52, 0x8e0b, 0x4d7a, { 0x9b, 0x35, 0x2f, 0x4e, 0x81, 0xc0, 0xd9, 0xa7 } };

/// The length of the number Windows puts before the name of a second USB adapter of a model
/// ("4- Arctis Nova Pro Wireless") at `at`, with its dash and space; 0 where there is none
size_t NumberPrefix(const std::wstring& s, size_t at)
{
    size_t i = at;
    while (i < s.size() && iswdigit(s[i]))
        i++;
    return i > at && i + 1 < s.size() && s[i] == L'-' && s[i + 1] == L' ' ? i + 2 - at : 0;
}

/// An adapter's name without that number, and a device's full name without it in its adapter
/// part ("Headphones (4- Arctis Nova Pro Wireless)"): the name reads as the hardware is called
void DropNumberPrefix(std::wstring& adapter, std::wstring& full_name)
{
    if (size_t n = NumberPrefix(adapter, 0))
        adapter.erase(0, n);
    if (size_t open = full_name.find(L" ("); open != std::wstring::npos)
        if (size_t n = NumberPrefix(full_name, open + 2))
            full_name.erase(open + 2, n);
}

bool SameKey(const PROPERTYKEY& a, const PROPERTYKEY& b)
{
    return a.pid == b.pid && IsEqualGUID(a.fmtid, b.fmtid);
}

// ---------------------------------------------------------------------------------------------
// Interfaces the SDK headers here lack

/// Core Audio's meter. llvm-mingw's endpointvolume.h only declares the name, so it is spelled out
/// under a name of its own (a later header that defines the real one cannot clash with it).
struct MeterInformation : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetPeakValue(float* peak) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMeteringChannelCount(UINT* count) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChannelsPeakValues(UINT32 count, float* peaks) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryHardwareSupport(DWORD* mask) = 0;
};
constexpr IID kIMeterInformation = { 0xc02216f6, 0x8c67, 0x4b5b, { 0x9d, 0x00, 0xd0, 0x08, 0xe7, 0x3e, 0x00, 0x64 } };

/**
 * The interface Windows' own Sound control panel uses to set default devices, hide (disable)
 * them and write their effect settings. Undocumented; its id and the order of its methods have
 * not changed from Windows 7 through Windows 11. Only the last four methods are called; the
 * others keep their places in the table and their parameters are left untyped.
 */
struct IPolicyConfig : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, BOOL, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, BOOL, INT64*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    /// `fx_store`: the endpoint's effects store rather than its ordinary property store
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR id, BOOL fx_store, const PROPERTYKEY& key,
                                                       PROPVARIANT* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR id, BOOL fx_store, const PROPERTYKEY& key,
                                                       PROPVARIANT* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR id, ERole role) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR id, INT visible) = 0;
};
constexpr CLSID kPolicyConfigClient = { 0x870af99c, 0x171d, 0x4f9e, { 0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9 } };
constexpr IID kIPolicyConfig = { 0xf8679f50, 0x850a, 0x41cf, { 0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8 } };

/* Windows.Media.Audio.SpatialAudioDeviceConfiguration (Windows 10 1809 and later), through its
 * ABI. The toolchain has no header for it, so the interfaces are declared here, their methods in
 * slot order after IInspectable's six. */

/// (Its id is {1c2aa511-1400-5e70-9ea9-ae151241e8ea}; it only comes from GetResults, typed, so
/// the id is never asked for)
struct ISetDefaultSpatialAudioFormatResult : IInspectable
{
    /// 0 succeeded, 1 access denied, 2 licence expired, 3 licence not valid for the endpoint,
    /// 4 not supported on the endpoint, 5 unknown error
    virtual HRESULT STDMETHODCALLTYPE get_Status(INT32* status) = 0;
};

/// AsyncOperationCompletedHandler<SetDefaultSpatialAudioFormatResult> (a delegate: IUnknown, then
/// Invoke with the operation and its AsyncStatus)
struct ISetSpatialFormatDone : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(IUnknown* operation, INT32 status) = 0;
};
/// The id of that generic instance, as Windows derives it from the type's signature
constexpr IID kISetSpatialFormatDone = { 0xb059d94d, 0x0c13, 0x5e6b, { 0x9c, 0xda, 0xb3, 0xcf, 0xa1, 0x5b, 0x5b, 0xe8 } };
constexpr IID kIAgileObject = { 0x94ea2b94, 0xe9cc, 0x49e0, { 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90 } };

/// IAsyncOperation<SetDefaultSpatialAudioFormatResult>
struct ISetSpatialFormatOperation : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE put_Completed(ISetSpatialFormatDone* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(ISetDefaultSpatialAudioFormatResult** result) = 0;
};

/// Windows.Foundation.IAsyncInfo
struct IAsyncInfoAbi : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_Id(UINT32* id) = 0;
    /// 0 started, 1 completed, 2 cancelled, 3 error
    virtual HRESULT STDMETHODCALLTYPE get_Status(INT32* status) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ErrorCode(HRESULT* code) = 0;
    virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};
constexpr IID kIAsyncInfo = { 0x00000036, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

struct ISpatialAudioDeviceConfiguration : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_DeviceId(HSTRING* id) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsSpatialAudioSupported(boolean* supported) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsSpatialAudioFormatSupported(HSTRING format, boolean* supported) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ActiveSpatialAudioFormat(HSTRING* format) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DefaultSpatialAudioFormat(HSTRING* format) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultSpatialAudioFormatAsync(HSTRING format,
                                                                        ISetSpatialFormatOperation** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ConfigurationChanged(IUnknown* handler, INT64* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ConfigurationChanged(INT64 token) = 0;
};

struct ISpatialAudioDeviceConfigurationStatics : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE GetForDeviceId(HSTRING device_id,
                                                     ISpatialAudioDeviceConfiguration** configuration) = 0;
};
constexpr IID kISpatialAudioDeviceConfigurationStatics = {
    0x3ec37f7b, 0x936d, 0x4e04, { 0x97, 0x28, 0x28, 0x27, 0xd9, 0xf7, 0x58, 0xc4 }
};

/// The WinRT string and activation functions, from combase.dll at run time: no new import
/// library, and a Windows without them still runs the rest
struct WinRt
{
    HRESULT(WINAPI* create)(PCWSTR, UINT32, HSTRING*) = nullptr;
    HRESULT(WINAPI* remove)(HSTRING) = nullptr;
    PCWSTR(WINAPI* raw)(HSTRING, UINT32*) = nullptr;
    HRESULT(WINAPI* factory)(HSTRING, REFIID, void**) = nullptr;
    bool ok = false;
};

template<typename F> void Load(HMODULE module, const char* name, F& fn)
{
    fn = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(module, name)));
}

const WinRt& Combase()
{
    static const WinRt rt = [] {
        WinRt r;
        HMODULE combase = LoadLibraryExW(L"combase.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!combase)
            return r;
        Load(combase, "WindowsCreateString", r.create);
        Load(combase, "WindowsDeleteString", r.remove);
        Load(combase, "WindowsGetStringRawBuffer", r.raw);
        Load(combase, "RoGetActivationFactory", r.factory);
        r.ok = r.create && r.remove && r.raw && r.factory;
        return r;
    }();
    return rt;
}

class HString
{
    HSTRING h = nullptr;

public:
    HString() = default;
    explicit HString(const std::wstring& s)
    {
        if (Combase().ok && FAILED(Combase().create(s.c_str(), UINT32(s.size()), &h)))
            h = nullptr;
    }
    ~HString() { Reset(); }
    HString(const HString&) = delete;
    HString& operator=(const HString&) = delete;
    void Reset()
    {
        if (h)
            Combase().remove(h);
        h = nullptr;
    }
    HSTRING Get() const { return h; }
    HSTRING* Put()
    {
        Reset();
        return &h;
    }
    std::wstring Str() const
    {
        if (!h)
            return {};
        UINT32 length = 0;
        PCWSTR text = Combase().raw(h, &length);
        return text ? std::wstring(text, length) : std::wstring();
    }
};

/* Windows' per-app device setting ("App volume and device preferences"): an undocumented WinRT
 * factory. Its methods before the three used here are stand-ins that are never called; their
 * number and order are what Windows has (as EarTrumpet relies on). The interface's id changed
 * with build 21390. */
MIDL_INTERFACE("ab3d4648-e242-459f-b02f-541c70306324")
IAudioPolicyConfigFactory : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Unused1() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused2() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused3() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused4() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused5() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused6() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused7() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused8() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused9() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused10() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused11() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused12() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused13() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused14() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused15() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused16() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused17() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused18() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused19() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPersistedDefaultAudioEndpoint(UINT32 pid, EDataFlow flow, ERole role, HSTRING device) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPersistedDefaultAudioEndpoint(UINT32 pid, EDataFlow flow, ERole role, HSTRING* device) = 0;
    virtual HRESULT STDMETHODCALLTYPE ClearAllPersistedApplicationDefaultEndpoints() = 0;
};

const GUID kPolicyConfigOld = { 0x2a59116d, 0x6c4f, 0x45e0, { 0xa7, 0x4f, 0x70, 0x7e, 0x3f, 0xef, 0x92, 0x58 } };
const GUID kPolicyConfigNew = { 0xab3d4648, 0xe242, 0x459f, { 0xb0, 0x2f, 0x54, 0x1c, 0x70, 0x30, 0x63, 0x24 } };

/// The factory, or null where this Windows has none
Microsoft::WRL::ComPtr<IAudioPolicyConfigFactory> PolicyConfig()
{
    Microsoft::WRL::ComPtr<IAudioPolicyConfigFactory> factory;
    if (!Combase().ok)
        return factory;
    HString name(L"Windows.Media.Internal.AudioPolicyConfig");
    const GUID& iid = winbuild::AtLeast(21390) ? kPolicyConfigNew : kPolicyConfigOld;
    if (FAILED(Combase().factory(name.Get(), iid, reinterpret_cast<void**>(factory.GetAddressOf()))))
        factory.Reset();
    return factory;
}

/// A device's id as the factory takes it, and back
const wchar_t kRenderInterface[] = L"{e6327cad-dcec-4949-ae8a-991e976a79d2}";
const wchar_t kCaptureInterface[] = L"{2eef81be-33fa-4800-9670-1cd474972c3f}";

std::wstring PolicyDeviceId(const std::wstring& id, EDataFlow flow)
{
    return L"\\\\?\\SWD#MMDEVAPI#" + id + L"#" + (flow == eRender ? kRenderInterface : kCaptureInterface);
}

std::wstring FromPolicyDeviceId(const std::wstring& s)
{
    size_t start = s.find(L"MMDEVAPI#");
    if (start == std::wstring::npos)
        return {};
    start += 9;
    size_t end = s.find(L'#', start);
    return s.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
}

/// A PROPVARIANT that clears itself
struct PropValue
{
    PROPVARIANT v;
    PropValue() { PropVariantInit(&v); }
    ~PropValue() { PropVariantClear(&v); }
    PropValue(const PropValue&) = delete;
    PropValue& operator=(const PropValue&) = delete;
};

// ---------------------------------------------------------------------------------------------
// Small helpers

std::wstring ReadString(IPropertyStore* props, const PROPERTYKEY& key)
{
    PropValue value;
    if (SUCCEEDED(props->GetValue(key, &value.v)) && value.v.vt == VT_LPWSTR && value.v.pwszVal)
        return value.v.pwszVal;
    return {};
}

/// The thing a device is part of; empty for what is inside the PC (they all share one id) or unknown
std::wstring ReadContainer(IPropertyStore* props)
{
    constexpr GUID inside_pc = { 0, 0, 0, { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff } };
    PropValue value;
    wchar_t text[40] = {};
    if (FAILED(props->GetValue(kContainerId, &value.v)) || value.v.vt != VT_CLSID || !value.v.puuid || *value.v.puuid == inside_pc
        || *value.v.puuid == GUID {})
        return {};
    return StringFromGUID2(*value.v.puuid, text, 40) ? text : L"";
}

bool ReadNumber(IPropertyStore* props, const PROPERTYKEY& key, DWORD& number)
{
    PropValue value;
    if (FAILED(props->GetValue(key, &value.v)))
        return false;
    if (value.v.vt == VT_UI4 || value.v.vt == VT_UINT || value.v.vt == VT_I4 || value.v.vt == VT_INT) {
        number = value.v.ulVal;
        return true;
    }
    return false;
}

Kind KindOf(DWORD form_factor)
{
    switch (form_factor) {
    case 1: return Kind::Speakers;
    case 2: return Kind::LineLevel;
    case 3: return Kind::Headphones;
    case 4: return Kind::Microphone;
    case 5:                       // headset
    case 6: return Kind::Headset; // handset
    case 7:                       // unknown digital passthrough
    case 8: return Kind::Digital; // S/PDIF
    case 9: return Kind::Display;
    default: return Kind::Other; // remote network device, unknown
    }
}

/// Compares names the way a person reads them: case ignored, numbers by value
int CompareNames(const std::wstring& a, const std::wstring& b)
{
    int result = CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS, a.c_str(),
                                 int(a.size()), b.c_str(), int(b.size()), nullptr, nullptr, 0);
    if (result == 0)
        return _wcsicmp(a.c_str(), b.c_str());
    return result - CSTR_EQUAL;
}

std::wstring Lower(std::wstring s)
{
    for (auto& c : s)
        c = wchar_t(std::towlower(c));
    return s;
}

std::wstring Trim(std::wstring s)
{
    while (!s.empty() && std::iswspace(s.back()))
        s.pop_back();
    size_t start = 0;
    while (start < s.size() && std::iswspace(s[start]))
        ++start;
    return s.substr(start);
}

std::wstring GuidString(const GUID& guid)
{
    wchar_t text[40] = {};
    return StringFromGUID2(guid, text, 40) ? std::wstring(text) : std::wstring();
}

bool ParseGuid(const std::wstring& text, GUID& guid)
{
    return !text.empty() && text.front() == L'{' && SUCCEEDED(IIDFromString(text.c_str(), &guid));
}

int Percent(float scalar)
{
    return std::clamp(int(std::lround(scalar * 100.f)), 0, 100);
}

/// Whether a value read from a store holds anything
bool HasValue(const PROPVARIANT& v)
{
    switch (v.vt) {
    case VT_EMPTY:
    case VT_NULL: return false;
    case VT_LPWSTR: return v.pwszVal && *v.pwszVal;
    case VT_CLSID: return v.puuid && !IsEqualGUID(*v.puuid, kNoGuid);
    default: return true;
    }
}

/// The spatial formats Windows knows, by id and name
struct KnownSpatial
{
    GUID id;
    const wchar_t* name;
};
constexpr KnownSpatial kKnownSpatial[] = {
    { { 0xb53d940c, 0xb846, 0x4831, { 0x9f, 0x76, 0xd1, 0x02, 0xb9, 0xb7, 0x25, 0xa0 } },
      L"Windows Sonic for Headphones" },
    { { 0x1459ac38, 0x3875, 0x49bf, { 0xbb, 0x59, 0x0f, 0xe8, 0x0f, 0x4d, 0x39, 0x5d } },
      L"Dolby Atmos for Headphones" },
    { { 0xa289735d, 0xfa3e, 0x4e35, { 0x9d, 0x7d, 0xb6, 0xf8, 0x96, 0xac, 0xb2, 0xe7 } },
      L"Dolby Atmos for Home Theater" },
    { { 0x4c81e564, 0xc8ef, 0x4ad9, { 0x9f, 0x2c, 0x9e, 0xf9, 0x95, 0x53, 0x37, 0x90 } },
      L"Dolby Atmos for Speakers" },
    { { 0x4444acb0, 0x8dc0, 0x4c2c, { 0xa0, 0xd8, 0x2c, 0x76, 0xdb, 0x47, 0x0f, 0x86 } }, L"DTS Headphone:X" },
    { { 0xadafd3c6, 0xac4c, 0x404a, { 0x83, 0x6a, 0x96, 0x15, 0xe9, 0x06, 0x05, 0x64 } }, L"DTS:X Ultra" },
    { { 0x10201b4a, 0x3322, 0x4967, { 0xbf, 0x40, 0x2c, 0xaa, 0x9b, 0xaf, 0xca, 0x44 } },
      L"DTS:X for Home Theater" },
};

/// The name of a format Windows knows, for one whose list entry has none
const wchar_t* KnownSpatialName(const GUID& format)
{
    for (const auto& k : kKnownSpatial)
        if (IsEqualGUID(k.id, format))
            return k.name;
    return nullptr;
}

constexpr wchar_t kSpatialOff[] = L"{00000000-0000-0000-0000-000000000000}";

/// SpatialAudioDeviceConfiguration wants the endpoint's device interface path: given the bare
/// endpoint id it answers as though the device had no spatial sound
std::wstring InterfacePath(const std::wstring& endpoint_id)
{
    return L"\\\\?\\SWD#MMDEVAPI#" + endpoint_id + L"#{e6327cad-dcec-4949-ae8a-991e976a79d2}";
}

/// Whether the process still runs, and the path of its program where it can be read. A process
/// we may not open (another user's, a protected one) still runs.
bool ReadProcess(DWORD pid, std::wstring& path)
{
    path.clear();
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return GetLastError() == ERROR_ACCESS_DENIED;
    DWORD code = 0;
    bool alive = !GetExitCodeProcess(process, &code) || code == STILL_ACTIVE;
    if (alive) {
        wchar_t buffer[1024];
        DWORD size = 1024;
        if (QueryFullProcessImageNameW(process, 0, buffer, &size)) {
            path.assign(buffer, size);
        } else if (GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
            std::wstring longer(32768, L'\0');
            size = DWORD(longer.size());
            if (QueryFullProcessImageNameW(process, 0, longer.data(), &size))
                path.assign(longer.data(), size);
        }
    }
    CloseHandle(process);
    return alive;
}

/// The program's own description of itself ("Spotify", "Firefox"), from its version resource
std::wstring FileDescription(const std::wstring& path)
{
    DWORD ignored = 0;
    DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size)
        return {};
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data()))
        return {};
    struct Translation
    {
        WORD language;
        WORD codepage;
    };
    Translation* translation = nullptr;
    UINT length = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translation), &length) ||
        !translation || length < sizeof(Translation))
        return {};
    wchar_t block[64];
    std::swprintf(block, 64, L"\\StringFileInfo\\%04x%04x\\FileDescription", unsigned(translation->language),
                  unsigned(translation->codepage));
    wchar_t* text = nullptr;
    if (!VerQueryValueW(data.data(), block, reinterpret_cast<void**>(&text), &length) || !text || !length)
        return {};
    return Trim(std::wstring(text, wcsnlen(text, length)));
}

/// "C:\Program Files\App\app.exe" -> "app"
std::wstring FileStem(const std::wstring& path)
{
    size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    size_t dot = name.rfind(L'.');
    return dot == std::wstring::npos || dot == 0 ? name : name.substr(0, dot);
}

/// A session's own display name; one of the form "@file,-id" is a string resource to look up
std::wstring SessionName(IAudioSessionControl2* session)
{
    LPWSTR raw = nullptr;
    if (FAILED(session->GetDisplayName(&raw)) || !raw)
        return {};
    std::wstring name = raw;
    CoTaskMemFree(raw);
    if (name.starts_with(L'@')) {
        wchar_t text[512] = {};
        name = SUCCEEDED(SHLoadIndirectString(name.c_str(), text, 512, nullptr)) ? text : L"";
    }
    return Trim(name);
}

/// Everything but letters, digits, '-' and '_' as %XX of its UTF-8 bytes
std::wstring EscapeForUri(const std::wstring& text)
{
    std::wstring out;
    int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), int(text.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0)
        return out;
    std::string bytes(size_t(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), int(text.size()), bytes.data(), size, nullptr, nullptr);
    static const wchar_t hex[] = L"0123456789ABCDEF";
    for (unsigned char c : bytes) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
            out += wchar_t(c);
        } else {
            out += L'%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
// Notifications. Windows calls these on its own threads, sometimes after the service is gone:
// they hold only the shared signal, set bits in it and post one message until Update takes them.

struct Signal
{
    std::atomic<HWND> window { nullptr };
    UINT message = 0;
    std::atomic<unsigned> flags { 0 };
    std::atomic<bool> posted { false };
    /// Endpoint ids that left DEVICE_STATE_ACTIVE since the last Refresh (a device that dropped
    /// and reconnected before Refresh ran must not be treated as continuously active)
    std::mutex departed_mutex;
    std::set<std::wstring> departed;

    void Raise(unsigned bits)
    {
        flags.fetch_or(bits);
        HWND target = window.load();
        if (target && !posted.exchange(true) && !PostMessageW(target, message, 0, 0))
            posted = false;
    }

    void NoteDeparted(LPCWSTR id)
    {
        if (id && *id) {
            std::lock_guard lock(departed_mutex);
            departed.emplace(id);
        }
    }

    std::set<std::wstring> TakeDeparted()
    {
        std::lock_guard lock(departed_mutex);
        return std::exchange(departed, {});
    }
};

class DeviceWatcher final : public IMMNotificationClient
{
    std::atomic<ULONG> refs { 1 };
    std::shared_ptr<Signal> signal;

public:
    explicit DeviceWatcher(std::shared_ptr<Signal> s) : signal(std::move(s)) { }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
    {
        if (!object)
            return E_POINTER;
        if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IMMNotificationClient))) {
            *object = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG left = --refs;
        if (!left)
            delete this;
        return left;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR id, DWORD new_state) override
    {
        if ((new_state & DEVICE_STATE_ACTIVE) == 0)
            signal->NoteDeparted(id);
        signal->Raise(kDevices);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override
    {
        signal->Raise(kDevices);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR id) override
    {
        signal->NoteDeparted(id);
        signal->Raise(kDevices);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole, LPCWSTR) override
    {
        signal->Raise(kDevices);
        return S_OK;
    }
    /// Only the names, the enhancements switch and spatial sound matter here: some drivers
    /// report other properties many times a second
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY key) override
    {
        if (SameKey(key, kDeviceFriendlyName) || SameKey(key, kDeviceDesc) || SameKey(key, kDisableSysFx) ||
            SameKey(key, kSpatialState))
            signal->Raise(kDevices);
        return S_OK;
    }
};

class VolumeWatcher final : public IAudioEndpointVolumeCallback
{
    std::atomic<ULONG> refs { 1 };
    std::shared_ptr<Signal> signal;

public:
    explicit VolumeWatcher(std::shared_ptr<Signal> s) : signal(std::move(s)) { }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
    {
        if (!object)
            return E_POINTER;
        if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IAudioEndpointVolumeCallback))) {
            *object = static_cast<IAudioEndpointVolumeCallback*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG left = --refs;
        if (!left)
            delete this;
        return left;
    }

    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA data) override
    {
        // (Lightswitch's own changes too: the audio icon follows the flyout's slider)
        (void)data;
        signal->Raise(kLevels);
        return S_OK;
    }
};

/// Told by Windows when a spatial sound change (SetSpatial) is done. Agile, so Windows calls it
/// on its own thread rather than queueing the call for the UI thread; Update ends the change and
/// reads back what took.
class SpatialDone final : public ISetSpatialFormatDone
{
    std::atomic<ULONG> refs { 1 };
    std::shared_ptr<Signal> signal;

public:
    explicit SpatialDone(std::shared_ptr<Signal> s) : signal(std::move(s)) { }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
    {
        if (!object)
            return E_POINTER;
        if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, kISetSpatialFormatDone) ||
            IsEqualIID(iid, kIAgileObject)) {
            *object = static_cast<ISetSpatialFormatDone*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG left = --refs;
        if (!left)
            delete this;
        return left;
    }

    HRESULT STDMETHODCALLTYPE Invoke(IUnknown*, INT32) override
    {
        signal->Raise(kDevices);
        return S_OK;
    }
};

// ---------------------------------------------------------------------------------------------
// What is kept between reads

/// An active device's interfaces, for Poll and the setters
struct DeviceLink
{
    ComPtr<IMMDevice> device;
    ComPtr<IAudioEndpointVolume> volume;
    ComPtr<MeterInformation> meter;
    ComPtr<IAudioSessionManager2> sessions; ///< outputs only
    /// A driver with no hardware behind it (Steam's streaming devices, a virtual cable)
    bool software = false;
};

/// A stream recording from an input, kept open while Listen is on so Windows measures the input
/// (what it records is read and dropped)
struct Listener
{
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> capture;
};

/// The listener's buffer: what arrives between two polls (about 33 ms apart) and then some
constexpr REFERENCE_TIME kListenBuffer = 2'000'000; // 200 ms, in 100 ns units

struct SessionLink
{
    ComPtr<IAudioSessionControl2> control;
    ComPtr<ISimpleAudioVolume> volume;
    ComPtr<MeterInformation> meter;
};

int FlowIndex(Flow flow)
{
    return flow == Flow::Output ? 0 : 1;
}

int RoleIndex(Role role)
{
    return role == Role::Audio ? 0 : 1;
}

/// How long a spatial sound change may take before it is given up
constexpr ULONGLONG kSpatialTimeoutMs = 5000;

/// The result status (see ISetDefaultSpatialAudioFormatResult) for a format only its provider's
/// app may turn on: Windows answers it even where that app is installed and licensed
constexpr INT32 kSpatialAccessDenied = 1;

/// What to tell the user when Windows didn't make a spatial sound change, from the result's
/// status; anything else, a cancel or a timeout included, is a plain refusal. (It is kept until the
/// flyout hides, so the page translates it.)
const wchar_t* SpatialRefusal(INT32 status)
{
    switch (status) {
    case kSpatialAccessDenied:
        return TLater(L"Turn it on in the format's own app or in Windows Sound settings"); // lang: "it" is a format for spatial sound
    case 2: // licence expired
    case 3: // licence not valid for this endpoint
        return TLater(L"The licence has expired or doesn't cover this device");
    case 4: // not supported on this endpoint
        return TLater(L"This device can't use that format"); // lang: a format for spatial sound
    default:
        return TLater(L"Windows refused the change");
    }
}

/// A failure that means the interface itself is dead (its device went away and came back, or the
/// Windows Audio service restarted), not just that one call was refused
bool InterfaceLost(HRESULT hr)
{
    return hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING || hr == RPC_E_DISCONNECTED ||
           hr == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE);
}

/// The least time between two fresh reads asked for because of dead interfaces: should the new
/// ones be dead too, Poll's thirty calls a second don't turn into thirty reads
constexpr ULONGLONG kReconnectGapMs = 2000;
/// For this long after a device arrives, the default moving to it is Windows' doing: Windows
/// gives a new device the role a little after it reports the device itself
constexpr ULONGLONG kArrivalSettleMs = 2000;
/// How long a returning device keeps retrying its saved volume before giving up
constexpr ULONGLONG kReturnDeadlineMs = 5000;
/// Shortest gap between failed volume-restore tries on a returning device (paced against 30 Hz Poll)
constexpr ULONGLONG kReturnRetryGapMs = 250;

} // namespace

// ---------------------------------------------------------------------------------------------

struct Service::Impl
{
    std::shared_ptr<Signal> signal = std::make_shared<Signal>();
    Snapshot snapshot;

    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<DeviceWatcher> device_watcher;
    bool device_watch_registered = false;
    ComPtr<VolumeWatcher> volume_watcher;
    /// The default output's and input's volume, on which volume_watcher is registered
    std::map<std::wstring, ComPtr<IAudioEndpointVolume>> watched; ///< by device id

    ComPtr<IPolicyConfig> policy;
    bool policy_tried = false;
    ComPtr<ISpatialAudioDeviceConfigurationStatics> spatial;
    bool spatial_tried = false;
    /// The spatial sound change Windows is making (SetSpatial), until it ends or is given up: its
    /// progress, the same operation for its result, and the device it is for
    ComPtr<IAsyncInfoAbi> spatial_change;
    ComPtr<ISetSpatialFormatOperation> spatial_operation;
    std::wstring spatial_device;
    std::wstring spatial_format;
    ULONGLONG spatial_started = 0;
    /// Formats Windows refused as only their own app's to turn on, by device id and format id:
    /// not offered again on that device while the program runs, as trying again can't work
    std::set<std::pair<std::wstring, std::wstring>> spatial_denied;
    /// The last spatial change Windows didn't make, until TakeSpatialRefusal hands it out
    std::wstring refused_device;
    std::wstring refusal;
    /// When a dead interface last asked for a fresh read (0: never)
    ULONGLONG reconnect_asked = 0;
    /// A fresh read was asked for inside the gap and not yet made: Poll and Check ask again once
    /// the gap is over, so a read that ran while the service was still down is tried again
    bool reread_wanted = false;

    std::map<std::wstring, DeviceLink> links;                   ///< by device id (active devices)
    /// How many pages asked to Listen, and the inputs recorded from meanwhile (by device id)
    int listeners = 0;
    std::map<std::wstring, Listener> listening;
    std::map<std::wstring, std::vector<SessionLink>> app_links; ///< by app key
    std::map<std::wstring, std::wstring> program_names;         ///< by program path, while running

    /// [flow][role]: the default device last seen, and the one that had the role before it
    std::wstring current[2][2];
    std::wstring previous[2][2];
    /// [flow][role], while Remember is on: the devices chosen (priority order), the device the
    /// role was just given back to so the move it makes is not taken for a choice, and a manual
    /// selection kept until it leaves, powers off, a higher-priority device arrives, or the order
    /// changes.
    bool remember = false;
    std::vector<std::wstring> chosen[2][2];
    std::wstring restoring[2][2];
    std::wstring manual_override[2][2];
    std::wstring stored_picks[2][2]; ///< manual_override as it was last stored
    std::vector<std::wstring> stored_there; ///< ... and the devices of the orders that could be used at the last look
    bool start_adopt = false;        ///< ... and what is in use then is the choice (Remember's `adopt`)
    bool start_pending = false;      ///< Remember came before Windows Audio answered: its look at the defaults is owed
    /// When each device became active while the program watched (see kArrivalSettleMs)
    std::map<std::wstring, ULONGLONG> arrived_at;
    /// Devices Nova Lite reports as powered off (output + matching-adapter input) at the last read
    choices::HeadsetPower headset_power;
    /// While Remember is on: each device's last volume, most recently changed first, and
    /// whether that has changed since it was last stored
    std::vector<std::pair<std::wstring, int>> volumes;
    bool volumes_dirty = false;
    /// Devices that have just come back, until their volume can be read and set back (or deadline expires)
    struct Returning
    {
        ULONGLONG deadline = 0;
        ULONGLONG next_try = 0;
    };
    std::map<std::wstring, Returning> returning;
    std::map<std::wstring, int> not_set_back; ///< the volume of each that didn't take its kept one in time

    /// Nova Lite's volume pipe, from the first time an output of SteelSeries' is seen (a thread
    /// that waits for Nova Lite is no use to anybody else); and the default output for media
    /// (eMultimedia), the one whose volume Nova Lite may own
    std::unique_ptr<nova::Client> nova;
    bool steelseries = false; ///< a listing had such an output
    std::wstring media_output;

    Impl(HWND window, UINT message)
    {
        signal->window = window;
        signal->message = message;
    }

    /// Listens to Nova Lite once there is a headset it may run
    void MeetNovaLite()
    {
        if (nova || !steelseries)
            return;
        // (volume steps raise kLevels; connection, active endpoint and headset updates also raise kHeadset)
        nova = std::make_unique<nova::Client>(
            [s = signal](bool headset) { s->Raise(headset ? (kLevels | kHeadset) : kLevels); });
    }

    ~Impl()
    {
        nova.reset();
        SaveVolumes();
        // A late call from Windows finds no window and posts nothing
        signal->window = nullptr;
        Unwatch();
        if (enumerator && device_watcher && device_watch_registered)
            enumerator->UnregisterEndpointNotificationCallback(device_watcher.Get());
        StopListening();
        app_links.clear();
        links.clear();
        spatial_change.Reset();
        spatial_operation.Reset();
        spatial.Reset();
        policy.Reset();
        volume_watcher.Reset();
        device_watcher.Reset();
        enumerator.Reset();
    }

    bool Connect()
    {
        if (enumerator)
            return true;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                    Out(enumerator)))) {
            enumerator.Reset();
            return false;
        }
        device_watcher.Attach(new DeviceWatcher(signal));
        device_watch_registered = SUCCEEDED(enumerator->RegisterEndpointNotificationCallback(device_watcher.Get()));
        return true;
    }

    IPolicyConfig* Policy()
    {
        if (!policy_tried) {
            policy_tried = true;
            if (FAILED(CoCreateInstance(kPolicyConfigClient, nullptr, CLSCTX_ALL, kIPolicyConfig, Out(policy))))
                policy.Reset();
        }
        return policy.Get();
    }

    ISpatialAudioDeviceConfigurationStatics* Spatial()
    {
        if (!spatial_tried) {
            spatial_tried = true;
            HString name(L"Windows.Media.Audio.SpatialAudioDeviceConfiguration");
            if (!name.Get() ||
                FAILED(Combase().factory(name.Get(), kISpatialAudioDeviceConfigurationStatics, Out(spatial))))
                spatial.Reset();
        }
        return spatial.Get();
    }

    /**
     * Passes `hr` through. When it says the interface is dead, asks Update to read everything
     * again, which activates new ones: Windows doesn't always report a device change when its
     * audio service restarts, and until then sliders and meters would do nothing.
     */
    HRESULT Note(HRESULT hr)
    {
        if (InterfaceLost(hr))
            AskReread();
        return hr;
    }

    /// Asks Update to read everything again, at most once per kReconnectGapMs. Inside the gap the
    /// ask is kept (reread_wanted) for RetryReread, rather than dropped: the read it would follow
    /// usually runs while the service is still starting, and finds it down again.
    void AskReread()
    {
        reread_wanted = true;
        RetryReread();
    }

    void RetryReread()
    {
        if (!reread_wanted)
            return;
        ULONGLONG now = GetTickCount64();
        if (reconnect_asked == 0 || now - reconnect_asked >= kReconnectGapMs) {
            reconnect_asked = now;
            reread_wanted = false;
            signal->Raise(kDevices);
        }
    }

    std::set<std::wstring> left; ///< for TakeLeft

    // ---- Reading

    void Refresh()
    {
        // This is the read asked for; a failure from here on asks again
        reread_wanted = false;
        std::set<std::wstring> departed = signal->TakeDeparted();
        left.insert(departed.begin(), departed.end());
        Snapshot next;
        std::map<std::wstring, DeviceLink> next_links;
        if (!Connect() || !ReadDevices(Flow::Output, next.outputs, next_links)) {
            Unwatch();
            StopListening();
            app_links.clear();
            links.clear();
            snapshot = Snapshot();
            // The enumerator may be what died (its service restarted): the next Connect makes a
            // new one, and with it a new watch for device changes
            if (enumerator && device_watcher && device_watch_registered)
                enumerator->UnregisterEndpointNotificationCallback(device_watcher.Get());
            device_watch_registered = false;
            device_watcher.Reset();
            enumerator.Reset();
            /* Tried again, the first listing too: it fails only while Windows' audio services are
             * down or still starting (a PC without audio devices lists fine, empty). The gap
             * between tries keeps this slow, and only Poll (a page on screen) and Check (the
             * audio icon) try again, so nothing runs while audio isn't shown. */
            AskReread();
            return;
        }
        next.available = true;
        ReadDevices(Flow::Input, next.inputs, next_links);
        // (the outputs' volumes were read before this, so Nova Lite's goes on them now)
        MeetNovaLite();
        media_output = DefaultId(Flow::Output, eMultimedia);
        for (auto& device : next.outputs)
            if (auto link = next_links.find(device.id); device.state == State::Active && link != next_links.end())
                ReadVolume(link->second, device);
        std::set<std::wstring> last_off_ids = headset_power.off;
        std::set<std::wstring> switched_on = ReadHeadsetPower(next);
        const std::set<std::wstring>& off_ids = headset_power.off;
        std::set<std::wstring> arrived[2];
        if (snapshot.available) {
            for (int f = 0; f < 2; ++f) {
                const auto& list = f == 0 ? next.outputs : next.inputs;
                const auto& before = f == 0 ? snapshot.outputs : snapshot.inputs;
                for (const auto& d : list) {
                    bool now_usable = d.state == State::Active && !off_ids.count(d.id);
                    bool was_usable = ActiveIn(before, d.id) && !departed.count(d.id) && !switched_on.count(d.id);
                    if (now_usable && !was_usable)
                        arrived[f].insert(d.id);
                }
            }
        }
        for (int f = 0; f < 2; ++f) {
            const auto& next_list = f == 0 ? next.outputs : next.inputs;
            for (int r = 0; r < 2; ++r) {
                std::wstring& ov = manual_override[f][r];
                if (!ov.empty() && (!ActiveIn(next_list, ov) || departed.count(ov)
                                    || (off_ids.count(ov) && !last_off_ids.count(ov))))
                    ov.clear();
                std::wstring& res = restoring[f][r];
                if (!res.empty() && (!ActiveIn(next_list, res) || departed.count(res)))
                    res.clear();
            }
        }
        ULONGLONG read_at = GetTickCount64();
        std::erase_if(arrived_at, [&](const auto& a) { return read_at - a.second >= kArrivalSettleMs; });
        for (const auto& ids : arrived)
            for (const auto& id : ids)
                arrived_at[id] = read_at;
        bool windows_moved[2][2] = {};
        ReadDefaults(Flow::Output, next.outputs, departed, windows_moved[0]);
        ReadDefaults(Flow::Input, next.inputs, departed, windows_moved[1]);
        // A headset switched off meanwhile: only after the read, which still has to know that a
        // move to it was this program's own and not the user's choice
        for (auto& flow : restoring)
            for (auto& res : flow)
                if (off_ids.count(res))
                    res.clear();
        Sort(next.outputs);
        Sort(next.inputs);
        MarkReturning(next, departed);
        links = std::move(next_links);
        snapshot = std::move(next);
        if (remember && std::exchange(start_pending, false))
            StartChoices(std::exchange(start_adopt, false));
        else
            RestoreChoices({}, windows_moved, arrived);
        SavePicks();
        NoteVolumes();
        SaveVolumes();
        Watch();
        ReadApps();
        SyncListening();
    }

    /// Every device in one direction that is on, switched off or waiting for something in its
    /// jack; false when Windows can't list them. A device that goes away while it is read is left
    /// out.
    bool ReadDevices(Flow flow, std::vector<Device>& list, std::map<std::wstring, DeviceLink>& next_links)
    {
        // Unplugged ones are listed too: enabling a jack with nothing in it leaves it unplugged,
        // and it must stay on the page to be disabled again
        ComPtr<IMMDeviceCollection> collection;
        if (FAILED(enumerator->EnumAudioEndpoints(flow == Flow::Output ? eRender : eCapture,
                                                  DEVICE_STATE_ACTIVE | DEVICE_STATE_DISABLED | DEVICE_STATE_UNPLUGGED,
                                                  collection.ReleaseAndGetAddressOf())))
            return false;
        UINT count = 0;
        if (FAILED(collection->GetCount(&count)))
            return false;
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IMMDevice> endpoint;
            if (FAILED(collection->Item(i, endpoint.ReleaseAndGetAddressOf())) || !endpoint)
                continue;
            Device device;
            device.flow = flow;
            DeviceLink link;
            if (ReadDevice(endpoint.Get(), device, link)) {
                if (device.state == State::Active)
                    next_links[device.id] = std::move(link);
                list.push_back(std::move(device));
            }
        }
        return true;
    }

    bool ReadDevice(IMMDevice* endpoint, Device& device, DeviceLink& link)
    {
        LPWSTR raw = nullptr;
        if (FAILED(endpoint->GetId(&raw)) || !raw)
            return false;
        device.id = raw;
        CoTaskMemFree(raw);
        DWORD state = 0;
        if (FAILED(endpoint->GetState(&state)))
            return false;
        if (state & DEVICE_STATE_ACTIVE)
            device.state = State::Active;
        else if (state & DEVICE_STATE_DISABLED)
            device.state = State::Disabled;
        else if (state & DEVICE_STATE_UNPLUGGED)
            device.state = State::Unplugged;
        else
            return false;

        ComPtr<IPropertyStore> props;
        if (SUCCEEDED(endpoint->OpenPropertyStore(STGM_READ, props.ReleaseAndGetAddressOf())) && props) {
            device.name = ReadString(props.Get(), kDeviceDesc);
            device.adapter = ReadString(props.Get(), kInterfaceFriendlyName);
            device.full_name = ReadString(props.Get(), kDeviceFriendlyName);
            device.container = ReadContainer(props.Get());
            DropNumberPrefix(device.adapter, device.full_name);
            DWORD form_factor = 10;
            if (ReadNumber(props.Get(), kFormFactor, form_factor))
                device.kind = KindOf(form_factor);
        }
        if (device.full_name.empty())
            device.full_name = device.adapter.empty() ? device.name : device.name + L" (" + device.adapter + L")";
        if (device.name.empty())
            device.name = device.full_name;
        // ("BTHENUM", "BTHHFENUM" hands-free, "BTHLEDevice" LE Audio)
        std::wstring bus = props ? ReadString(props.Get(), kDeviceEnumerator) : std::wstring();
        device.bluetooth = _wcsnicmp(bus.c_str(), L"BTH", 3) == 0;
        if (device.flow == Flow::Output && props && _wcsicmp(bus.c_str(), L"USB") == 0)
            steelseries |= nova::SteelSeries(ReadString(props.Get(), kDevicePath));

        if (device.state == State::Active) {
            link.device = endpoint;
            link.software = _wcsicmp(bus.c_str(), L"ROOT") == 0 || _wcsicmp(bus.c_str(), L"SWD") == 0;
            // Through Note: while the audio service is down these fail and leave nothing to call,
            // so nothing else would find out and ask for another read
            Note(endpoint->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, Out(link.volume)));
            Note(endpoint->Activate(kIMeterInformation, CLSCTX_ALL, nullptr, Out(link.meter)));
            if (device.flow == Flow::Output)
                Note(endpoint->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, Out(link.sessions)));
            ReadVolume(link, device);
            float peak = 0.f;
            if (link.meter && SUCCEEDED(link.meter->GetPeakValue(&peak)))
                device.peak = peak;
        }
        ReadEnhancements(device.id, device.has_enhancements, device.enhancements);
        if (device.flow == Flow::Output && device.state == State::Active && props)
            ReadSpatial(props.Get(), device);
        return true;
    }

    bool ReadVolume(const DeviceLink& link, Device& device)
    {
        float level = 0.f;
        BOOL mute = FALSE;
        if (!link.volume || FAILED(Note(link.volume->GetMasterVolumeLevelScalar(&level))) ||
            FAILED(Note(link.volume->GetMute(&mute))))
            return false;
        device.has_volume = true;
        device.volume = Percent(level);
        device.muted = mute != FALSE;
        // Mute stays Windows' own (it works for these headsets, and Nova Lite reports Windows' too)
        auto owned = NovaVolume(device.id);
        device.nova_lite = owned.has_value();
        if (owned)
            device.volume = *owned;
        return true;
    }

    /// Nova Lite's volume of this device, where Nova Lite says it owns the volume of the
    /// default output for media and this is it
    std::optional<int> NovaVolume(const std::wstring& id) const
    {
        if (!nova || id.empty() || id != media_output)
            return std::nullopt;
        auto report = nova->Current();
        if (!report || !report->active)
            return std::nullopt;
        // (an endpoint id is plain ASCII)
        std::string narrow(id.begin(), id.end());
        if (!nova::SameEndpoint(narrow, report->endpoint))
            return std::nullopt;
        return report->percent;
    }

    /// Enhancements live in the endpoint's effects store, which only IPolicyConfig reaches. A
    /// device without any effect has nothing to switch, whatever the switch says.
    bool ReadEnhancements(const std::wstring& id, bool& has, bool& on)
    {
        has = on = false;
        IPolicyConfig* config = Policy();
        if (!config)
            return false;
        bool any = false;
        for (DWORD pid : kEffectPids) {
            PropValue value;
            if (SUCCEEDED(config->GetPropertyValue(id.c_str(), TRUE, PROPERTYKEY { kEffectKeys, pid }, &value.v)) &&
                HasValue(value.v)) {
                any = true;
                break;
            }
        }
        if (!any)
            return false;
        // Absent or 0: on (Windows 11's "Device Default Effects" deletes the value); else off
        PropValue disable;
        bool off = false;
        if (SUCCEEDED(config->GetPropertyValue(id.c_str(), TRUE, kDisableSysFx, &disable.v)) &&
            (disable.v.vt == VT_UI4 || disable.v.vt == VT_UINT || disable.v.vt == VT_I4 || disable.v.vt == VT_INT))
            off = disable.v.ulVal != 0;
        has = true;
        on = !off;
        return true;
    }

    /**
     * The spatial formats to offer. Windows' own setting reads them from the endpoint's
     * property store, which lists every format Windows knows of, installed or not, one blob each:
     * the name (256 characters) at its start, a Store link (128 characters), the format's id,
     * then a number that is 1 when the format can be used now (Windows Sonic always; Dolby and DTS
     * once their apps are installed). On Windows 11 (build 26200) a blob is 834 bytes; a longer
     * one (an 842-byte form has been reported) is taken to have a header before the name, so its
     * fields are read that much further in.
     */
    /// Whether a format is offered for the device: not one Windows refused as only its own app's
    /// to turn on (see spatial_denied), unless it is the one in use, which always shows
    bool Offered(const std::wstring& device_id, const GUID& format, const GUID& in_use) const
    {
        return IsEqualGUID(format, in_use) || !spatial_denied.contains({ device_id, GuidString(format) });
    }

    void ReadSpatial(IPropertyStore* props, Device& device)
    {
        ISpatialAudioDeviceConfigurationStatics* statics = Spatial();
        if (!statics)
            return;
        ComPtr<ISpatialAudioDeviceConfiguration> config;
        HString path(InterfacePath(device.id));
        if (!path.Get() || FAILED(statics->GetForDeviceId(path.Get(), config.ReleaseAndGetAddressOf())) || !config)
            return;
        boolean supported = 0;
        if (FAILED(config->get_IsSpatialAudioSupported(&supported)) || !supported)
            return;
        HString in_use_text;
        GUID in_use = kNoGuid;
        if (SUCCEEDED(config->get_DefaultSpatialAudioFormat(in_use_text.Put())) &&
            !ParseGuid(in_use_text.Str(), in_use))
            in_use = kNoGuid; // empty: off

        std::vector<SpatialOption> options { { L"", L"Off" } }; // (the page has its own word for it)
        std::wstring in_use_name;
        int misses = 0;
        for (DWORD pid = 2; pid < 32 && misses < 3; ++pid) {
            PropValue value;
            if (FAILED(props->GetValue(PROPERTYKEY { kSpatialListKeys, pid }, &value.v)) || value.v.vt != VT_BLOB ||
                value.v.blob.cbSize < 834 || !value.v.blob.pBlobData) {
                ++misses;
                continue;
            }
            misses = 0;
            const BYTE* blob = value.v.blob.pBlobData + (value.v.blob.cbSize - 834);
            GUID format;
            DWORD usable = 0;
            wchar_t name[257] = {};
            std::memcpy(&format, blob + 768, sizeof(format));
            std::memcpy(&usable, blob + 784, sizeof(usable));
            std::memcpy(name, blob, 512);
            std::wstring label = Trim(std::wstring(name, wcsnlen(name, 256)));
            if (label.empty() && KnownSpatialName(format))
                label = KnownSpatialName(format);
            if (label.empty())
                label = GuidString(format);
            if (IsEqualGUID(format, in_use))
                in_use_name = label;
            if (usable == 1 && !IsEqualGUID(format, kNoGuid) && Offered(device.id, format, in_use))
                options.push_back({ GuidString(format), label });
        }
        // Where that list can't be read (its layout is undocumented and may change), the formats
        // Windows knows by name are asked about one by one
        if (options.size() == 1)
            for (const auto& known : kKnownSpatial) {
                std::wstring id = GuidString(known.id);
                HString format(id);
                boolean can = 0;
                if (Offered(device.id, known.id, in_use) && format.Get() &&
                    SUCCEEDED(config->IsSpatialAudioFormatSupported(format.Get(), &can)) && can)
                    options.push_back({ id, known.name });
            }

        int index = 0;
        if (!IsEqualGUID(in_use, kNoGuid)) {
            std::wstring id = GuidString(in_use);
            auto found = std::find_if(options.begin(), options.end(),
                                      [&](const SpatialOption& o) { return _wcsicmp(o.id.c_str(), id.c_str()) == 0; });
            if (found == options.end()) {
                // Set, though not listed as usable now (its app was removed since): offered so
                // the setting in force shows
                if (in_use_name.empty())
                    in_use_name = KnownSpatialName(in_use) ? KnownSpatialName(in_use) : id;
                options.push_back({ id, in_use_name });
                found = options.end() - 1;
            }
            index = int(found - options.begin());
        }
        // Off alone is nothing to choose: the device is left without spatial sound options
        if (options.size() < 2)
            return;
        device.spatial = index;
        device.spatial_options = std::move(options);
    }

    std::wstring DefaultId(Flow flow, ERole role)
    {
        ComPtr<IMMDevice> endpoint;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(flow == Flow::Output ? eRender : eCapture, role,
                                                       endpoint.ReleaseAndGetAddressOf())) ||
            !endpoint)
            return {};
        LPWSTR raw = nullptr;
        if (FAILED(endpoint->GetId(&raw)) || !raw)
            return {};
        std::wstring id = raw;
        CoTaskMemFree(raw);
        return id;
    }

    void ReadDefaults(Flow flow, std::vector<Device>& list, const std::set<std::wstring>& departed, bool windows_moved[2])
    {
        int f = FlowIndex(flow);
        const ERole roles[2] = { eConsole, eCommunications };
        for (int r = 0; r < 2; ++r) {
            windows_moved[r] = false;
            std::wstring now = DefaultId(flow, roles[r]);
            if (now.empty())
                continue;
            if (remember && !current[f][r].empty() && current[f][r] != now)
                Noticed(f, r, current[f][r], now, list, departed, windows_moved[r]);
            // A move from one device to another remembers the first, for UnsetDefault. With no
            // default for a moment (its device was unplugged) the last one is kept.
            if (!current[f][r].empty() && current[f][r] != now)
                previous[f][r] = current[f][r];
            current[f][r] = now;
            // (Windows only makes an active device the default; the check keeps it that way here)
            for (auto& device : list)
                if (device.id == now && device.state == State::Active)
                    (r == 0 ? device.default_audio : device.default_comms) = true;
        }
    }

    static bool ActiveIn(const std::vector<Device>& list, const std::wstring& id)
    {
        for (const auto& device : list)
            if (device.id == id)
                return device.state == State::Active;
        return false;
    }

    static bool UsableIn(const std::vector<Device>& list, const std::set<std::wstring>& off, const std::wstring& id)
    {
        return ActiveIn(list, id) && !off.count(id);
    }

    /// Takes in what Nova Lite says of its headset's power switch; returns the devices of a
    /// headset that has just been switched on
    std::set<std::wstring> ReadHeadsetPower(const Snapshot& snap)
    {
        auto h = nova ? nova->CurrentHeadset() : std::nullopt;
        if (!h || !h->station || !h->on)
            return headset_power.Report(h.has_value(), choices::Power::Unknown);
        if (*h->on)
            return headset_power.Report(true, choices::Power::On);
        std::set<std::wstring> ids = NovaIds(snap);
        return headset_power.Report(true, ids.empty() ? choices::Power::Unknown : choices::Power::Off, std::move(ids));
    }

    /// Output and matching-adapter input ids of Nova Lite's headset
    std::set<std::wstring> NovaIds(const Snapshot& snap) const
    {
        std::set<std::wstring> off;
        auto r = nova ? nova->Current() : std::nullopt;
        if (!r || r->endpoint.empty())
            return off;
        for (const auto& d : snap.outputs) {
            std::string narrow(d.id.begin(), d.id.end());
            if (!nova::SameEndpoint(narrow, r->endpoint))
                continue;
            off.insert(d.id);
            if (!d.adapter.empty()) {
                for (const auto& in : snap.inputs)
                    if (_wcsicmp(in.adapter.c_str(), d.adapter.c_str()) == 0)
                        off.insert(in.id);
            }
            break;
        }
        return off;
    }

    void SaveChoices(int f, int r)
    {
        settings::SetAudioChoices(f, r, chosen[f][r]);
    }

    void Chose(int f, int r, const std::wstring& id)
    {
        if (choices::Choose(chosen[f][r], id))
            SaveChoices(f, r);
    }

    /// The role moved from `was` to `now` (`list`: the devices as they are now; `snapshot`
    /// still has them as they were; `departed`: ids that left Active since the last read)
    void Noticed(int f, int r, const std::wstring& was, const std::wstring& now, const std::vector<Device>& list,
                 const std::set<std::wstring>& departed, bool& windows_moved)
    {
        if (restoring[f][r] == now) {
            restoring[f][r].clear();
            return;
        }
        if (manual_override[f][r] == now)
            return;
        const auto& before = f == 0 ? snapshot.outputs : snapshot.inputs;
        bool was_still = ActiveIn(list, was) && !departed.count(was);
        // (a device that came a moment ago: Windows gives it the role a little after it arrives)
        bool now_was = ActiveIn(before, now) && !departed.count(now) && !arrived_at.count(now);
        if (choices::WasChosen(was_still, now_was)) {
            Chose(f, r, now);
            manual_override[f][r] = now;
            hdrlog::Write("Audio: default %s%s was set to %s in Windows or by another program; kept as the choice", f == 0 ? "output" : "input",
                          r == 1 ? " for calls" : "", Tag(now).c_str());
            return;
        }
        // Accept a newly connected unranked Bluetooth device when Windows moves the role to it
        if (!now_was && choices::RankOf(chosen[f][r], now) == chosen[f][r].size()) {
            for (const auto& d : list) {
                if (d.id == now && d.bluetooth && d.state == State::Active) {
                    Chose(f, r, now);
                    manual_override[f][r].clear();
                    hdrlog::Write("Audio: accepted newly connected Bluetooth %s%s", f == 0 ? "output" : "input",
                                  r == 1 ? " for calls" : "");
                    return;
                }
            }
        }
        windows_moved = true;
    }

    // ---- Volumes (Remember)

    int* KeptVolume(const std::wstring& id)
    {
        for (auto& [kept, percent] : volumes)
            if (kept == id)
                return &percent;
        return nullptr;
    }

    /**
     * A device that comes back (plugged in, enabled, in range) at another volume than it had
     * when it left gets that back: some reset to full whenever they connect. Its volume often
     * can't be read on the first read after it returns, so it waits in `returning` until it can.
     * `next`: the read just made; `snapshot` still has the devices as they were. Not on the first
     * read, when nothing is known of where a device has been.
     */
    void MarkReturning(const Snapshot& next, const std::set<std::wstring>& departed)
    {
        if (!remember || !snapshot.available)
            return;
        ULONGLONG now = GetTickCount64();
        for (int f = 0; f < 2; ++f) {
            const auto& list = f == 0 ? next.outputs : next.inputs;
            const auto& before = f == 0 ? snapshot.outputs : snapshot.inputs;
            for (const auto& device : list)
                if (device.state != State::Active)
                    returning.erase(device.id);
                else if (!ActiveIn(before, device.id) || departed.count(device.id))
                {
                    returning[device.id] = { now + kReturnDeadlineMs, 0 };
                    not_set_back.erase(device.id);
                }
        }
    }

    /// The volume of every active device as read now, kept (the changed one first); a device
    /// that came back gets its kept volume first
    void NoteVolumes()
    {
        if (!remember || !snapshot.available)
            return;
        ULONGLONG now = GetTickCount64();
        for (auto* list : { &snapshot.outputs, &snapshot.inputs })
            for (auto& device : *list) {
                auto ret = returning.find(device.id);
                if (ret == returning.end())
                    continue;
                if (now >= ret->second.deadline && device.has_volume)
                    not_set_back[device.id] = device.volume;
                // (Windows can't set it: Nova Lite keeps its own)
                if (device.nova_lite || device.state != State::Active || now >= ret->second.deadline) {
                    returning.erase(ret);
                    continue;
                }
                auto link = links.find(device.id);
                if (!device.has_volume || link == links.end() || !link->second.volume)
                    continue; // (not yet; expires at deadline)
                const int* kept = KeptVolume(device.id);
                if (!kept || *kept == device.volume) {
                    returning.erase(ret);
                    continue;
                }
                if (now < ret->second.next_try)
                    continue;
                // (a device just back may refuse at first: retried with pacing until deadline)
                HRESULT hr = Note(link->second.volume->SetMasterVolumeLevelScalar(float(*kept) / 100.f, &kOwnChange));
                if (SUCCEEDED(hr)) {
                    hdrlog::Write("Audio: a device came back at %d%%, set back to %d%%", device.volume, *kept);
                    device.volume = *kept;
                    returning.erase(ret);
                } else {
                    ret->second.next_try = now + kReturnRetryGapMs;
                }
            }
        std::erase_if(returning, [&](const auto& item) {
            const Device* d = Find(item.first);
            return !d || d->state != State::Active || now >= item.second.deadline;
        });
        for (const auto* list : { &snapshot.outputs, &snapshot.inputs })
            for (const auto& device : *list) {
                if (device.state != State::Active || !device.has_volume || device.nova_lite || returning.count(device.id))
                    continue;
                int* kept = KeptVolume(device.id);
                if (kept && *kept == device.volume) {
                    not_set_back.erase(device.id);
                    continue;
                }
                // (still at what it came back with, and refused the kept one: that is not the user's volume)
                if (auto n = not_set_back.find(device.id); n != not_set_back.end()) {
                    if (kept && n->second == device.volume)
                        continue;
                    not_set_back.erase(n);
                }
                volumes.erase(std::remove_if(volumes.begin(), volumes.end(), [&](const auto& v) { return v.first == device.id; }),
                              volumes.end());
                volumes.insert(volumes.begin(), { device.id, device.volume });
                if (volumes.size() > 32)
                    volumes.resize(32);
                volumes_dirty = true;
            }
    }

    void SaveVolumes()
    {
        if (!volumes_dirty)
            return;
        volumes_dirty = false;
        settings::SetAudioVolumes(volumes);
    }

    /// The roles that go to the first device there in their order, whatever has them now, or to
    /// the one named for them
    struct Forced
    {
        bool role[2][2] = {};
        std::wstring to[2][2];
    };

    void RestoreChoicesForced(const Forced& forced)
    {
        bool empty_wm[2][2] = {};
        std::set<std::wstring> empty_arr[2];
        RestoreChoices(forced, empty_wm, empty_arr);
    }

    /// The order of one role was changed: its first device there gets it now. The other roles
    /// stay as they are.
    void ForceOrder(int f, int r)
    {
        manual_override[f][r].clear();
        restoring[f][r].clear();
        Forced forced;
        forced.role[f][r] = true;
        RestoreChoicesForced(forced);
        SavePicks();
    }

    /// An audio device in the log: the start of its own number (names can hold their owner's)
    static std::string Tag(const std::wstring& id)
    {
        size_t at = id.rfind(L'{');
        std::string tag;
        for (size_t i = at == std::wstring::npos ? 0 : at + 1; i < id.size() && tag.size() < 8; i++)
            tag += id[i] < 0x80 ? char(id[i]) : '?';
        return tag;
    }

    /// Which devices of the orders could be used at the last look, for the next start (see PickAtStart)
    void SaveThere()
    {
        std::vector<std::wstring> now;
        for (int f = 0; f < 2; ++f)
            for (const auto& d : f == 0 ? snapshot.outputs : snapshot.inputs)
                for (int r = 0; r < 2; ++r)
                    if (d.state == State::Active && !headset_power.off.count(d.id)
                        && choices::RankOf(chosen[f][r], d.id) < chosen[f][r].size()) {
                        now.push_back(d.id);
                        break;
                    }
        std::sort(now.begin(), now.end());
        if (stored_there != now) {
            stored_there = now;
            settings::SetAudioThere(now);
        }
    }

    void SavePicks()
    {
        if (!remember || !snapshot.available)
            return;
        SaveThere();
        bool same = true;
        for (int f = 0; f < 2; ++f)
            for (int r = 0; r < 2; ++r)
                same &= std::exchange(stored_picks[f][r], manual_override[f][r]) == manual_override[f][r];
        if (!same)
            settings::SetAudioPicked(stored_picks);
    }

    /// Remember was switched on (`adopt`: what is in use now is the choice) or the program has
    /// started: each role as it was left, or by its order
    void StartChoices(bool adopt)
    {
        bool known = settings::GetAudioPicked(stored_picks);
        std::vector<std::wstring> there;
        const bool there_known = settings::GetAudioThere(there);
        auto came = [&](const std::wstring& id) { return there_known && std::find(there.begin(), there.end(), id) == there.end(); };
        Forced forced;
        for (int f = 0; f < 2; ++f) {
            const auto& list = f == 0 ? snapshot.outputs : snapshot.inputs;
            auto usable = [&](const std::wstring& id) { return UsableIn(list, headset_power.off, id); };
            for (int r = 0; r < 2; ++r) {
                manual_override[f][r].clear();
                // (with nothing kept yet, what is in use now is what was chosen)
                const std::wstring& now = current[f][r];
                if ((adopt || chosen[f][r].empty()) && ActiveIn(list, now)) {
                    Chose(f, r, now);
                    if (adopt)
                        manual_override[f][r] = now;
                }
                if (adopt)
                    continue;
                manual_override[f][r] = choices::PickAtStart(chosen[f][r], now, known ? &stored_picks[f][r] : nullptr, usable, came);
                forced.to[f][r] = manual_override[f][r];
                forced.role[f][r] = true;
            }
        }
        if (!adopt)
            RestoreChoicesForced(forced);
        if (!known)
            settings::SetAudioPicked(stored_picks);
        SavePicks();
    }

    /// Each role to the ranked usable device DecideRestore picks (after a read, headset change, or reorder)
    void RestoreChoices(const Forced& forced, const bool windows_moved[2][2], const std::set<std::wstring> arrived[2])
    {
        if (!remember || !snapshot.available)
            return;
        for (int f = 0; f < 2; ++f) {
            const auto& list = f == 0 ? snapshot.outputs : snapshot.inputs;
            auto usable = [&](const std::wstring& id) { return UsableIn(list, headset_power.off, id); };
            auto is_arrived = [&](const std::wstring& id) { return arrived[f].count(id) != 0; };
            for (int r = 0; r < 2; ++r) {
                bool force = forced.role[f][r];
                choices::RestoreInput in { chosen[f][r], current[f][r], manual_override[f][r],
                                           windows_moved[f][r], force, usable, is_arrived };
                std::wstring want = forced.to[f][r].empty() ? choices::DecideRestore(in) : forced.to[f][r];
                // (a device ahead of the pick came and has the role now: that pick is over)
                if (is_arrived(current[f][r]) && choices::Outranks(chosen[f][r], current[f][r], manual_override[f][r]))
                    manual_override[f][r].clear();
                if (want.empty() || want == current[f][r]) {
                    if (current[f][r] == restoring[f][r])
                        restoring[f][r].clear();
                    continue;
                }
                // (asked once: a device that refuses the role is not asked again at every read)
                if (!force && restoring[f][r] == want)
                    continue;
                IPolicyConfig* config = Policy();
                if (!config)
                    return;
                // Windows reports the move, and the read that follows shows it
                bool ok;
                if (r == 0) {
                    bool console = SUCCEEDED(config->SetDefaultEndpoint(want.c_str(), eConsole));
                    bool multimedia = SUCCEEDED(config->SetDefaultEndpoint(want.c_str(), eMultimedia));
                    ok = console && multimedia;
                } else {
                    ok = SUCCEEDED(config->SetDefaultEndpoint(want.c_str(), eCommunications));
                }
                if (ok) {
                    restoring[f][r] = want;
                    if (manual_override[f][r] != want)
                        manual_override[f][r].clear();
                    hdrlog::Write("Audio: restored default %s%s (%s)", f == 0 ? "output" : "input", r == 1 ? " for calls" : "", Tag(want).c_str());
                } else {
                    hdrlog::Write("Audio: Windows refused default %s%s restore", f == 0 ? "output" : "input",
                                  r == 1 ? " for calls" : "");
                }
            }
        }
    }

    /// Re-evaluates defaults when Nova Lite reports the headset powered on or off
    void HeadsetPowerChanged()
    {
        if (!snapshot.available)
            return;
        std::set<std::wstring> last_off_ids = headset_power.off;
        std::set<std::wstring> switched_on = ReadHeadsetPower(snapshot);
        const std::set<std::wstring>& new_off = headset_power.off;
        if (new_off == last_off_ids && switched_on.empty())
            return;
        std::set<std::wstring> arrived[2];
        for (const auto& id : switched_on) {
            for (int f = 0; f < 2; ++f)
                if (ActiveIn(f == 0 ? snapshot.outputs : snapshot.inputs, id))
                    arrived[f].insert(id);
        }
        for (const auto& id : new_off) {
            if (last_off_ids.count(id))
                continue;
            for (int f = 0; f < 2; ++f)
                for (int r = 0; r < 2; ++r) {
                    if (manual_override[f][r] == id)
                        manual_override[f][r].clear();
                    // (a move not read back yet stays known as this program's own)
                    if (restoring[f][r] == id && current[f][r] == id)
                        restoring[f][r].clear();
                }
        }
        bool empty_wm[2][2] = {};
        RestoreChoices({}, empty_wm, arrived);
        SavePicks();
    }

    /// Active, then unplugged, then disabled, each by name. A default moving doesn't reorder
    /// them, so the row under the mouse stays the one that was clicked.
    static void Sort(std::vector<Device>& list)
    {
        auto rank = [](const Device& d) {
            switch (d.state) {
            case State::Active: return 0;
            case State::Unplugged: return 1;
            case State::Disabled: return 2;
            }
            return 2;
        };
        std::sort(list.begin(), list.end(), [&](const Device& a, const Device& b) {
            if (rank(a) != rank(b))
                return rank(a) < rank(b);
            if (int c = CompareNames(a.name, b.name))
                return c < 0;
            if (int c = CompareNames(a.full_name, b.full_name))
                return c < 0;
            return a.id < b.id;
        });
    }

    std::wstring ProgramName(const std::wstring& path)
    {
        auto found = program_names.find(path);
        if (found != program_names.end())
            return found->second;
        std::wstring name = FileDescription(path);
        if (name.empty())
            name = FileStem(path);
        program_names[path] = name;
        return name;
    }

    /// The apps with sessions on the active outputs, each process's sessions on a device as one
    void ReadApps()
    {
        std::vector<App> apps;
        std::map<std::wstring, std::vector<SessionLink>> next;
        std::map<std::wstring, size_t> index;
        for (const auto& device : snapshot.outputs) {
            if (device.state != State::Active)
                continue;
            auto link = links.find(device.id);
            if (link == links.end() || !link->second.sessions)
                continue;
            ComPtr<IAudioSessionEnumerator> sessions;
            int count = 0;
            if (FAILED(Note(link->second.sessions->GetSessionEnumerator(sessions.ReleaseAndGetAddressOf()))) ||
                !sessions ||
                FAILED(sessions->GetCount(&count)))
                continue;
            for (int i = 0; i < count; ++i) {
                ComPtr<IAudioSessionControl> control;
                ComPtr<IAudioSessionControl2> control2;
                AudioSessionState state = AudioSessionStateExpired;
                if (FAILED(sessions->GetSession(i, control.ReleaseAndGetAddressOf())) || !control ||
                    FAILED(control.As(&control2)) || FAILED(control2->GetState(&state)) ||
                    state == AudioSessionStateExpired)
                    continue;
                bool system = control2->IsSystemSoundsSession() == S_OK;
                // Windows keeps a system sounds session on every output, but plays them only on
                // the default one: the others would be rows that change nothing heard
                if (system && !device.default_audio)
                    continue;
                DWORD pid = 0;
                if (FAILED(control2->GetProcessId(&pid)))
                    pid = 0;
                std::wstring path;
                // (the music effects' listening. Not the system sounds, which are said to be of the
                // process that made the first of them: Lightswitch's own message boxes make some)
                if (!system && pid == GetCurrentProcessId())
                    continue;
                if (!system && (pid == 0 || !ReadProcess(pid, path)))
                    continue; // its program has quit; Windows drops the session in a while
                std::wstring key = device.id + L"|" + (system ? std::wstring(L"system") : std::to_wstring(pid));

                SessionLink session;
                session.control = control2;
                control2.As(&session.volume);
                control2->QueryInterface(kIMeterInformation, Out(session.meter));

                auto at = index.find(key);
                if (at == index.end()) {
                    App app;
                    app.key = key;
                    app.device_id = device.id;
                    app.pid = system ? 0 : pid;
                    app.system_sounds = system;
                    if (!system)
                        app.exe_path = path;
                    float level = 1.f;
                    BOOL mute = FALSE;
                    if (session.volume && SUCCEEDED(session.volume->GetMasterVolume(&level)))
                        app.volume = Percent(level);
                    if (session.volume && SUCCEEDED(session.volume->GetMute(&mute)))
                        app.muted = mute != FALSE;
                    at = index.emplace(key, apps.size()).first;
                    apps.push_back(std::move(app));
                }
                App& app = apps[at->second];
                if (state == AudioSessionStateActive)
                    app.playing = true;
                float peak = 0.f;
                if (session.meter && SUCCEEDED(session.meter->GetPeakValue(&peak)))
                    app.peak = std::max(app.peak, peak);
                if (app.name.empty() && !system)
                    app.name = SessionName(control2.Get());
                next[key].push_back(std::move(session));
            }
        }
        for (auto& app : apps) {
            if (app.system_sounds)
                app.name = L"System sounds"; // (the page has its own word for it)
            else if (app.name.empty() && !app.exe_path.empty())
                app.name = ProgramName(app.exe_path);
            if (app.name.empty())
                app.name = lang::Fill(T(L"Process %1"), { std::to_wstring(app.pid) }); // lang: a program without a name; %1 is its number
        }
        // By name, not by what plays: an app that starts or stops doesn't move under the mouse
        std::sort(apps.begin(), apps.end(), [](const App& a, const App& b) {
            if (a.system_sounds != b.system_sounds)
                return b.system_sounds;
            if (int c = CompareNames(a.name, b.name))
                return c < 0;
            return a.key < b.key;
        });
        snapshot.apps = std::move(apps);
        app_links = std::move(next);
    }

    /// Volume and mute of every active device again (Windows reported a change)
    void ReadLevels()
    {
        for (auto* list : { &snapshot.outputs, &snapshot.inputs })
            for (auto& device : *list) {
                if (device.state != State::Active)
                    continue;
                auto link = links.find(device.id);
                if (link != links.end())
                    ReadVolume(link->second, device);
            }
    }

    // ---- Watching the devices' volume and mute: every active one's, since a microphone muted
    // or a volume changed elsewhere counts whether or not the device is a default one

    void Unwatch()
    {
        for (auto& [id, volume] : watched)
            if (volume && volume_watcher)
                volume->UnregisterControlChangeNotify(volume_watcher.Get());
        watched.clear();
    }

    /// The interfaces are new after every read, so the watch moves to them each time
    void Watch()
    {
        Unwatch();
        if (!volume_watcher)
            volume_watcher.Attach(new VolumeWatcher(signal));
        for (const auto& [id, link] : links)
            if (link.volume && SUCCEEDED(link.volume->RegisterControlChangeNotify(volume_watcher.Get())))
                watched[id] = link.volume;
    }

    /// Service::Check: one call on a kept interface, so that a dead one is found (through Note)
    /// even while no page reads them
    void Check()
    {
        RetryReread();
        if (!snapshot.available)
            return;
        // A default output read while the service was down has no volume interface (or no watch
        // on it), so no call below can find it dead: that counts as lost too
        IAudioEndpointVolume* volume = nullptr;
        if (const Device* output = Default(Flow::Output, Role::Audio); output && output->state == State::Active) {
            auto watch = watched.find(output->id);
            if (watch == watched.end())
                AskReread();
            else
                volume = watch->second.Get();
        }
        if (!volume)
            for (const auto& device : snapshot.outputs) {
                auto link = links.find(device.id);
                if (device.state == State::Active && link != links.end() && link->second.volume) {
                    volume = link->second.volume.Get();
                    break;
                }
            }
        BOOL mute = FALSE;
        if (volume)
            Note(volume->GetMute(&mute));
    }

    // ---- Lookups

    const Device* Default(Flow flow, Role role) const
    {
        for (const auto& device : flow == Flow::Output ? snapshot.outputs : snapshot.inputs)
            if (role == Role::Audio ? device.default_audio : device.default_comms)
                return &device;
        return nullptr;
    }

    Device* Find(const std::wstring& id)
    {
        for (auto* list : { &snapshot.outputs, &snapshot.inputs })
            for (auto& device : *list)
                if (device.id == id)
                    return &device;
        return nullptr;
    }

    App* FindApp(const std::wstring& key)
    {
        for (auto& app : snapshot.apps)
            if (app.key == key)
                return &app;
        return nullptr;
    }

    /// Where UnsetDefault sends the role (the rules are in Audio.hpp); nullptr when nowhere, or
    /// when the device doesn't have the role
    const Device* UnsetTarget(const std::wstring& id, Role role)
    {
        const Device* device = Find(id);
        if (!device || !(role == Role::Audio ? device->default_audio : device->default_comms))
            return nullptr;
        Flow flow = device->flow;
        auto usable = [&](const std::wstring& other) -> const Device* {
            if (other.empty() || other == id)
                return nullptr;
            const Device* d = Find(other);
            return d && d->flow == flow && d->state == State::Active ? d : nullptr;
        };
        auto ready = [&](const std::wstring& other) -> const Device* {
            const Device* d = usable(other);
            return d && !headset_power.off.count(other) ? d : nullptr;
        };
        if (remember)
            for (const auto& cid : chosen[FlowIndex(flow)][RoleIndex(role)])
                if (const Device* d = ready(cid))
                    return d;
        const Device* other_default = Default(flow, role == Role::Audio ? Role::Communications : Role::Audio);
        const std::wstring other_id = other_default ? other_default->id : std::wstring();
        const std::wstring before = previous[FlowIndex(flow)][RoleIndex(role)];
        const Device* found = role == Role::Communications ? ready(other_id) : ready(before);
        if (!found)
            found = role == Role::Communications ? ready(before) : ready(other_id);
        if (found)
            return found;
        // The first other ready active device, real hardware before a driver without any (Steam's
        // streaming devices, a virtual cable), then any other active device (e.g. a powered-off
        // headset) as a last resort.
        const Device* soft_fallback = nullptr;
        const Device* off_fallback = nullptr;
        for (const auto& d : flow == Flow::Output ? snapshot.outputs : snapshot.inputs) {
            if (!usable(d.id))
                continue;
            if (headset_power.off.count(d.id)) {
                if (!off_fallback)
                    off_fallback = &d;
                continue;
            }
            auto link = links.find(d.id);
            if (link == links.end() || !link->second.software)
                return &d;
            if (!soft_fallback)
                soft_fallback = &d;
        }
        return soft_fallback ? soft_fallback : off_fallback;
    }

    // ---- Writing (each reads everything again after, so Get shows the outcome at once)

    bool SetDefault(const std::wstring& id, Role role)
    {
        const Device* device = Find(id);
        IPolicyConfig* config = Policy();
        if (!device || device->state != State::Active || !config)
            return false;
        int f = FlowIndex(device->flow), r = RoleIndex(role);
        /* Picked as the default while one device had both roles: calls go with it, as when it is
         * picked in Windows' settings. Else a microphone chosen here would stay unused by the programs
         * that talk to people. Two devices that share the roles go on sharing them. */
        const bool calls_too = role == Role::Audio && !current[f][0].empty() && current[f][0] == current[f][1];
        bool ok;
        if (role == Role::Audio) {
            bool console = SUCCEEDED(config->SetDefaultEndpoint(id.c_str(), eConsole));
            bool multimedia = SUCCEEDED(config->SetDefaultEndpoint(id.c_str(), eMultimedia));
            ok = console && multimedia;
        } else {
            ok = SUCCEEDED(config->SetDefaultEndpoint(id.c_str(), eCommunications));
        }
        const bool calls_ok = ok && calls_too && SUCCEEDED(config->SetDefaultEndpoint(id.c_str(), eCommunications));
        hdrlog::Write(ok ? "Audio: default %s%s set (%s)" : "Audio: Windows refused default %s%s (%s)",
                      f == 0 ? "output" : "input", r == 1 ? " for calls" : calls_ok ? ", for calls too," : "", Tag(id).c_str());
        for (int role_set = 0; role_set < 2; ++role_set)
            if (ok && remember && (role_set == r || (role_set == 1 && calls_ok))) {
                Chose(f, role_set, id);
                manual_override[f][role_set] = id;
                restoring[f][role_set].clear();
            }
        Refresh();
        return ok;
    }

    bool SetEnabled(const std::wstring& id, bool enabled)
    {
        const Device* device = Find(id);
        IPolicyConfig* config = Policy();
        if (!device || !config)
            return false;
        // An unplugged device is enabled (nothing is in its jack): it can be disabled
        if ((device->state != State::Disabled) == enabled)
            return true;
        bool ok = SUCCEEDED(config->SetEndpointVisibility(id.c_str(), enabled ? TRUE : FALSE));
        Refresh();
        return ok;
    }

    bool SetEnhancements(const std::wstring& id, bool on)
    {
        const Device* device = Find(id);
        IPolicyConfig* config = Policy();
        if (!device || !device->has_enhancements || !config)
            return false;
        PropValue value;
        value.v.vt = VT_UI4;
        value.v.ulVal = on ? 0 : 1;
        bool ok = SUCCEEDED(config->SetPropertyValue(id.c_str(), TRUE, kDisableSysFx, &value.v));
        // A write can be accepted and still not take: what counts is what reads back
        bool has = false, now = false;
        ok = ok && ReadEnhancements(id, has, now) && now == on;
        Refresh();
        return ok;
    }

    bool SpatialPending() const
    {
        return spatial_change && GetTickCount64() - spatial_started < kSpatialTimeoutMs;
    }

    /// Ends the spatial change when Windows is done with it, or gives it up once it has taken too
    /// long; true when one ended (what took is then read again). One Windows didn't make is kept
    /// for TakeSpatialRefusal.
    bool FinishSpatial()
    {
        if (!spatial_change)
            return false;
        INT32 status = 0;
        bool done = FAILED(spatial_change->get_Status(&status)) || status != 0;
        if (!done && SpatialPending())
            return false;
        // The operation completes even when Windows says no (the format's app isn't licensed,
        // the device can't take it): that answer is in its result. Cancelled, failed or given up
        // counts as refused.
        INT32 result = 5;
        if (status == 1) {
            ComPtr<ISetDefaultSpatialAudioFormatResult> outcome;
            if (!spatial_operation ||
                FAILED(spatial_operation->GetResults(outcome.ReleaseAndGetAddressOf())) || !outcome ||
                FAILED(outcome->get_Status(&result)))
                result = 5;
        }
        if (!done)
            spatial_change->Cancel();
        if (result != 0) {
            refused_device = spatial_device;
            refusal = SpatialRefusal(result);
            if (result == kSpatialAccessDenied && !spatial_format.empty())
                spatial_denied.emplace(spatial_device, spatial_format);
        }
        spatial_change->Close();
        spatial_change.Reset();
        spatial_operation.Reset();
        spatial_device.clear();
        spatial_format.clear();
        return true;
    }

    bool TakeSpatialRefusal(std::wstring& id, std::wstring& reason)
    {
        if (refusal.empty())
            return false;
        id = std::move(refused_device);
        reason = std::move(refusal);
        refused_device.clear();
        refusal.clear();
        return true;
    }

    bool SetSpatial(const std::wstring& id, int option)
    {
        // One that has only just ended isn't read back yet, so `option` was chosen from the
        // setting before it: refused, and read back first
        if (FinishSpatial()) {
            signal->Raise(kDevices);
            return false;
        }
        const Device* device = Find(id);
        if (SpatialPending() || !device || option < 0 || option >= int(device->spatial_options.size()))
            return false;
        const std::wstring& chosen = device->spatial_options[size_t(option)].id;
        HString format(chosen.empty() ? std::wstring(kSpatialOff) : chosen);
        HString path(InterfacePath(id));
        ISpatialAudioDeviceConfigurationStatics* statics = Spatial();
        ComPtr<ISpatialAudioDeviceConfiguration> config;
        ComPtr<ISetSpatialFormatOperation> operation;
        ComPtr<IAsyncInfoAbi> info;
        if (!statics || !format.Get() || !path.Get() ||
            FAILED(statics->GetForDeviceId(path.Get(), config.ReleaseAndGetAddressOf())) || !config ||
            FAILED(config->SetDefaultSpatialAudioFormatAsync(format.Get(), operation.ReleaseAndGetAddressOf())) ||
            !operation || FAILED(operation->QueryInterface(kIAsyncInfo, Out(info))))
            return false;
        // Windows restarts the device's audio engine for the change, which takes a moment: the
        // page isn't held up for it. Windows says when it is done; should that call not come,
        // Update and Poll see the change end, or give it up after five seconds. Either way
        // Update reads back what took.
        ComPtr<SpatialDone> done;
        done.Attach(new SpatialDone(signal));
        operation->put_Completed(done.Get());
        spatial_change = info;
        spatial_operation = operation;
        spatial_device = id;
        spatial_format = chosen;
        spatial_started = GetTickCount64();
        // A refusal not yet shown is about an earlier try: this one replaces it
        refused_device.clear();
        refusal.clear();
        return true;
    }

    // ---- Listening (inputs' levels)

    /// Opens and starts a shared stream recording from the input; false where Windows refused
    /// (the microphone is off in Windows' privacy settings, or an app holds it exclusively)
    bool OpenListener(IMMDevice* endpoint, Listener& listener)
    {
        if (FAILED(Note(endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, Out(listener.client)))))
            return false;
        WAVEFORMATEX* format = nullptr;
        if (FAILED(Note(listener.client->GetMixFormat(&format))) || !format)
            return false;
        // (Windows' volume mixer would list Lightswitch for it, at 1%: there is nothing to turn there)
        HRESULT hr = listener.client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_NOPERSIST | AUDCLNT_SESSIONFLAGS_DISPLAY_HIDE,
                                                 kListenBuffer, 0, format, nullptr);
        CoTaskMemFree(format);
        if (FAILED(Note(hr)) ||
            FAILED(listener.client->GetService(__uuidof(IAudioCaptureClient), Out(listener.capture))) ||
            FAILED(Note(listener.client->Start())))
            return false;
        return true;
    }

    void StopListening()
    {
        for (auto& [id, listener] : listening)
            if (listener.client)
                listener.client->Stop();
        listening.clear();
    }

    /// Records from every active input that isn't on Bluetooth while Listen is on, and from none
    /// otherwise. A stream already open stays open (no gap in the level, and Windows' microphone
    /// indicator doesn't blink); one whose device went is closed.
    void SyncListening()
    {
        if (listeners <= 0 || !snapshot.available) {
            StopListening();
            return;
        }
        for (auto it = listening.begin(); it != listening.end();) {
            const Device* d = Find(it->first);
            if (!d || d->state != State::Active || links.find(it->first) == links.end()) {
                if (it->second.client)
                    it->second.client->Stop();
                it = listening.erase(it);
            } else {
                ++it;
            }
        }
        for (const auto& d : snapshot.inputs) {
            if (d.state != State::Active || d.bluetooth || listening.count(d.id))
                continue;
            auto link = links.find(d.id);
            if (link == links.end() || !link->second.device)
                continue;
            Listener listener;
            if (OpenListener(link->second.device.Get(), listener))
                listening.emplace(d.id, std::move(listener));
        }
    }

    /// Takes what the listeners recorded since the last poll and drops it (their buffers would
    /// otherwise fill). A stream whose device or service went is closed: the read Note asks for
    /// opens a new one.
    void DrainListeners()
    {
        for (auto it = listening.begin(); it != listening.end();) {
            auto& capture = it->second.capture;
            HRESULT hr = S_OK;
            UINT32 packet = 0;
            // (bounded: a 200 ms buffer holds about twenty 10 ms packets)
            for (int i = 0; i < 64 && SUCCEEDED(hr = Note(capture->GetNextPacketSize(&packet))) && packet > 0; i++) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                if (FAILED(hr = Note(capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr))))
                    break;
                capture->ReleaseBuffer(frames);
            }
            if (FAILED(hr)) {
                if (it->second.client)
                    it->second.client->Stop();
                it = listening.erase(it);
            } else {
                ++it;
            }
        }
    }

    // ---- Polling

    /// Level, volume and mute of the active devices; true when any of them changed
    bool PollDevices()
    {
        DrainListeners();
        bool changed = false;
        for (auto* list : { &snapshot.outputs, &snapshot.inputs })
            for (auto& device : *list) {
                if (device.state != State::Active)
                    continue;
                auto link = links.find(device.id);
                if (link == links.end())
                    continue;
                float peak = 0.f;
                if (link->second.meter && SUCCEEDED(Note(link->second.meter->GetPeakValue(&peak))) &&
                    peak != device.peak) {
                    device.peak = peak;
                    changed = true;
                }
                bool had = device.has_volume;
                int volume = device.volume;
                bool muted = device.muted;
                bool nova_lite = device.nova_lite;
                if (ReadVolume(link->second, device) &&
                    (!had || volume != device.volume || muted != device.muted || nova_lite != device.nova_lite))
                    changed = true;
            }
        return changed;
    }

    /// Level, volume and mute of the apps already known, through their kept sessions
    bool PollApps()
    {
        bool changed = false;
        for (auto& app : snapshot.apps) {
            auto link = app_links.find(app.key);
            if (link == app_links.end() || link->second.empty())
                continue;
            float peak = 0.f;
            for (const auto& session : link->second) {
                float level = 0.f;
                if (session.meter && SUCCEEDED(Note(session.meter->GetPeakValue(&level))))
                    peak = std::max(peak, level);
            }
            if (peak != app.peak) {
                app.peak = peak;
                changed = true;
            }
            const auto& first = link->second.front();
            float level = 0.f;
            BOOL mute = FALSE;
            if (first.volume && SUCCEEDED(Note(first.volume->GetMasterVolume(&level))) &&
                Percent(level) != app.volume) {
                app.volume = Percent(level);
                changed = true;
            }
            if (first.volume && SUCCEEDED(Note(first.volume->GetMute(&mute))) && (mute != FALSE) != app.muted) {
                app.muted = mute != FALSE;
                changed = true;
            }
        }
        return changed;
    }

    /// The apps read again from Windows' sessions. `relayout` when the list is no longer the
    /// same apps in the same order (one came or went).
    bool PollAppList(bool& relayout)
    {
        std::vector<App> before = std::move(snapshot.apps);
        ReadApps();
        const auto& after = snapshot.apps;
        relayout = before.size() != after.size();
        for (size_t i = 0; !relayout && i < after.size(); ++i)
            relayout = before[i].key != after[i].key;
        if (relayout)
            return true;
        for (size_t i = 0; i < after.size(); ++i) {
            const App& a = before[i];
            const App& b = after[i];
            if (a.name != b.name || a.volume != b.volume || a.muted != b.muted || a.playing != b.playing ||
                a.peak != b.peak)
                return true;
        }
        return false;
    }
};

// ---------------------------------------------------------------------------------------------

Service::Service(HWND window, UINT message) : impl(std::make_unique<Impl>(window, message))
{
    impl->Refresh();
}

Service::~Service() = default;

const Snapshot& Service::Get() const
{
    return impl->snapshot;
}

unsigned Service::Update()
{
    // Cleared first: a change reported from here on posts a new message
    impl->signal->posted = false;
    unsigned bits = impl->signal->flags.exchange(0);
    if (impl->FinishSpatial())
        bits |= kDevices;
    if (bits & kDevices)
        impl->Refresh();
    else if (bits & (kLevels | kHeadset))
        impl->ReadLevels();
    if (!(bits & kDevices) && (bits & kHeadset))
        impl->HeadsetPowerChanged();
    impl->NoteVolumes();
    return bits;
}

void Service::Refresh()
{
    impl->Refresh();
}

void Service::Check()
{
    impl->Check();
}

void Service::Remember(bool on, bool adopt)
{
    for (int f = 0; f < 2; ++f)
        for (int r = 0; r < 2; ++r)
            impl->chosen[f][r] = choices::Once(settings::GetAudioChoices(f, r)); // (switched off too: the page's order)
    if (!on) {
        impl->SaveVolumes();
        impl->remember = false;
        impl->returning.clear();
        for (auto& f : impl->restoring)
            for (auto& r : f)
                r.clear();
        for (auto& f : impl->manual_override)
            for (auto& r : f)
                r.clear();
        impl->start_pending = impl->start_adopt = false;
        return;
    }
    impl->remember = true;
    impl->volumes = settings::GetAudioVolumes();
    impl->volumes_dirty = false;
    impl->NoteVolumes();
    impl->SaveVolumes();
    impl->ReadHeadsetPower(impl->snapshot);
    // (Windows Audio not up yet, as it can be right after signing in: at the first read that works)
    impl->start_pending = !impl->snapshot.available;
    impl->start_adopt = impl->start_pending && adopt;
    if (!impl->start_pending)
        impl->StartChoices(adopt);
}

bool Service::VolumesWaiting() const
{
    return impl->remember && !impl->returning.empty();
}

void Service::RetryVolumes()
{
    bool unread = false;
    for (const auto& [id, waiting] : impl->returning) {
        auto link = impl->links.find(id);
        unread |= link == impl->links.end() || !link->second.volume;
    }
    if (unread) {
        impl->Refresh();
        return;
    }
    impl->ReadLevels();
    impl->NoteVolumes();
    impl->SaveVolumes();
}

void Service::ReadMutes()
{
    impl->ReadLevels();
}

std::set<std::wstring> Service::TakeLeft()
{
    return std::exchange(impl->left, {});
}

bool Service::RereadWanted() const
{
    return impl->reread_wanted;
}

bool Service::Remembering() const
{
    return impl->remember;
}

std::vector<std::wstring> Service::Choices(Flow flow, Role role) const
{
    return impl->chosen[FlowIndex(flow)][RoleIndex(role)];
}

bool Service::MoveChoice(Flow flow, Role role, const std::wstring& id, int by)
{
    int f = FlowIndex(flow), r = RoleIndex(role);
    if (!impl->remember || !choices::Move(impl->chosen[f][r], id, by))
        return false;
    impl->SaveChoices(f, r);
    // (the order is which device has the role: the first usable one there gets it now)
    impl->ForceOrder(f, r);
    return true;
}

void Service::Arrange(Flow flow, const std::vector<std::wstring>& shown, const std::wstring& moved)
{
    int f = FlowIndex(flow);
    auto* lists = impl->chosen[f];
    const bool agreed = choices::SameOrder(lists[0], lists[1]);
    lists[0] = choices::Arranged(lists[0], shown, moved);
    if (agreed)
        lists[1] = choices::InOrderOf(lists[1], lists[0]);
    const auto& list = f == 0 ? impl->snapshot.outputs : impl->snapshot.inputs;
    for (int r = 0; r < 2; ++r) {
        impl->SaveChoices(f, r);
        // (arranging the page isn't switching the sound: what is in use counts as picked)
        if (impl->remember && Impl::ActiveIn(list, impl->current[f][r]))
            impl->manual_override[f][r] = impl->current[f][r];
    }
    impl->SavePicks();
}

bool Service::ForgetChoice(Flow flow, Role role, const std::wstring& id)
{
    int f = FlowIndex(flow), r = RoleIndex(role);
    if (!impl->remember || !choices::Forget(impl->chosen[f][r], id))
        return false;
    impl->SaveChoices(f, r);
    impl->ForceOrder(f, r);
    return true;
}

std::wstring Service::NameOf(const std::wstring& id) const
{
    if (const Device* device = impl->Find(id))
        return device->full_name.empty() ? device->name : device->full_name;
    ComPtr<IMMDevice> endpoint;
    ComPtr<IPropertyStore> props;
    if (!impl->enumerator || FAILED(impl->enumerator->GetDevice(id.c_str(), endpoint.ReleaseAndGetAddressOf()))
        || FAILED(endpoint->OpenPropertyStore(STGM_READ, props.ReleaseAndGetAddressOf())) || !props)
        return {};
    std::wstring adapter = ReadString(props.Get(), kInterfaceFriendlyName);
    std::wstring full = ReadString(props.Get(), kDeviceFriendlyName);
    DropNumberPrefix(adapter, full);
    return full;
}

void Service::Listen(bool on)
{
    impl->listeners = std::max(0, impl->listeners + (on ? 1 : -1));
    impl->SyncListening();
}

bool Service::Listening(const std::wstring& id) const
{
    return impl->listening.count(id) != 0;
}

bool Service::Poll(bool with_apps, bool& relayout)
{
    relayout = false;
    // A read asked for inside the gap, now due (it runs on the next Update)
    impl->RetryReread();
    if (!impl->snapshot.available)
        return false;
    // A spatial change whose end Windows didn't report: Update reads back what took
    if (impl->FinishSpatial())
        impl->signal->Raise(kDevices);
    bool changed = impl->PollDevices();
    if (with_apps)
        changed = impl->PollAppList(relayout) || changed;
    else
        changed = impl->PollApps() || changed;
    impl->NoteVolumes();
    return changed;
}

const Device* Service::Default(Flow flow, Role role) const
{
    return impl->Default(flow, role);
}

const Device* Service::Find(const std::wstring& id) const
{
    return impl->Find(id);
}

bool Service::SwitchedOff(const std::wstring& id) const
{
    return impl->headset_power.off.count(id) != 0;
}

bool Service::NotSeenOn(const std::wstring& id) const
{
    return impl->headset_power.was_off.count(id) != 0;
}

bool Service::SetDefault(const std::wstring& id, Role role)
{
    return impl->SetDefault(id, role);
}

bool Service::UnsetDefault(const std::wstring& id, Role role)
{
    const Device* target = impl->UnsetTarget(id, role);
    if (!target)
        return false;
    // A copy: SetDefault reads everything again, which replaces the device it points at
    std::wstring target_id = target->id;
    return impl->SetDefault(target_id, role);
}

const Device* Service::UnsetTarget(const std::wstring& id, Role role) const
{
    return impl->UnsetTarget(id, role);
}

bool Service::CanUnset(const std::wstring& id, Role role) const
{
    return impl->UnsetTarget(id, role) != nullptr;
}

bool Service::SetEnabled(const std::wstring& id, bool enabled)
{
    return impl->SetEnabled(id, enabled);
}

std::optional<nova::Headset> Service::NovaHeadset() const
{
    return impl->nova ? impl->nova->CurrentHeadset() : std::nullopt;
}

void Service::SetNovaAnc(const std::string& mode)
{
    if (impl->nova)
        impl->nova->SetAnc(mode);
}

void Service::SetNovaSidetone(int level)
{
    if (impl->nova)
        impl->nova->SetSidetone(level);
}

bool Service::SetVolume(const std::wstring& id, int percent)
{
    percent = std::clamp(percent, 0, 100);
    Device* device = impl->Find(id);
    auto link = impl->links.find(id);
    if (!device || link == impl->links.end())
        return false;
    /* Nova Lite's: sent to it, not to Windows (which would put it back to 100% at once, and
     * which Nova Lite would follow as well) */
    if (device->nova_lite && impl->NovaVolume(id)) {
        impl->nova->Set(percent);
        device->volume = percent;
        impl->returning.erase(id);
        impl->not_set_back.erase(id);
        return true;
    }
    // Read while the service was down: nothing to call, so ask for a read that finds a working one
    if (!link->second.volume) {
        impl->AskReread();
        return false;
    }
    if (FAILED(impl->Note(link->second.volume->SetMasterVolumeLevelScalar(float(percent) / 100.f, &kOwnChange))))
        return false;
    device->has_volume = true;
    device->volume = percent;
    impl->returning.erase(id);
    impl->not_set_back.erase(id); // (from here on its volume is the user's)
    return true;
}

bool Service::SetMute(const std::wstring& id, bool mute)
{
    Device* device = impl->Find(id);
    auto link = impl->links.find(id);
    if (!device || link == impl->links.end())
        return false;
    // As in SetVolume
    if (!link->second.volume) {
        impl->AskReread();
        return false;
    }
    if (FAILED(impl->Note(link->second.volume->SetMute(mute ? TRUE : FALSE, &kOwnChange))))
        return false;
    device->muted = mute;
    return true;
}

bool Service::SetAppVolume(const std::wstring& key, int percent)
{
    percent = std::clamp(percent, 0, 100);
    App* app = impl->FindApp(key);
    auto link = impl->app_links.find(key);
    if (!app || link == impl->app_links.end())
        return false;
    bool ok = false;
    for (const auto& session : link->second)
        if (session.volume &&
            SUCCEEDED(impl->Note(session.volume->SetMasterVolume(float(percent) / 100.f, &kOwnChange))))
            ok = true;
    if (ok)
        app->volume = percent;
    return ok;
}

bool Service::SetAppMute(const std::wstring& key, bool mute)
{
    App* app = impl->FindApp(key);
    auto link = impl->app_links.find(key);
    if (!app || link == impl->app_links.end())
        return false;
    bool ok = false;
    for (const auto& session : link->second)
        if (session.volume && SUCCEEDED(impl->Note(session.volume->SetMute(mute ? TRUE : FALSE, &kOwnChange))))
            ok = true;
    if (ok)
        app->muted = mute;
    return ok;
}

bool Service::AppDevicesSupported() const
{
    static const bool supported = PolicyConfig() != nullptr;
    return supported;
}

bool Service::SetAppDevice(const std::wstring& key, Flow flow, const std::wstring& device_id)
{
    const App* app = impl->FindApp(key);
    auto factory = PolicyConfig();
    if (!app || app->system_sounds || !app->pid || !factory)
        return false;
    EDataFlow f = flow == Flow::Output ? eRender : eCapture;
    // (no device: back to the default)
    HString device(device_id.empty() ? std::wstring() : PolicyDeviceId(device_id, f));
    if (!device_id.empty() && !device.Get())
        return false;
    // (both roles, as Windows' own page sets them)
    bool ok = SUCCEEDED(factory->SetPersistedDefaultAudioEndpoint(app->pid, f, eMultimedia, device.Get()))
        && SUCCEEDED(factory->SetPersistedDefaultAudioEndpoint(app->pid, f, eConsole, device.Get()));
    hdrlog::Write(ok ? "Audio: an app's %s device set%s" : "Audio: Windows refused an app's %s device",
                  flow == Flow::Output ? "output" : "input", device_id.empty() ? " back to the default" : "");
    return ok;
}

std::wstring Service::AppDevice(const std::wstring& key, Flow flow) const
{
    const App* app = impl->FindApp(key);
    auto factory = PolicyConfig();
    if (!app || app->system_sounds || !app->pid || !factory)
        return {};
    HString device;
    if (FAILED(factory->GetPersistedDefaultAudioEndpoint(app->pid, flow == Flow::Output ? eRender : eCapture, eMultimedia,
                                                         device.Put())))
        return {};
    return FromPolicyDeviceId(device.Str());
}

bool Service::SetEnhancements(const std::wstring& id, bool on)
{
    return impl->SetEnhancements(id, on);
}

bool Service::SetSpatial(const std::wstring& id, int option)
{
    return impl->SetSpatial(id, option);
}

bool Service::SpatialPending() const
{
    return impl->SpatialPending();
}

std::wstring Service::SpatialPendingId() const
{
    return impl->SpatialPending() ? impl->spatial_device : std::wstring();
}

bool Service::TakeSpatialRefusal(std::wstring& id, std::wstring& reason)
{
    return impl->TakeSpatialRefusal(id, reason);
}

// ---------------------------------------------------------------------------------------------

HICON AppIcon(const std::wstring& exe_path, int size)
{
    if (exe_path.empty() || size <= 0)
        return nullptr;
    // UI thread only, like the rest of this file. A path without an icon is remembered too, so
    // it isn't searched again.
    static std::map<std::wstring, HICON> icons;
    std::wstring key = std::to_wstring(size) + L"|" + Lower(exe_path);
    auto found = icons.find(key);
    if (found != icons.end())
        return found->second;
    HICON icon = nullptr;
    if (SHDefExtractIconW(exe_path.c_str(), 0, 0, &icon, nullptr, MAKELONG(size, 16)) != S_OK)
        icon = nullptr;
    if (!icon) {
        UINT id = 0;
        UINT count = PrivateExtractIconsW(exe_path.c_str(), 0, size, size, &icon, &id, 1, 0);
        if (count == 0 || count == 0xFFFFFFFF)
            icon = nullptr;
    }
    if (!icon) {
        HICON large = nullptr, small = nullptr;
        if (ExtractIconExW(exe_path.c_str(), 0, &large, &small, 1) > 0) {
            icon = size > 16 && large ? large : small ? small : large;
            if (large && large != icon)
                DestroyIcon(large);
            if (small && small != icon)
                DestroyIcon(small);
        }
    }
    icons[key] = icon;
    return icon;
}

bool OpenProperties(const Device& device)
{
    if (device.id.empty())
        return false;
    if (winbuild::AtLeast(winbuild::Win11_21H2))
        return shell_run::OpenAsUser(L"ms-settings:sound-properties?endpointId=" + EscapeForUri(device.id));
    // Windows 10 has no page per device: the Sound control panel, on the tab for its direction
    wchar_t system[MAX_PATH] = {};
    UINT length = GetSystemDirectoryW(system, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return false;
    return shell_run::OpenAsUser(std::wstring(system) + L"\\control.exe",
                                 device.flow == Flow::Output ? L"mmsys.cpl,,0" : L"mmsys.cpl,,1");
}

bool OpenSoundSettings()
{
    return shell_run::OpenAsUser(L"ms-settings:sound");
}

bool OpenVolumeMixer()
{
    return shell_run::OpenAsUser(L"ms-settings:apps-volume");
}

} // namespace audio
