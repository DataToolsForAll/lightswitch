// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_OPENRGBCLIENT_HPP_
#define LIGHTING_OPENRGBCLIENT_HPP_

#include "OpenRGBBacklog.hpp"

#include <cstdint>
#include <string>
#include <vector>

/// Minimal client for the OpenRGB SDK network protocol (protocol versions 0-6)
namespace orgb {

enum DeviceType
{
    DEVICE_TYPE_MOTHERBOARD = 0,
    DEVICE_TYPE_DRAM,
    DEVICE_TYPE_GPU,
    DEVICE_TYPE_COOLER,
    DEVICE_TYPE_LEDSTRIP,
    DEVICE_TYPE_KEYBOARD,
    DEVICE_TYPE_MOUSE,
    DEVICE_TYPE_MOUSEMAT,
    DEVICE_TYPE_HEADSET,
    DEVICE_TYPE_HEADSET_STAND,
    DEVICE_TYPE_GAMEPAD,
    DEVICE_TYPE_LIGHT,
    DEVICE_TYPE_SPEAKER,
    DEVICE_TYPE_VIRTUAL,
    DEVICE_TYPE_STORAGE,
    DEVICE_TYPE_CASE,
    DEVICE_TYPE_MICROPHONE,
    DEVICE_TYPE_ACCESSORY,
    DEVICE_TYPE_KEYPAD,
    DEVICE_TYPE_LAPTOP,
    DEVICE_TYPE_MONITOR,
    DEVICE_TYPE_UNKNOWN,
};

enum : uint32_t
{
    MODE_FLAG_HAS_SPEED = 1 << 0,
    MODE_FLAG_HAS_BRIGHTNESS = 1 << 4,
    MODE_FLAG_HAS_PER_LED_COLOR = 1 << 5,
    MODE_FLAG_HAS_MODE_SPECIFIC_COLOR = 1 << 6,
};

/// OpenRGB's mode color modes
enum : uint32_t
{
    MODE_COLORS_NONE = 0,
    MODE_COLORS_PER_LED = 1,
    MODE_COLORS_MODE_SPECIFIC = 2,
    MODE_COLORS_RANDOM = 3,
};

struct Mode
{
    std::string name;
    int32_t value = 0;
    uint32_t flags = 0;
    uint32_t speed_min = 0, speed_max = 0;
    uint32_t brightness_min = 0, brightness_max = 0;
    uint32_t colors_min = 0, colors_max = 0;
    uint32_t speed = 0, brightness = 0, direction = 0, color_mode = 0;
    std::vector<uint32_t> colors;
};

struct Zone
{
    std::string name;
    int32_t type = 0;
    uint32_t leds_min = 0, leds_max = 0, leds_count = 0;
    uint32_t flags = 0;
    /// Protocol 6 (OpenRGB 1.0): the zone's own mode, -1 when it follows the device's
    int32_t active_mode = -1;
    /// Where the LEDs are, for a zone that is a grid (a keyboard's keys): matrix_height rows of
    /// matrix_width LED numbers within the zone, 0xFFFFFFFF where there is none. Empty: no grid.
    uint32_t matrix_width = 0, matrix_height = 0;
    std::vector<uint32_t> matrix;

    bool IsResizable() const { return leds_min != leds_max; }
};

struct Controller
{
    int32_t type = DEVICE_TYPE_UNKNOWN;
    std::string name, vendor, description, version, serial, location;
    int32_t active_mode = 0;
    std::vector<Mode> modes;
    std::vector<Zone> zones;
    uint32_t num_leds = 0;
    /// The LEDs' names ("Key: A"), all zones' in a row, each ended by a NUL; may stop early
    std::string led_names;

    /// The names of `count` LEDs from the controller's LED `first` on; fewer where they stop
    std::vector<std::string> LedNames(size_t first, size_t count) const;
};

/// Pack an RGB color the way OpenRGB expects (0x00BBGGRR)
inline uint32_t MakeColor(uint8_t r, uint8_t g, uint8_t b)
{
    return uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16);
}

