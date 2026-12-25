// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Availability.hpp"

#include "AppIds.h"
#include "ScreenPortMemory.h"
#include "Settings.hpp"
#include "lighting/Log.hpp"

#include <string>

namespace availability {

namespace {

/// In the key of notes about this PC, which export, import and 0.11.1 leave alone (see Settings.cpp)
const wchar_t kValue[] = L"Seen";
/// ... and beside the features in it: the owner said that the Universal Screen is gone
constexpr DWORD kScreenGone = 0x100;

std::wstring Key(const wchar_t* sub)
{
    return std::wstring(app_ids::settings_key) + L"\\" + sub;
}

/// Whether a key has any value or key in it
bool HasValues(const std::wstring& path)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(settings::UserHive(), path.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
        return false;
    DWORD keys = 0, values = 0;
    bool any = RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, &keys, nullptr, nullptr, &values, nullptr, nullptr, nullptr, nullptr)
            == ERROR_SUCCESS
        && (values > 0 || keys > 0);
    RegCloseKey(key);
    return any;
}

bool HasValue(const wchar_t* path, const wchar_t* name)
{
    DWORD size = 0;
    return RegGetValueW(settings::UserHive(), path, name, RRF_RT_ANY, nullptr, nullptr, &size) == ERROR_SUCCESS && size > 0;
}

} // namespace

Memory::Memory()
{
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(settings::UserHive(), Key(L"Brightness").c_str(), kValue, RRF_RT_REG_DWORD, nullptr, &value, &size)
        == ERROR_SUCCESS) {
        seen = value & kEverything;
        screen_gone = (value & kScreenGone) && !(seen & Screen);
        TellHelper();
        return;
    }
    const std::wstring devices = Key(L"Lighting\\DeviceSwitches");
    seen = Inferred({ .hdr_programs = HasValue(app_ids::settings_key, L"HdrPrograms"),
                      .backlight_in_hdr = settings::GetBacklightInHdr(),
                      .hdr_hotkey = HasValue(app_ids::settings_key, L"HotkeyHdrOnOff"),
                      .device_switches = HasValues(devices),
                      .screen_switch = HasValue(devices.c_str(), L"lianli|screen"),
                      .razer_answers = HasValues(Key(L"Lighting\\Razer")),
                      .linked_displays = settings::GetLinkDisplays() });
}

Memory::~Memory()
{
    if (gone_event)
        CloseHandle(gone_event);
}

void Memory::TellHelper()
{
    if (screen_gone && !gone_event) {
        gone_event = CreateEventW(nullptr, TRUE, FALSE, screenmemory::gone_event);
    } else if (!screen_gone && gone_event) {
        CloseHandle(gone_event);
        gone_event = nullptr;
    }
}

void Memory::Store() const
{
    DWORD value = seen | (screen_gone ? kScreenGone : 0);
    RegSetKeyValueW(settings::UserHive(), Key(L"Brightness").c_str(), kValue, REG_DWORD, &value, sizeof(value));
}

void Memory::Forget(unsigned features)
{
    const unsigned left = Without(features, here, seen);
    if (left == seen)
        return;
    hdrlog::Write("This PC: told that something isn't there any more (0x%X); its controls go until one is found", seen & ~left);
    screen_gone = screen_gone || ((seen & ~left) & Screen);
    seen = left;
    Store();
    TellHelper();
}

bool Memory::Note(Feature feature, bool is_here)
{
    const State before = Of(feature);
    here = is_here ? here | feature : here & ~unsigned(feature);
    if (is_here && !(seen & feature)) {
        seen |= feature;
        if (feature == Screen)
            screen_gone = false;
        Store();
        TellHelper();
        hdrlog::Write("This PC: %s seen for the first time; its controls are shown from now on",
                      feature == Hdr                   ? "an HDR display"
                          : feature == Lights          ? "lighting"
                          : feature == Razer           ? "a Razer device"
                          : feature == SeveralDisplays ? "a second display"
                                                       : "a Universal Screen");
    }
    return Of(feature) != before;
}

} // namespace availability
