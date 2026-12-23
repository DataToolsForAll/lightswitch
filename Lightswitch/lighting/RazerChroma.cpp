// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "RazerChroma.hpp"
#include "KnownPaths.hpp"

#include "WinSdk.h"
#include "Log.hpp"

#include <chrono>
#include <cstring>
#include <future>
#include <thread>
#include <vector>

/* Chroma SDK types, from Razer's public headers (RzChromaSDKTypes.h, MIT licensed).
 * Only what's needed for custom effects is declared here. */
namespace chroma {
typedef LONG RZRESULT;
typedef GUID RZEFFECTID;
typedef void* PRZPARAM;
typedef DWORD RZCOLOR;

struct APPINFOTYPE
{
    wchar_t Title[256];
    wchar_t Description[1024];
    struct
    {
        wchar_t Name[256];
        wchar_t Contact[256];
    } Author;
    DWORD SupportedDevice;
    DWORD Category;
};

// Device kinds' custom effect types and grid sizes
namespace Keyboard {
constexpr int CHROMA_CUSTOM = 2;
constexpr int ROWS = 6, COLS = 22;
} // namespace Keyboard
namespace Mouse {
constexpr int CHROMA_CUSTOM2 = 8;
constexpr int ROWS = 9, COLS = 7;
} // namespace Mouse
namespace Headset {
constexpr int CHROMA_CUSTOM = 4;
constexpr int LEDS = 5;
} // namespace Headset
namespace Mousepad {
constexpr int CHROMA_CUSTOM2 = 6; // v2: 20 LEDs
constexpr int LEDS = 20;
} // namespace Mousepad
namespace Keypad {
constexpr int CHROMA_CUSTOM = 2;
constexpr int ROWS = 4, COLS = 5;
} // namespace Keypad
namespace ChromaLink {
constexpr int CHROMA_CUSTOM = 1;
constexpr int LEDS = 5;
} // namespace ChromaLink

// Effect creation functions all share this shape
using PFN_CreateEffect = RZRESULT(__cdecl*)(int effect, PRZPARAM param, RZEFFECTID* effect_id);
using PFN_InitSDK = RZRESULT(__cdecl*)(APPINFOTYPE* info);
using PFN_Init = RZRESULT(__cdecl*)();
using PFN_UnInit = RZRESULT(__cdecl*)();
using PFN_EffectId = RZRESULT(__cdecl*)(RZEFFECTID effect_id);
} // namespace chroma

struct RazerChroma::Api
{
    chroma::PFN_InitSDK InitSDK = nullptr;
    chroma::PFN_Init Init = nullptr;
    chroma::PFN_UnInit UnInit = nullptr;
    chroma::PFN_CreateEffect CreateKeyboardEffect = nullptr;
    chroma::PFN_CreateEffect CreateMouseEffect = nullptr;
    chroma::PFN_CreateEffect CreateHeadsetEffect = nullptr;
    chroma::PFN_CreateEffect CreateMousepadEffect = nullptr;
    chroma::PFN_CreateEffect CreateKeypadEffect = nullptr;
    chroma::PFN_CreateEffect CreateChromaLinkEffect = nullptr;
    chroma::PFN_EffectId SetEffect = nullptr;
    chroma::PFN_EffectId DeleteEffect = nullptr;
    // Effects currently shown, per category (deleted once replaced)
    chroma::RZEFFECTID current[6] = {};
    bool has_current[6] = {};
};

template<typename T> static T GetProc(HMODULE module, const char* name)
{
    return reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(module, name)));
}

RazerChroma::RazerChroma() : api(new Api) { }

RazerChroma::~RazerChroma()
{
    Shutdown();
    /* The SDK DLL stays loaded: unloading it (and sometimes UnInit itself) hangs when Synapse's
     * Chroma service is in a bad state, and this only runs when Lightswitch quits anyway */
    if (shutdown_hung)
        return;
    delete api;
}

