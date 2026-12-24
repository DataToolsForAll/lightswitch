// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// How it works: QueryDisplayConfig lists the active paths (source -> target, one per display
// being driven). Each question about a display is a DisplayConfigGetDeviceInfo request
// addressed to its target (or, for its GDI name, its source); each change is a
// DisplayConfigSetDeviceInfo request. All request structs start with the same header saying
// what the request is, how big it is and which adapter and target it is for.

#include "DisplayHdr.h"

#include "WinBuild.h"
#include "WinSdk.h"

#include <algorithm>
#include <cmath>
#include <cwchar>

namespace hdrctl {

namespace {

/// A DisplayConfig request: the SDK's struct for it, zeroed, with the header addressed
template<typename Body>
struct Request : Body
{
    Request(DISPLAYCONFIG_DEVICE_INFO_TYPE what, LUID adapter, UINT32 target_or_source)
        : Body()
    {
        this->header.type = what;
        this->header.size = UINT32(sizeof(Body));
        this->header.adapterId = adapter;
        this->header.id = target_or_source;
    }

    bool Ask() { return DisplayConfigGetDeviceInfo(&this->header) == ERROR_SUCCESS; }
    bool Send() { return DisplayConfigSetDeviceInfo(&this->header) == ERROR_SUCCESS; }
};

/// One active path, reduced to what the requests need
struct Route
{
    LUID adapter {};
    UINT32 target = 0;
    UINT32 source = 0;

    OutputRef Ref() const { return { adapter.LowPart, adapter.HighPart, target }; }
};

LUID ToLuid(const OutputRef& ref)
{
    LUID luid {};
    luid.LowPart = ref.adapter_low;
    luid.HighPart = ref.adapter_high;
    return luid;
}

/**
 * The active paths now. QueryDisplayConfig wants arrays sized beforehand; if a display comes
 * or goes between sizing and querying, the query reports the arrays as too small, so it is
 * sized and asked again (a few times, then given up as "no displays").
 */
std::vector<Route> ActiveRoutes(bool* answered = nullptr)
{
    if (answered)
        *answered = false;
    for (int round = 0; round < 4; ++round) {
        UINT32 n_paths = 0, n_modes = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &n_paths, &n_modes) != ERROR_SUCCESS)
            break;
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(n_paths);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(n_modes);
        LONG result = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &n_paths, paths.data(), &n_modes, modes.data(), nullptr);
        if (result == ERROR_INSUFFICIENT_BUFFER)
            continue;
        if (result != ERROR_SUCCESS)
            break;
        std::vector<Route> routes;
        for (UINT32 i = 0; i < n_paths; ++i)
            routes.push_back({ paths[i].targetInfo.adapterId, paths[i].targetInfo.id, paths[i].sourceInfo.id });
        if (answered)
            *answered = true;
        return routes;
    }
    return {};
}

/**
 * Windows 11 24H2 separated HDR from the other "advanced color" modes in DisplayConfig: one
 * request reads which mode a display is in, another switches HDR alone. Before 24H2 there is
 * only "advanced color", on or off.
 */
bool HasHdrRequests()
{
    static const bool yes = winbuild::AtLeast(winbuild::Win11_24H2);
    return yes;
}

State StateFromModeRequest(const Route& route, bool& answered)
{
    Request<DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2> info(DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2, route.adapter,
                                                          route.target);
    answered = info.Ask();
    if (!answered || !info.highDynamicRangeSupported)
        return State::Unavailable;
    bool in_hdr = info.activeColorMode == DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR;
    return in_hdr ? State::On : State::Off;
}

State StateFromAdvancedColour(const Route& route)
{
    Request<DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO> info(DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, route.adapter, route.target);
    if (!info.Ask() || !info.advancedColorSupported)
        return State::Unavailable;
    /* On Windows 11 22H2 and 23H2 an SDR display with Auto Color Management also reports
     * advanced color, but with wide color "enforced". It has no HDR, and turning advanced
     * color off there would turn ACM off, so it counts as having none. */
    if (info.wideColorEnforced)
        return State::Unavailable;
    return info.advancedColorEnabled ? State::On : State::Off;
}

State ReadState(const Route& route)
{
    if (HasHdrRequests()) {
        bool answered = false;
        State state = StateFromModeRequest(route, answered);
        if (answered)
            return state;
        // A driver that doesn't take the new request still takes the old one
    }
    return StateFromAdvancedColour(route);
}

/// Sends the switch; true when Windows took it. `step` gets Windows' answers when it refused.
bool SendSwitch(const Route& route, bool on, SwitchStep& step)
{
    if (HasHdrRequests()) {
        Request<DISPLAYCONFIG_SET_HDR_STATE> hdr(DISPLAYCONFIG_DEVICE_INFO_SET_HDR_STATE, route.adapter, route.target);
        hdr.enableHdr = on ? 1u : 0u;
        step.error = DisplayConfigSetDeviceInfo(&hdr.header);
        if (step.error == ERROR_SUCCESS)
            return true;
    }
    Request<DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE> color(DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE, route.adapter,
                                                           route.target);
    color.enableAdvancedColor = on ? 1u : 0u;
    LONG answer = DisplayConfigSetDeviceInfo(&color.header);
    if (answer == ERROR_SUCCESS) {
        step.error = 0;
        step.colour_error = 0;
        return true;
    }
    if (HasHdrRequests())
        step.colour_error = answer;
    else
        step.error = answer;
    return false;
}

