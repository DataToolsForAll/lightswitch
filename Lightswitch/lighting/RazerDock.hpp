// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_RAZERDOCK_HPP_
#define LIGHTING_RAZERDOCK_HPP_

#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace razer_direct {

enum class Kind
{
    Keyboard,
    Mouse,
    Mousepad,
    Accessory, ///< docks, speakers, anything else
};

struct DeviceInfo
{
    std::string id;
    std::wstring name;
    std::wstring detail;    ///< how it is driven: "6x22 matrix", "one color"
    uint16_t pid = 0;
    Kind kind = Kind::Accessory;
    unsigned rows = 1, cols = 0;
    bool probed = false;    ///< rows and cols are known (false: not probed yet, it is when switched on)
};

/// Whether a Razer product id is one this module drives (so other drivers leave it alone).
/// Every Razer device speaks the protocol this module probes, so the answer is yes for all.
bool Handles(uint16_t pid);

/// A Razer USB device as Windows lists it, found without sending it anything
struct UsbDevice
{
    std::string key;        ///< USB device instance id, lower case (VID, PID and serial or port)
    uint16_t pid = 0;
    std::wstring name;      ///< product string without "Razer "
    Kind kind = Kind::Accessory;
    unsigned rows = 0, cols = 0; ///< LED layout when known (built-in hint or an earlier probe), else 0
    bool silent = false;    ///< answers nothing and is driven blind (only devices in the hint table)
    bool probe_needed = false; ///< layout unknown until the device is switched on and asked
    /// A device of the hint table whose interfaces Windows lists without the protocol's report
    /// (so far: none seen); listed so the user sees it, but nothing can be sent to it
    bool no_protocol_interface = false;
};

/**
 * Every Razer USB device with an interface large enough for Razer's protocol, and every device
 * of the built-in hint table that is on USB (matched by vendor and product id) whatever its
 * interfaces say. Read-only: the device is opened without read or write access, and only
 * Windows' own information is read (the product name too: what Windows read at plug-in), so
 * nothing goes to the device and one that is busy doesn't hold up the caller. What an
 * interface is, is read once and kept while it stays on USB.
 */
std::vector<UsbDevice> List();

/**
 * Razer devices driven directly over USB HID with Razer's own protocol (the one Synapse and
 * OpenRGB use), for when Synapse doesn't show app lighting.
 *
 * Nothing about a device is assumed in advance: every Razer HID device on the bus is found,
 * the interface and transaction id it answers on are tried out, then the lighting commands
 * it accepts (extended or classic custom frames, else a one-color static effect) and the
 * size of its LED matrix. What was learned is cached per product id in the registry
 * (Software\Lightswitch\Lighting\Razer) so later starts skip the probing; delete a key to probe
 * again. Wireless devices reached through a receiver or dock are found through the
 * receiver's list of paired devices; one whose model is also on USB by its own cable is taken
 * to be that mouse, and is sent nothing through the dock while the cable's is there.
 *
 * Each command takes Razer's device lock (shared with Synapse/OpenRGB). All USB traffic
 * happens on worker threads, one per USB device, so a device that is slow to answer (a
 * sleeping wireless mouse behind its dock) holds up nobody else; only the latest colors are sent.
 */
class Devices
{
public:
    Devices();
    ~Devices();
    Devices(const Devices&) = delete;
    Devices& operator=(const Devices&) = delete;

    std::vector<DeviceInfo> Get() const;
    /**
     * rows * cols colors, 0xRRGGBB, row by row (one-color devices use the first), at full level,
     * and the level they are shown at (0-100, Lightswitch's eye-matched curve; -1: the colors
     * are already at their level). A device with a brightness of its own (the level its
     * brightness keys set) takes the level as that brightness and the colors as they are, so
     * there is one level and not two; any other gets the colors dimmed to the level.
     */
    void SetColors(const std::string& id, const std::vector<uint32_t>& colors, int level = -1);
    /// Levels turned on the devices themselves (their brightness keys) since the last call:
    /// device id (DeviceInfo::id) and the level, 0-100 (0: turned dark, and it stays so).
    /// Lightswitch's level follows them; what Synapse sets is not among them.
    std::vector<std::pair<std::string, int>> TakeLevelChanges();
    /// Called (on a device's thread, no lock held) when there is a level for TakeLevelChanges
    void SetLevelNotify(std::function<void()> notify);
    void SetEnabled(bool enabled);
    /// The USB devices (UsbDevice::key) to open: those the user switched on, and the dock or
    /// receiver of a paired device that is switched on. Nothing is sent to any other Razer
    /// device; a device taken off the list is handed back. `device_ids` (DeviceInfo::id) are
    /// the devices themselves that are switched on: only they are probed (the probe writes
    /// lighting commands), so a dock opened for its mouse, or a mouse found through its dock,
    /// gets no lighting command until it is switched on too.
    void SetAllowed(const std::set<std::string>& usb_keys, const std::set<std::string>& device_ids);
    void Rescan();
    /// Somebody is back (an unlock, a wake, the displays on), or nobody is looking any more (Synapse
    /// puts its own effect on them when the PC is locked): the devices on USB themselves (not
    /// reached through a dock or receiver) get their frame now and every second for the next
    /// three minutes while Synapse sets them up again (every five seconds after a frame that took
    /// a second or more), and the Mouse Dock Pro its brightness again.
    void Reassert(bool back);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace razer_direct

#endif // LIGHTING_RAZERDOCK_HPP_