class Client
{
public:
    Client();
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    bool Connect(const char* host, uint16_t port, int timeout_ms);
    void Disconnect();
    /// Disconnect once the server has read all that was sent (it closes its end then), or
    /// after `timeout_ms`; for quitting
    void Close(int timeout_ms);
    bool IsConnected() const { return sock != ~uintptr_t(0); }
    /// Connected, but the server stopped answering requests (OpenRGB hung)
    bool IsUnresponsive() const { return IsConnected() && consecutive_timeouts >= 2; }
    /// Clear any fallback to protocol 5 so the next connect tries protocol 6 again
    void ResetProtocol() { force_protocol5 = false; }
    uint32_t ProtocolVersion() const { return protocol; }

    /// Fetch all controllers
    bool GetControllers(std::vector<Controller>& controllers);
    /// Switch a controller to its direct/custom mode
    bool SetCustomMode(uint32_t device);
    /// Switch a controller to one of its own modes, with that mode's settings (speed,
    /// brightness, colors) as given; used for devices without direct control and to put back
    /// the mode a device had before Lightswitch drove it
    bool UpdateMode(uint32_t device, int32_t mode_index, const Mode& mode);
    bool UpdateZoneLEDs(uint32_t device, uint32_t zone, const std::vector<uint32_t>& colors);
    /// Whether the server has nearly carried out the colors sent to this controller so far, so that
    /// new ones show soon (see Backlog)
    bool Ready(uint32_t device);
    /// After the zones of one frame: a server that confirms no single write (before protocol 6) is
    /// asked something, and answers once it has done them
    void FrameSent();
    bool ResizeZone(uint32_t device, uint32_t zone, uint32_t new_size);
    /// Check (without blocking) whether the server announced a changed device list
    bool CheckDeviceListChanged();
    /// Ask the server to look for its devices again (OpenRGB's own "Rescan Devices"); the new
    /// list arrives as device-list-changed notices
    bool RequestRescan();

private:
    uintptr_t sock;
    uint32_t protocol = 0;
    Backlog backlog;
    /// What an ack or another packet says of the colors sent
    void NoteDone(uint32_t device, uint32_t id, const std::vector<uint8_t>& data);
    bool device_list_changed = false;
    int consecutive_timeouts = 0;
    /// Protocol 6 addresses controllers by the ID the server gave them (new ones after every
    /// rescan), not by their place in the list: ids[i] is controller i's ID
    std::vector<uint32_t> ids;
    uint64_t last_id_poll = 0;
    /// A protocol 6 description we couldn't read: use protocol 5 from the next connection on
    bool force_protocol5 = false;
    /// The last connect had no protocol version reply (said once in the log until one comes)
    bool version_unanswered = false;

    bool SendPacket(uint32_t device, uint32_t id, const void* data, uint32_t size);
    /// `deadline`: GetTickCount64() by which the whole read must be done (0: none beyond SO_RCVTIMEO);
    /// `got`: the bytes received, also when the read fails
    bool ReadExact(void* buf, size_t size, uint64_t deadline, size_t* got = nullptr);
    /// Read packets until one with the given ID arrives
    bool ReadPacket(uint32_t expected_id, std::vector<uint8_t>& data, int timeout_ms);
    /// Read (without blocking) whatever the server sent on its own: acks, color-change
    /// signals (protocol 6 sends both after every write), device-list notices
    void Drain();
    /// The server's controller list: IDs (protocol 6) or 0..count-1 (older)
    bool RequestIds(std::vector<uint32_t>& out);
    /// What goes in a packet's device field for controller number `index`
    uint32_t Wire(uint32_t index) const { return protocol >= 6 && index < ids.size() ? ids[index] : index; }
    bool ParseController(const std::vector<uint8_t>& data, Controller& out, bool* cap_exceeded = nullptr) const;
};

} // namespace orgb

#endif // LIGHTING_OPENRGBCLIENT_HPP_
