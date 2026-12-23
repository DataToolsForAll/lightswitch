// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Lian Li devices, driven directly (no L-Connect needed):
 *  - Strimer Wireless cables (and the wireless Universal Screen ring) through the
 *    SL V3 wireless dongle pair (TX 0416:8040, RX 0416:8041).
 *    With several receivers, each drives the devices paired to it and no other's.
 *  - Universal Screen 8.8" (wired): LED ring (0416:8050) and LCD (1CBE:A088), two of them at most.
 *  - Untested, from public documentation: wireless fans, coolers and case lighting paired to a
 *    receiver (their lighting only, never a fan or a pump), and the Vision 9.2" LCD (1CBE:A092).
 *
 * The wireless dongle code is adapted from openrgb-wireless-strimer-plugin by dejaeghered
 * (GPL-2.0-or-later, used here under GPL-3.0-or-later)
 * https://github.com/dejaeghered/openrgb-wireless-strimer-plugin; the Universal Screen
 * protocol is from lian-li-linux by sgtaziz (MIT) https://github.com/sgtaziz/lian-li-linux.
 * See LianLi.cpp and THIRD-PARTY-NOTICES.txt.
 */

#ifndef LIGHTING_LIANLI_HPP_
#define LIGHTING_LIANLI_HPP_

#include <array>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace lianli {

enum class DeviceKind
{
    Strimer,        ///< Wireless Strimer cable
    ScreenRing,     ///< Universal Screen LED ring (wired or wireless)
    Cooling,        ///< Wireless fans, a wireless cooler or a case's lighting
};

struct DeviceInfo
{
    std::string id;         ///< Stable ID (MAC for wireless, "ring" for the wired ring)
    DeviceKind kind = DeviceKind::Strimer;
    std::string model;
    unsigned lanes = 1;     ///< LED rows (Strimer light guide pairs)
    unsigned leds_per_lane = 0;
    bool verified = true;   ///< LED count known to be right
    bool wireless = true;
    bool confirmed = false; ///< Shows what is wanted now: the last upload acknowledged, none newer waiting
    uint8_t device_type = 0;
    bool untested = false;  ///< Built from public documentation; nobody has tried it with Lightswitch
    bool cooler = false;    ///< A liquid cooler: its pump head, and the fans on it
    unsigned fans = 0;      ///< Fans in the group (Cooling)
    bool fans_reversed = false; ///< The fans' colors go in the opposite order (chained from the other end)
    bool follows_board = false; ///< Set to follow the mainboard's lighting: nothing is sent to it
    unsigned LedCount() const { return lanes * leds_per_lane; }
};

/// One animation: frames of R,G,B bytes (LedCount() * 3 each), shown frame_ms apart, looping
struct Content
{
    std::vector<std::vector<uint8_t>> frames;
    unsigned frame_ms = 5000;
    bool operator==(const Content&) const = default;
};

/// Which Lian Li USB devices Windows lists (nothing is opened to find out)
struct Presence
{
    bool dongle = false; ///< the SL V3 wireless dongle pair (Strimer Wireless, wireless fans)
    bool ring = false;   ///< the Universal Screen's wired LED ring
    bool lcd = false;    ///< the Universal Screen's LCD
    /// The screen's ring is on USB and its LCD, which Windows knows, is not: the LCD dropped off
    /// (it goes on showing its last picture) and stays away until its USB cable or its power is
    /// unplugged and plugged in again
    bool lcd_dropped = false;
    bool vision = false;    ///< the LCD of a Vision 9.2" screen
    unsigned receivers = 0; ///< how many wireless receivers there are
    unsigned screens = 0;   ///< how many Universal Screens
};
Presence Detect();

inline constexpr unsigned max_receivers = 4; ///< receivers driven at a time
inline constexpr unsigned screen_count = 2;  ///< Universal Screens driven at a time
inline constexpr unsigned lcd_vision = screen_count; ///< the Vision's place among the LCDs
inline constexpr unsigned lcd_count = screen_count + 1;

/// What is switched on
struct Parts
{
    bool dongle = false;                          ///< the wireless receivers, all of them
    std::array<bool, screen_count> ring {};       ///< each Universal Screen's wired LED ring
    std::array<bool, lcd_count> lcd {};           ///< each Universal Screen's LCD, then the Vision's
    bool operator==(const Parts&) const = default;
};

