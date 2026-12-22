// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* A USB bus in memory, for testing the Lian Li driver (Lightswitch/lighting/LianLi.cpp) as it is
 * shipped: this file has the libusb functions the driver calls, so the test program is linked
 * without libusb and can't reach a real device. On the bus: SL V3 receivers (a TX and an RX part
 * each on a hub of its own) with wireless devices in the air, and Lian Li screens (LCD and ring).
 * What each is sent is kept for the test to look at.
 *
 * The simulated devices do what the real ones are documented to do (see LianLi.cpp for the
 * sources); every address and number here is made up. */
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace usbsim {

using Mac = std::array<uint8_t, 6>;
using Bytes = std::vector<uint8_t>;

/// One device on the bus: which it is, where it is, and what its two pipes do
struct Device
{
    uint16_t vid = 0, pid = 0;
    int bus = 1;
    std::vector<uint8_t> ports;
    int address = 1;
    bool present = true;
    bool held = false; ///< another program has it open
    bool claimed = false;
    int opened = 0;
    unsigned timeout = 0; ///< of the transfer that runs now
    std::function<void(const Bytes&)> out;
    std::function<Bytes(int length)> in; ///< an empty answer is a time-out
};

/// Everything on the bus. One lock for all of it: the driver's threads and the test share it.
struct Bus
{
    std::recursive_mutex mutex;
    std::vector<std::shared_ptr<Device>> devices;
    int next_address = 1;
    int open_handles = 0;
    unsigned listings = 0;

    std::shared_ptr<Device> Add(uint16_t vid, uint16_t pid, int bus, std::vector<uint8_t> ports);
    /// Pulled out: every open handle to it answers with errors, and it is no longer listed
    void Unplug(const std::shared_ptr<Device>& device);
    /// Plugged in again: listed again, under a new address
    void Plug(const std::shared_ptr<Device>& device);
    void Clear();
};
Bus& TheBus();

/// A wireless device in the air
struct Radio
{
    Mac mac {}, master {};
    uint8_t channel = 8, rx = 1, type = 0, fans = 0;
    std::array<uint8_t, 4> fan_types {};
    uint8_t status = 0;     ///< 0x40: follows the mainboard's lighting
    unsigned leds = 0;      ///< how many it really has: an upload for another number is ignored
    bool deaf = false;      ///< takes no upload
    uint32_t effect = 0;    ///< the upload it plays
    unsigned uploads = 0;   ///< taken
    unsigned refused = 0;   ///< addressed to it and not taken
    Bytes shown;            ///< the frames of the last one taken, as sent
    unsigned frames = 0;
};

/// What one frame on the air was
struct Frame
{
    uint8_t channel = 0, target = 0;
    std::array<uint8_t, 240> data {};
    uint8_t Opcode() const { return data[1]; }
    Mac To() const;
    Mac Master() const;
};

struct Air
{
    std::vector<Radio> radios;
    Radio* Find(const Mac& mac);
};

/// An SL V3 receiver: its TX and RX parts on one hub
struct Receiver
{
    Receiver(Air& air, int bus, std::vector<uint8_t> hub, Mac address, bool first_revision = true);
    std::shared_ptr<Device> tx, rx;
    Mac address;
    bool tells_address = true;      ///< answers when asked for its own address
    unsigned thinks_ms = 0;         ///< and how long it takes to
    std::vector<Frame> sent;        ///< every whole frame it put on the air
    std::vector<Bytes> asked;       ///< the commands its RX part got
    unsigned address_asked = 0;
    void Unplug();
    void Plug();
    /// The upload frames, one after another, as they went over USB (channel and target of each first)
    Bytes Uploads() const;

private:
    Air& air;
    Bytes tx_reply, rx_reply;
    std::map<uint8_t, Bytes> chunks;
    std::map<Mac, std::map<uint8_t, Bytes>> uploading;
    void Out(const Bytes& packet);
    void Hear(const Frame& frame);
};

/// A Lian Li screen: its LCD and, on the 8.8 inch one, its LED ring, on one hub
struct Screen
{
    Screen(int bus, std::vector<uint8_t> hub, uint16_t lcd_pid = 0xA088, bool with_ring = true);
    std::shared_ptr<Device> lcd, ring;
    struct Command
    {
        uint8_t code = 0;
        uint32_t time = 0;
        Bytes params;  ///< the 492 bytes after the time
        Bytes payload; ///< what follows the 512 bytes of the command (a picture)
    };
    std::vector<Command> commands;
    std::vector<Bytes> ring_packets;
    int brightness = -1; ///< the last value it was given
    void Unplug();
    void Plug();

private:
    Bytes reply;
};

} // namespace usbsim
