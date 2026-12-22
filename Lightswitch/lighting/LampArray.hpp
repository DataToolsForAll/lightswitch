// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_LAMPARRAY_HPP_
#define LIGHTING_LAMPARRAY_HPP_

#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace lamparray {

/// HID LampArrayKind
enum class Kind : unsigned
{
    Unknown = 0,
    Keyboard = 1,
    Mouse = 2,
    GameController = 3,
    Peripheral = 4,
    Scene = 5,
    Notification = 6,
    Chassis = 7,
    Wearable = 8,
    Furniture = 9,
    Art = 10,
};

/// Where a device's lamps are, as it says itself; by lamp id
struct Layout
{
    std::vector<uint32_t> x, y;     ///< micrometers
    std::vector<uint32_t> binding;  ///< the key a lamp belongs to (keyboard page usage), 0: none said
    std::vector<uint16_t> order;    ///< the lamp ids left to right: the order of a frame's colors
};

struct DeviceInfo
{
    std::string id;
    std::wstring name; ///< product string, eg "Razer Pro Type Ergo"
    uint16_t vid = 0, pid = 0;
    Kind kind = Kind::Unknown;
    unsigned lamps = 0; ///< colors per frame, ordered left to right across the device
    bool allowed = false; ///< switched on by the user (only these are ever written to)
    /// Read once the device is switched on; until then a frame's colors go by lamp id
    std::shared_ptr<const Layout> layout;
    bool claimed = false; ///< another driver has this controller (SetClaimed): never written to
};

const wchar_t* KindName(Kind kind);

/**
 * Lighting devices that speak HID LampArray (usage page 0x59), the vendor-neutral protocol
 * behind Windows 11's Dynamic Lighting: newer Razer, Logitech, HyperX, SteelSeries, ASUS and
 * MSI devices expose it next to their own protocols. Each lamp's position comes from the
 * device, so a frame is one color per lamp from left to right. Driven over feature reports
 * on a worker thread; only the latest colors are sent, at the device's own update rate.
 * Devices that Lightswitch already drives with a vendor protocol (razer_direct) are left alone.
 */
class Devices
{
public:
    Devices();
    ~Devices();
    Devices(const Devices&) = delete;
    Devices& operator=(const Devices&) = delete;

    /// Every LampArray device found (listed with reads only: Windows' information and the
    /// device's attribute report); `allowed` says which ones are driven
    std::vector<DeviceInfo> Get() const;
    /// One 0xRRGGBB per lamp, left to right
    void SetColors(const std::string& id, const std::vector<uint32_t>& colors);
    /// Drive the devices; Razer's only when `razer` is set as well (Synapse has to be kept out
    /// of the way for those, which the lighting engine does through the Chroma SDK session)
    void SetEnabled(bool enabled, bool razer);
    /// The devices (DeviceInfo::id) the user switched on; any other is never written to, and
    /// one taken off the list goes back to its own effects
    void SetAllowed(const std::set<std::string>& ids);
    /// USB ids (vendor << 16 | product) of controllers another driver reaches (OpenRGB's, say):
    /// a LampArray device with one of them is the same controller's other interface, so it is
    /// never written to, and is handed back at once if it was being driven
    void SetClaimed(const std::set<uint32_t>& usb_ids);
    /// How many times a device was handed back to its own effects so far (a controller that
    /// another driver also reaches needs that driver's colors sent again afterwards)
    unsigned HandBacks() const;
    void Rescan();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace lamparray

#endif // LIGHTING_LAMPARRAY_HPP_