/// The device instance id of the USB hub inside the Universal Screen (its ring and LCD hang
/// on it), for restarting that hub; empty when no screen is known or its hub is not there.
/// Only reads Windows' device list.
std::wstring ScreenHubInstanceId();

/// The Universal Screen is not on USB (neither its LCD nor its ring), though Windows has seen
/// it on this PC: what Windows shows where it was, in a sentence for the log. Empty when Windows
/// has never seen one. Only reads Windows' device list. `helper_resetting`: the sensor helper is
/// resetting its USB port, which the sentence then says rather than what the user can do.
std::string DescribeMissingScreen(bool helper_resetting = false);

class Manager
{
public:
    /// `enabled` false: no USB device is opened or written to until SetEnabled(true)
    explicit Manager(bool enabled = true);
    ~Manager();
    Manager(const Manager&) = delete;
    Manager& operator=(const Manager&) = delete;

    std::vector<DeviceInfo> GetDevices() const;
    /// In English, as it is compared (Lighting.cpp's LianLiStatusText has each of its texts for the translation)
    std::string GetStatus() const;
    bool HasScreen() const;

    /**
     * Set what a device shows. Wireless devices store the whole loop and play it
     * themselves, so animations cost no CPU or radio time once uploaded.
     * The wired ring is streamed: set a single frame each time it changes.
     */
    void SetContent(const std::string& id, Content content);
    /// Nothing more for this device: it keeps showing what it was last sent
    void ClearContent(const std::string& id);
    /// A wireless device was switched off while the dongle stays on: one black frame if it was
    /// sent anything, then nothing more. (These devices play what they were sent last for good
    /// and have no software of their own to go back to: left alone, the switch would seem to
    /// do nothing.)
    void Darken(const std::string& id);
    /// An LCD's backlight, 0-100 (`lcd`: its place in Parts::lcd)
    void SetScreenBrightness(int percent, unsigned lcd = 0);
    /// The backlight the LCD last took (0-100); -1 while none was taken since it was opened, or
    /// what it shows is in doubt. With several LCDs: 0 only once all of them are at 0
    int ShownScreenBrightness() const;
    /// No more pictures go to the LCD (the session ends with the process: a picture cut off
    /// part way leaves the panel reading every later command out of step). The backlight is
    /// still sent.
    void HoldScreenPictures();
    /// A picture is being written to the LCD now
    bool ScreenPictureInFlight() const;
    /**
     * Picture for the LCDs (the same on each; made to fit one of another width): a baseline JPEG, 480 wide by 1920 tall (the panel's
     * own orientation), at most 512000 bytes. Sent once, and again whenever the panel is
     * reopened. nullptr leaves the panel showing whatever it shows.
     */
    /// `at_once`: the user changed what the screen shows; this picture does not wait for the
    /// slower pace a panel under strain is given
    void SetScreenPicture(std::shared_ptr<const std::vector<uint8_t>> jpeg, bool at_once = false);
    /// Pictures sent to the LCDs so far (for diagnostics)
    unsigned ScreenPicturesSent() const;
    /// Release the devices (eg so L-Connect can be used for pairing)
    void SetEnabled(bool enabled);
    /// Each USB device on its own: one switched off is made dark if Lightswitch had lit it (the
    /// cables and the ring get a black frame, the LCD its backlight off), then closed and not
    /// written to again. Quitting leaves what the devices show.
    void SetEnabled(const Parts& parts);
    /// The same, of a PC with one Universal Screen
    void SetEnabled(bool dongle, bool ring, bool lcd);
    /// What Windows lists now: with more than one receiver or screen, each gets a thread of its own
    /// (told before SetEnabled, so none is taken for the only one)
    void Expect(const Presence& presence);
    /// Close the USB devices and open them again (after the PC resumed, or on Rescan): handles
    /// left from before a suspend or a bus reset answer with errors or not at all
    void Reconnect();
    /// Something on USB came or went: make sure the ring and the LCD still answer, now, instead
    /// of at the next periodic resend (a still picture is otherwise only checked every 30 s)
    void Check();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace lianli

#endif // LIGHTING_LIANLI_HPP_