bool RazerChroma::Init()
{
    if (shutdown_hung)
        return false;
    if (initialized)
        return true;
    // Don't hammer a missing/unwilling SDK
    unsigned long long now = GetTickCount64();
    if (last_init_attempt && now - last_init_attempt < 10000)
        return false;
    last_init_attempt = now;

    if (!library) {
        HMODULE module = LoadLibraryExW(L"RzChromaSDK64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module)
            module = LoadLibraryExW((paths::ProgramFiles() + L"\\Razer Chroma SDK\\bin\\RzChromaSDK64.dll").c_str(), nullptr,
                                    LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) {
            status = { TLater(L"Chroma SDK not installed. Install or update Razer Synapse.") };
            hdrlog::Write("Razer: RzChromaSDK64.dll not found (error %lu)", GetLastError());
            return false;
        }
        library = module;
        api->InitSDK = GetProc<chroma::PFN_InitSDK>(module, "InitSDK");
        api->Init = GetProc<chroma::PFN_Init>(module, "Init");
        api->UnInit = GetProc<chroma::PFN_UnInit>(module, "UnInit");
        api->CreateKeyboardEffect = GetProc<chroma::PFN_CreateEffect>(module, "CreateKeyboardEffect");
        api->CreateMouseEffect = GetProc<chroma::PFN_CreateEffect>(module, "CreateMouseEffect");
        api->CreateHeadsetEffect = GetProc<chroma::PFN_CreateEffect>(module, "CreateHeadsetEffect");
        api->CreateMousepadEffect = GetProc<chroma::PFN_CreateEffect>(module, "CreateMousepadEffect");
        api->CreateKeypadEffect = GetProc<chroma::PFN_CreateEffect>(module, "CreateKeypadEffect");
        api->CreateChromaLinkEffect = GetProc<chroma::PFN_CreateEffect>(module, "CreateChromaLinkEffect");
        api->SetEffect = GetProc<chroma::PFN_EffectId>(module, "SetEffect");
        api->DeleteEffect = GetProc<chroma::PFN_EffectId>(module, "DeleteEffect");
        wchar_t dll_path[MAX_PATH] = {};
        GetModuleFileNameW(module, dll_path, MAX_PATH);
        DWORD dummy = 0, ver_size = GetFileVersionInfoSizeW(dll_path, &dummy);
        std::vector<BYTE> ver(ver_size);
        VS_FIXEDFILEINFO* ffi = nullptr;
        UINT ffi_len = 0;
        if (ver_size && GetFileVersionInfoW(dll_path, 0, ver_size, ver.data())
            && VerQueryValueW(ver.data(), L"\\", reinterpret_cast<void**>(&ffi), &ffi_len) && ffi)
            hdrlog::Write("Razer: %ls version %u.%u.%u.%u", dll_path, HIWORD(ffi->dwFileVersionMS),
                          LOWORD(ffi->dwFileVersionMS), HIWORD(ffi->dwFileVersionLS), LOWORD(ffi->dwFileVersionLS));
        else
            hdrlog::Write("Razer: loaded %ls", dll_path);
    }

    chroma::RZRESULT result = -1;
    if (api->InitSDK) {
        chroma::APPINFOTYPE info = {};
        wcscpy(info.Title, L"Lightswitch");
        wcscpy(info.Description, L"HDR, brightness and lighting control");
        wcscpy(info.Author.Name, L"Lightswitch");
        wcscpy(info.Author.Contact, L"Lightswitch");
        info.SupportedDevice = 0x01 | 0x02 | 0x04 | 0x08 | 0x10 | 0x20;
        info.Category = 1; // Application
        result = api->InitSDK(&info);
    } else if (api->Init) {
        result = api->Init();
    }
    if (result != 0) {
        status = { TLater(L"Chroma SDK failed to start (error %1). Is Synapse running?"), static_cast<long>(result) };
        hdrlog::Write("Razer: InitSDK failed: %ld", static_cast<long>(result));
        return false;
    }
    hdrlog::Write("Razer: Chroma SDK session started");
    // The session is set up asynchronously; effects sent right away can get lost
    Sleep(300);
    initialized = true;
    last_init_attempt = 0; // (it is willing: a session closed and wanted again opens at once)
    status = { TLater(L"Connected") };
    return true;
}

void RazerChroma::Shutdown()
{
    if (shutdown_hung || (!initialized && !api->UnInit))
        return;
    // Done on a helper thread with a time limit: the SDK's UnInit can block for good
    Api* a = api;
    bool was_initialized = initialized;
    auto done = std::async(std::launch::async, [a, was_initialized] {
        for (int c = 0; c < 6; c++) {
            if (a->has_current[c] && a->DeleteEffect)
                a->DeleteEffect(a->current[c]);
            a->has_current[c] = false;
        }
        if (was_initialized && a->UnInit)
            a->UnInit();
    });
    if (done.wait_for(std::chrono::seconds(3)) != std::future_status::ready) {
        hdrlog::Write("Razer: the Chroma SDK didn't finish shutting down in 3 s; leaving it");
        shutdown_hung = true;
        // The future's destructor would wait: keep it alive on a thread that nobody joins
        std::thread([f = std::move(done)]() mutable { f.wait(); }).detach();
    }
    initialized = false;
}

static chroma::RZCOLOR ToRz(uint32_t rgb)
{
    // COLORREF order: 0x00BBGGRR
    return ((rgb >> 16) & 0xFF) | (rgb & 0xFF00) | ((rgb & 0xFF) << 16);
}

const wchar_t* RazerChroma::CategoryName(int category)
{
    switch (category) {
    case Keyboard:
        return L"Keyboards";
    case Mouse:
        return L"Mice";
    case Mousepad:
        return L"Mouse mats";
    case Headset:
        return L"Headsets";
    case Keypad:
        return L"Keypads";
    case ChromaLink:
        return L"Chroma Link (speakers, docks, accessories)";
    }
    return L"";
}

unsigned RazerChroma::CategoryLeds(int category)
{
    switch (category) {
    case Keyboard:
        return chroma::Keyboard::ROWS * chroma::Keyboard::COLS;
    case Mouse:
        return chroma::Mouse::ROWS * chroma::Mouse::COLS;
    case Mousepad:
        return chroma::Mousepad::LEDS;
    case Headset:
        return chroma::Headset::LEDS;
    case Keypad:
        return chroma::Keypad::ROWS * chroma::Keypad::COLS;
    case ChromaLink:
        return chroma::ChromaLink::LEDS;
    }
    return 0;
}

bool RazerChroma::Apply(const std::function<uint32_t(float x)>& color_at)
{
    return Apply([&](int, float x) { return color_at(x); });
}

bool RazerChroma::Apply(const std::function<uint32_t(int category, float x)>& cat_color_at, unsigned categories)
{
    if (!Init())
        return false;

    bool any_ok = false;
    long results[6] = { -1, -1, -1, -1, -1, -1 };
    int category = 0;
    unsigned send = categories & AllCategories;
    auto color_at = [&](float x) { return cat_color_at(category, x); };
    /* Create the effect with an ID and activate it with SetEffect: some Synapse versions
     * ignore effects created without an ID ("apply immediately") although they report success */
    chroma::RZEFFECTID new_id {};
    bool use_ids = api->SetEffect && api->DeleteEffect;
    auto id_ptr = [&]() { return use_ids ? &new_id : nullptr; };
    auto check = [&](chroma::RZRESULT r) {
        if (r == 0 && use_ids) {
            r = api->SetEffect(new_id);
            if (api->has_current[category])
                api->DeleteEffect(api->current[category]);
            api->current[category] = new_id;
            api->has_current[category] = true;
        }
        // RZRESULT_DEVICE_NOT_CONNECTED etc. are fine: that device type isn't present
        if (r == 0)
            any_ok = true;
        results[category] = r;
    };

    /* Only the categories asked for; when none of them accepts the effect (a device Synapse lists
     * under another category, or none), every category, as before categories could be chosen */
    for (;;) {
        category = Keyboard;
        if (api->CreateKeyboardEffect && (send & (1u << Keyboard))) {
            static chroma::RZCOLOR grid[chroma::Keyboard::ROWS][chroma::Keyboard::COLS];
            for (int c = 0; c < chroma::Keyboard::COLS; c++) {
                auto col = ToRz(color_at(c / float(chroma::Keyboard::COLS - 1)));
                for (int r = 0; r < chroma::Keyboard::ROWS; r++)
                    grid[r][c] = col;
            }
            check(api->CreateKeyboardEffect(chroma::Keyboard::CHROMA_CUSTOM, grid, id_ptr()));
        }
        category = Mouse;
        if (api->CreateMouseEffect && (send & (1u << Mouse))) {
            static chroma::RZCOLOR grid[chroma::Mouse::ROWS][chroma::Mouse::COLS];
            for (int r = 0; r < chroma::Mouse::ROWS; r++) {
                auto col = ToRz(color_at(r / float(chroma::Mouse::ROWS - 1)));
                for (int c = 0; c < chroma::Mouse::COLS; c++)
                    grid[r][c] = col;
            }
            check(api->CreateMouseEffect(chroma::Mouse::CHROMA_CUSTOM2, grid, id_ptr()));
        }
        category = Mousepad;
        if (api->CreateMousepadEffect && (send & (1u << Mousepad))) {
            static chroma::RZCOLOR leds[chroma::Mousepad::LEDS];
            for (int i = 0; i < chroma::Mousepad::LEDS; i++)
                leds[i] = ToRz(color_at(i / float(chroma::Mousepad::LEDS - 1)));
            check(api->CreateMousepadEffect(chroma::Mousepad::CHROMA_CUSTOM2, leds, id_ptr()));
        }
        category = Headset;
        if (api->CreateHeadsetEffect && (send & (1u << Headset))) {
            static chroma::RZCOLOR leds[chroma::Headset::LEDS];
            for (int i = 0; i < chroma::Headset::LEDS; i++)
                leds[i] = ToRz(color_at(i / float(chroma::Headset::LEDS - 1)));
            check(api->CreateHeadsetEffect(chroma::Headset::CHROMA_CUSTOM, leds, id_ptr()));
        }
        category = Keypad;
        if (api->CreateKeypadEffect && (send & (1u << Keypad))) {
            static chroma::RZCOLOR grid[chroma::Keypad::ROWS][chroma::Keypad::COLS];
            for (int c = 0; c < chroma::Keypad::COLS; c++) {
                auto col = ToRz(color_at(c / float(chroma::Keypad::COLS - 1)));
                for (int r = 0; r < chroma::Keypad::ROWS; r++)
                    grid[r][c] = col;
            }
            check(api->CreateKeypadEffect(chroma::Keypad::CHROMA_CUSTOM, grid, id_ptr()));
        }
        category = ChromaLink;
        if (api->CreateChromaLinkEffect && (send & (1u << ChromaLink))) {
            // Chroma Link covers speakers (Leviathan), docks and other accessories
            static chroma::RZCOLOR leds[chroma::ChromaLink::LEDS];
            for (int i = 0; i < chroma::ChromaLink::LEDS; i++)
                leds[i] = ToRz(color_at(i / float(chroma::ChromaLink::LEDS - 1)));
            check(api->CreateChromaLinkEffect(chroma::ChromaLink::CHROMA_CUSTOM, leds, id_ptr()));
        }
        if (any_ok || send == AllCategories)
            break;
        send = AllCategories;
        for (long& r : results)
            r = -1;
    }
    // An effect left on a category not sent to: deleted, so Synapse shows its own lighting there again
    if (any_ok && use_ids)
        for (int c = 0; c < CategoryCount; c++)
            if (!(send & (1u << c)) && api->has_current[c]) {
                api->DeleteEffect(api->current[c]);
                api->has_current[c] = false;
            }

    // Log per-device-type results whenever they change
    if (memcmp(results, last_results, sizeof(results)) != 0) {
        memcpy(last_results, results, sizeof(results));
        hdrlog::Write("Razer: results keyboard=%ld mouse=%ld mousepad=%ld headset=%ld keypad=%ld chromalink=%ld",
                      results[0], results[1], results[2], results[3], results[4], results[5]);
    }

    if (!any_ok) {
        // Lost the session (Synapse restarted?), re-init next time
        Shutdown();
        last_init_attempt = GetTickCount64();
        status = { TLater(L"No Razer devices accepted the effect") };
    }
    return any_ok;
}

bool RazerChroma::DeviceLockBusy()
{
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, L"Global\\RazerLinkReadWriteGuardMutex");
    if (!m)
        return false;
    DWORD r = WaitForSingleObject(m, 200);
    if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED)
        ReleaseMutex(m);
    CloseHandle(m);
    return r == WAIT_TIMEOUT;
}

bool RazerChroma::ApplySolid(uint32_t rgb)
{
    return Apply([rgb](float) { return rgb; });
}
