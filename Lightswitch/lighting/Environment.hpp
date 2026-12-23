// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* What else on the PC has a say in the lighting: vendor programs that hold devices, Windows'
 * own Dynamic Lighting, and hardware that only OpenRGB reaches. Everything here only looks
 * (process and service names, Windows' device list, the registry, the SMBIOS table): nothing
 * is started, stopped or changed. */
#ifndef LIGHTING_ENVIRONMENT_HPP_
#define LIGHTING_ENVIRONMENT_HPP_

#include <cstdint>
#include <string>
#include <vector>

#include "VendorPrograms.hpp"

namespace environment {

/// A vendor lighting program found running
struct VendorApp
{
    size_t program = 0;             ///< place in vendor_programs::Table()
    std::wstring name;              ///< "Corsair iCUE"
    std::wstring holds;             ///< "Corsair devices, memory and coolers"
    std::wstring advice;            ///< what to do about it (empty for one "Close them" closes)
    std::vector<std::wstring> brands; ///< lower case words in device names it may hold
    bool board_suite = false;       ///< also holds motherboard, memory and header lighting
    bool everything = false;        ///< holds any RGB device it supports (SignalRGB)
    bool closable = false;          ///< "Close them" closes it
    /// Its windows and services that run (a program with no window in the user's session runs
    /// only as background services: there is nothing to quit)
    std::vector<vendor_programs::Found> found;
    bool has_window = false;
    std::vector<std::wstring> names; ///< the windows' file names and the services' names found, each once
    std::wstring found_as;         ///< what it was found by, for the log ("LConnectService (service), ...")
};

/// The vendor lighting programs running now (by exact program file and service names)
std::vector<VendorApp> FindVendorApps();
/// The ones among these processes and services
std::vector<VendorApp> VendorApps(const std::vector<vendor_programs::Process>& processes, const std::vector<std::wstring>& services);

/// The processes that run (file name, id, whether in the signed-in user's session)
std::vector<vendor_programs::Process> RunningProcesses();
/// The short names of the services that run
std::vector<std::wstring> RunningServices();
/// The short names of the Windows services that run
std::vector<std::wstring> RunningServices();

enum class DynamicLighting
{
    Unavailable,    ///< Windows older than 11 22H2
    Off,            ///< "Use Dynamic Lighting on my devices" is off
    On,             ///< on: Windows (or a background app) drives LampArray devices
    Unknown,        ///< never set (Windows' default applies)
};
DynamicLighting GetDynamicLighting();

/// Hardware that OpenRGB may reach and Lightswitch can't drive itself: USB vendor ids of RGB
/// controller makers, and memory whose part number says RGB. Empty when there is none.
/// Never a claim that OpenRGB supports it: "may".
std::wstring OpenRGBHardwareHint();

/// FNV-1a, for showing that two ids are the same without showing the id
std::string ShortHash(const std::string& text);

/// A name a device (or a server) reported, made safe for the log and the UI: control
/// characters become spaces, surrounding spaces go, and it is cut to `max` characters
std::wstring CleanName(std::wstring name, size_t max = 128);
std::string CleanName(std::string name, size_t max = 128);

/// "Razer Basilisk V3 Pro": the maker before a device's name, unless the name begins with it
std::wstring WithMaker(const std::wstring& maker, const std::wstring& name);

} // namespace environment

#endif // LIGHTING_ENVIRONMENT_HPP_