/// One display towards the wanted state. Nothing when it has no HDR or refused the request.
std::optional<State> Drive(const Route& route, bool on, SwitchStep& step)
{
    State before = step.before = step.after = ReadState(route);
    if (before == State::Unavailable)
        return std::nullopt;
    // Every switch blanks the screen for a moment: a display already there is not touched
    if ((before == State::On) == on)
        return before;
    step.sent = true;
    if (!SendSwitch(route, on, step))
        return std::nullopt;
    step.taken = true;
    // Accepted is not the same as done: what counts is what the display reports afterwards
    return step.after = ReadState(route);
}

/**
 * Asks Windows to apply each display's color calibration again, which a change of color
 * mode can leave stale. This is an undocumented export of mscms.dll (its name is Windows' own);
 * open-source media players call it after switching HDR, and this program does the same. When
 * a Windows release drops the export, the step is skipped.
 */
void ReapplyCalibration()
{
    using Fn = BOOL(WINAPI*)(LPCWSTR, uintptr_t, const GUID*, const GUID*);
    static const Fn reapply = [] {
        HMODULE dll = LoadLibraryExW(L"mscms.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        FARPROC export_address = dll ? GetProcAddress(dll, "InternalRefreshCalibration") : nullptr;
        return reinterpret_cast<Fn>(reinterpret_cast<void*>(export_address));
    }();
    if (reapply)
        reapply(nullptr, 0, nullptr, nullptr);
}

bool IsBuiltInTechnology(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY technology)
{
    switch (technology) {
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED:
        return true;
    default:
        return false;
    }
}

/// A graphics adapter Windows enumerates from software (the ROOT or SWD enumerator), not on a bus.
/// Windows' own fallback driver (ROOT\BasicDisplay) is enumerated that way too, but it shows the
/// real screen while the graphics card's driver is missing, failed or being replaced, so it does
/// not count.
bool IsSoftwareAdapter(const std::wstring& adapter_path)
{
    static constexpr wchar_t fallback[] = L"\\\\?\\ROOT#BASICDISPLAY#";
    if (_wcsnicmp(adapter_path.c_str(), fallback, std::size(fallback) - 1) == 0)
        return false;
    for (const wchar_t* prefix : { L"\\\\?\\ROOT#", L"\\\\?\\SWD#" }) {
        size_t length = wcslen(prefix);
        if (adapter_path.size() > length && _wcsnicmp(adapter_path.c_str(), prefix, length) == 0)
            return true;
    }
    return false;
}

/// A name for a display whose EDID has none: its number in Windows ("Display 2", from
/// \\.\DISPLAY2) tells two of them apart; a laptop has only one built-in panel
std::wstring FallbackName(bool internal, const std::wstring& gdi_name)
{
    if (internal)
        return L"Built-in display";
    size_t digits_from = gdi_name.find_last_not_of(L"0123456789") + 1;
    if (digits_from == 0 || digits_from >= gdi_name.size())
        return L"Display";
    return L"Display " + gdi_name.substr(digits_from);
}

/*
 * The SDR white level is written with a request type that the SDK does not define; it is the
 * one Windows' own Settings slider sends, as worked out by people studying that slider. Its
 * level is in units of 1/1000 of 80 nits (1000 = 80 nits), the same scale the documented read
 * request (DISPLAYCONFIG_SDR_WHITE_LEVEL) reports.
 */
constexpr auto kWriteSdrWhite = DISPLAYCONFIG_DEVICE_INFO_TYPE(0xFFFFFFEE);

struct SdrWhiteBody
{
    DISPLAYCONFIG_DEVICE_INFO_HEADER header {};
    ULONG level = 0;
    BYTE commit = 0; ///< 1: the final value (not one step of a slider drag)
};

} // namespace

State SystemState()
{
    State greatest = State::Unavailable;
    for (const Route& route : ActiveRoutes())
        greatest = std::max(greatest, ReadState(route));
    return greatest;
}

std::optional<State> SwitchAll(bool on, std::vector<SwitchStep>* steps)
{
    // The names first, only when they are wanted: they take a few more requests per display
    std::vector<Screen> named = steps ? ListScreens() : std::vector<Screen>();
    std::optional<State> greatest;
    for (const Route& route : ActiveRoutes()) {
        SwitchStep step;
        if (std::optional<State> now = Drive(route, on, step))
            greatest = std::max(greatest.value_or(State::Unavailable), *now);
        if (steps) {
            auto screen = std::find_if(named.begin(), named.end(), [&](const Screen& s) { return s.id == route.Ref(); });
            step.name = screen != named.end() ? screen->name : L"Display";
            step.id = route.Ref();
            steps->push_back(std::move(step));
        }
    }
    if (greatest)
        ReapplyCalibration();
    return greatest;
}

bool IsVirtualOutput(const OutputRef& output, std::uint32_t technology)
{
    if (technology == std::uint32_t(DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_VIRTUAL))
        return true;
    Request<DISPLAYCONFIG_ADAPTER_NAME> adapter(DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME, ToLuid(output), output.target_id);
    return adapter.Ask()
        && IsSoftwareAdapter(std::wstring(adapter.adapterDevicePath, wcsnlen(adapter.adapterDevicePath, std::size(adapter.adapterDevicePath))));
}

std::vector<Screen> ListScreens(bool* complete)
{
    std::vector<Screen> screens;
    bool all_named = false;
    std::vector<Route> routes = ActiveRoutes(&all_named);
    for (const Route& route : routes) {
        Request<DISPLAYCONFIG_TARGET_DEVICE_NAME> target(DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, route.adapter, route.target);
        if (!target.Ask()) {
            all_named = false;
            continue;
        }
        Screen screen;
        screen.id = route.Ref();
        screen.state = ReadState(route);
        screen.monitor_device_path = target.monitorDevicePath;
        screen.output_technology = UINT32(target.outputTechnology);
        Request<DISPLAYCONFIG_ADAPTER_NAME> adapter(DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME, route.adapter, route.target);
        if (adapter.Ask())
            screen.adapter_device_path.assign(adapter.adapterDevicePath,
                                              wcsnlen(adapter.adapterDevicePath, std::size(adapter.adapterDevicePath)));

        /* Virtual: a display whose driver reports it as an indirect virtual display, the kind
         * Windows itself documents as having no physical screen behind it (a remote session's
         * display), or one on a graphics adapter that Windows enumerates from software instead
         * of finding it on a bus (its device path starts with ROOT# or SWD#; Windows' own
         * fallback driver, ROOT#BasicDisplay, is the exception and stays real). Such an adapter
         * has no connector a screen could be plugged into: these are the virtual display
         * drivers that game streaming and remote desktop programs install, which report HDMI
         * or DisplayPort for their displays. A screen on a USB display adapter, a dock or a
         * wireless link is found on its bus and stays real. The one known cost: a tablet used
         * as an extra screen through such a driver counts as virtual too, which matters only
         * when it is the only display that is on. When the adapter's name cannot be read, this
         * rule does not make a display virtual. Wrongly real keeps the lights on; wrongly
         * virtual could put them out in front of someone. */
        screen.virtual_display = target.outputTechnology == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_VIRTUAL
            || IsSoftwareAdapter(screen.adapter_device_path);

        // A panel reached through a dock or a wireless link reports that link as its
        // technology; the "base" technology is the panel's own
        screen.internal = IsBuiltInTechnology(target.outputTechnology);
        if (!screen.internal) {
            Request<DISPLAYCONFIG_TARGET_BASE_TYPE> base(DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_BASE_TYPE, route.adapter, route.target);
            screen.internal = base.Ask() && IsBuiltInTechnology(base.baseOutputTechnology);
        }

        Request<DISPLAYCONFIG_SOURCE_DEVICE_NAME> source(DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, route.adapter, route.source);
        if (source.Ask())
            screen.gdi_device_name = source.viewGdiDeviceName;

        const wchar_t* edid_name = target.monitorFriendlyDeviceName;
        size_t edid_length = wcsnlen(edid_name, std::size(target.monitorFriendlyDeviceName));
        if (target.flags.friendlyNameFromEdid && edid_length > 0) {
            // The EDID is the monitor's word: shown on one line, so control characters become
            // spaces, and the spaces around it (an EDID often pads its name, or ends it with a
            // line end) go, so that nothing placed after the name stands apart from it
            screen.name.assign(edid_name, edid_length);
            std::replace_if(screen.name.begin(), screen.name.end(), [](wchar_t c) { return c < L' ' || c == 0x7F; }, L' ');
            size_t first = screen.name.find_first_not_of(L' ');
            screen.name = first == std::wstring::npos ? std::wstring()
                                                      : screen.name.substr(first, screen.name.find_last_not_of(L' ') - first + 1);
        }
        if (screen.name.empty())
            screen.name = FallbackName(screen.internal, screen.gdi_device_name);
        screens.push_back(std::move(screen));
    }
    if (complete)
        *complete = all_named;
    return screens;
}

std::optional<float> ReadSdrWhite(const OutputRef& output)
{
    Request<DISPLAYCONFIG_SDR_WHITE_LEVEL> white(DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, ToLuid(output), output.target_id);
    if (!white.Ask())
        return std::nullopt;
    return float(white.SDRWhiteLevel) * 80.f / 1000.f;
}

bool WriteSdrWhite(const OutputRef& output, float nits)
{
    Request<SdrWhiteBody> white(kWriteSdrWhite, ToLuid(output), output.target_id);
    float clamped = std::clamp(nits, kSdrWhiteMinNits, kSdrWhiteMaxNits);
    white.level = ULONG(std::lround(clamped * 1000.f / 80.f));
    white.commit = 1;
    return white.Send();
}

} // namespace hdrctl
