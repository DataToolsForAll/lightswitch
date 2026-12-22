// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "usb-sim.hpp"

#include "WinSdk.h"

#include <bcrypt.h>
#include <libusb.h>

#include <algorithm>
#include <cstring>

extern "C" {
#include "tinyuz/decompress/tuz_dec.h"
}

struct libusb_context
{
    int unused;
};
struct libusb_device
{
    std::shared_ptr<usbsim::Device> device;
    int address; ///< the connection this is: a device plugged in again is another one
    int references;
};
struct libusb_device_handle
{
    libusb_device* device;
    bool claimed;
};

namespace usbsim {

Bus& TheBus()
{
    static Bus bus;
    return bus;
}

std::shared_ptr<Device> Bus::Add(uint16_t vid, uint16_t pid, int bus, std::vector<uint8_t> ports)
{
    std::lock_guard lock(mutex);
    auto d = std::make_shared<Device>();
    d->vid = vid;
    d->pid = pid;
    d->bus = bus;
    d->ports = std::move(ports);
    d->address = next_address++;
    devices.push_back(d);
    return d;
}

void Bus::Unplug(const std::shared_ptr<Device>& device)
{
    std::lock_guard lock(mutex);
    device->present = false;
    device->claimed = false;
}

void Bus::Plug(const std::shared_ptr<Device>& device)
{
    std::lock_guard lock(mutex);
    device->present = true;
    device->address = next_address++;
}

void Bus::Clear()
{
    std::lock_guard lock(mutex);
    devices.clear();
    listings = 0;
}

Mac Frame::To() const
{
    Mac m;
    memcpy(m.data(), &data[2], 6);
    return m;
}

Mac Frame::Master() const
{
    Mac m;
    memcpy(m.data(), &data[8], 6);
    return m;
}

Radio* Air::Find(const Mac& mac)
{
    for (auto& r : radios)
        if (r.mac == mac)
            return &r;
    return nullptr;
}

//---------------------------------------------------------------------------

static std::vector<uint8_t> Below(std::vector<uint8_t> hub, uint8_t port)
{
    hub.push_back(port);
    return hub;
}

/// An answer handed out piece by piece, as the pipe gives it
static Bytes Take(Bytes& from, int length)
{
    size_t n = std::min<size_t>(from.size(), size_t(length));
    Bytes out(from.begin(), from.begin() + ptrdiff_t(n));
    from.erase(from.begin(), from.begin() + ptrdiff_t(n));
    return out;
}

Receiver::Receiver(Air& a, int bus, std::vector<uint8_t> hub, Mac own, bool first_revision) : address(own), air(a)
{
    tx = TheBus().Add(first_revision ? 0x0416 : 0x1A86, first_revision ? 0x8040 : 0xE304, bus, Below(hub, 1));
    rx = TheBus().Add(first_revision ? 0x0416 : 0x1A86, first_revision ? 0x8041 : 0xE305, bus, Below(hub, 2));
    tx->out = [this](const Bytes& p) { Out(p); };
    tx->in = [this](int length) { return tx->timeout < thinks_ms ? Bytes() : Take(tx_reply, length); };
    rx->out = [this](const Bytes& p) {
        asked.push_back(p);
        // The device list: the receiver's own record, then every device it hears
        rx_reply.assign(4, 0);
        rx_reply[0] = 0x10;
        rx_reply[1] = uint8_t(air.radios.size() + 1);
        Bytes own_record(42, 0);
        memcpy(&own_record[0], address.data(), 6);
        memcpy(&own_record[6], address.data(), 6);
        own_record[18] = 0xFF;
        own_record[41] = 0x1C;
        rx_reply.insert(rx_reply.end(), own_record.begin(), own_record.end());
        for (const auto& r : air.radios) {
            Bytes rec(42, 0);
            memcpy(&rec[0], r.mac.data(), 6);
            memcpy(&rec[6], r.master.data(), 6);
            rec[12] = r.channel;
            rec[13] = r.rx;
            rec[18] = r.type;
            rec[19] = r.fans;
            for (int i = 0; i < 4; i++) {
                rec[size_t(20 + i)] = uint8_t(r.effect >> (24 - 8 * i));
                rec[size_t(24 + i)] = r.fan_types[size_t(i)];
            }
            rec[28] = r.status;
            rec[41] = 0x1C;
            rx_reply.insert(rx_reply.end(), rec.begin(), rec.end());
        }
        rx_reply.resize(size_t(p.size() > 1 ? p[1] : 1) * 512, 0);
    };
    rx->in = [this](int length) { return Take(rx_reply, length); };
}

void Receiver::Unplug()
{
    TheBus().Unplug(tx);
    TheBus().Unplug(rx);
}

void Receiver::Plug()
{
    TheBus().Plug(tx);
    TheBus().Plug(rx);
}

Bytes Receiver::Uploads() const
{
    Bytes all;
    for (const auto& f : sent) {
        if (f.Opcode() != 0x20)
            continue;
        all.push_back(f.channel);
        all.push_back(f.target);
        all.insert(all.end(), f.data.begin(), f.data.end());
    }
    return all;
}

void Receiver::Out(const Bytes& p)
{
    if (p.size() != 64)
        return;
    if (p[0] == 0x11) { // its own address, clock and firmware
        address_asked++;
        tx_reply.clear();
        if (tells_address) {
            tx_reply.assign(64, 0);
            tx_reply[0] = 0x11;
            memcpy(&tx_reply[1], address.data(), 6);
            tx_reply[10] = 0x55; // (a clock that runs)
            tx_reply[12] = 0x16;
        }
        return;
    }
    if (p[0] != 0x10 || p[1] > 3)
        return;
    chunks[p[1]] = p;
    if (p[1] != 3)
        return;
    if (chunks.size() == 4) {
        Frame f;
        f.channel = p[2];
        f.target = p[3];
        for (int i = 0; i < 4; i++)
            memcpy(&f.data[size_t(i) * 60], &chunks[uint8_t(i)][4], 60);
        sent.push_back(f);
        Hear(f);
    }
    chunks.clear();
}

void Receiver::Hear(const Frame& f)
{
    if (f.Opcode() != 0x20)
        return;
    Radio* r = air.Find(f.To());
    if (!r)
        return;
    auto& parts = uploading[r->mac];
    uint8_t index = f.data[18], total = f.data[19];
    if (index == 0)
        parts.clear();
    parts[index] = Bytes(f.data.begin(), f.data.end());
    if (parts.size() != total)
        return;
    const Bytes& head = parts[0];
    uint32_t size = uint32_t(head[20]) << 24 | uint32_t(head[21]) << 16 | uint32_t(head[22]) << 8 | head[23];
    unsigned frames = unsigned(head[25]) << 8 | head[26], leds = head[27];
    Bytes packed;
    for (uint8_t i = 1; i < total; i++)
        packed.insert(packed.end(), parts[i].begin() + 20, parts[i].end());
    packed.resize(size);
    Bytes raw(size_t(frames) * leds * 3);
    tuz_size_t got = tuz_size_t(raw.size());
    bool whole = tuz_decompress_mem(packed.data(), tuz_size_t(packed.size()), raw.data(), &got) == tuz_STREAM_END && got == raw.size();
    uint32_t effect = uint32_t(head[14]) << 24 | uint32_t(head[15]) << 16 | uint32_t(head[16]) << 8 | head[17];
    parts.clear();
    if (!whole || r->deaf || leds != r->leds || f.channel != r->channel || f.Master() != r->master || f.target != r->rx
        || (r->status & 0x40)) {
        r->refused++;
        return;
    }
    r->effect = effect;
    r->uploads++;
    r->shown = std::move(raw);
    r->frames = frames;
}

//---------------------------------------------------------------------------

/// The plain 500 bytes of a screen command (DES-CBC, key and IV "slv3tuzx"); empty when it isn't one
static Bytes Plain(const Bytes& packet)
{
    if (packet.size() < 512 || packet[510] != 0xA1 || packet[511] != 0x1A)
        return {};
    static const uint8_t key_bytes[8] = { 's', 'l', 'v', '3', 't', 'u', 'z', 'x' };
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    Bytes out(504);
    ULONG n = 0;
    uint8_t iv[8];
    memcpy(iv, key_bytes, 8);
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_DES_ALGORITHM, nullptr, 0) == 0
        && BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_CBC, sizeof(BCRYPT_CHAIN_MODE_CBC), 0) == 0
        && BCryptGenerateSymmetricKey(alg, &key, nullptr, 0, (PUCHAR)key_bytes, 8, 0) == 0
        && BCryptDecrypt(key, (PUCHAR)packet.data(), 504, nullptr, iv, 8, out.data(), 504, &n, BCRYPT_BLOCK_PADDING) == 0;
    if (key)
        BCryptDestroyKey(key);
    if (alg)
        BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok || n != 500)
        return {};
    out.resize(n);
    return out;
}

Screen::Screen(int bus, std::vector<uint8_t> hub, uint16_t lcd_pid, bool with_ring)
{
    lcd = TheBus().Add(0x1CBE, lcd_pid, bus, Below(hub, 1));
    lcd->out = [this](const Bytes& p) {
        Bytes plain = Plain(p);
        if (plain.empty())
            return;
        Command c;
        c.code = plain[0];
        memcpy(&c.time, &plain[4], 4);
        c.params.assign(plain.begin() + 8, plain.end());
        c.payload.assign(p.begin() + 512, p.end());
        if (c.code == 0x0E)
            brightness = c.params[0];
        reply.assign(512, 0);
        reply[0] = c.code;
        reply[1] = 0xC8;
        commands.push_back(std::move(c));
    };
    lcd->in = [this](int length) { return Take(reply, length); };
    if (with_ring) {
        ring = TheBus().Add(0x0416, 0x8050, bus, Below(hub, 2));
        ring->out = [this](const Bytes& p) { ring_packets.push_back(p); };
        ring->in = [](int) { return Bytes(); };
    }
}

void Screen::Unplug()
{
    TheBus().Unplug(lcd);
    if (ring)
        TheBus().Unplug(ring);
}

void Screen::Plug()
{
    TheBus().Plug(lcd);
    if (ring)
        TheBus().Plug(ring);
}

} // namespace usbsim

//---------------------------------------------------------------------------
// The libusb functions the driver calls

using usbsim::TheBus;

static void Drop(libusb_device* d)
{
    if (--d->references == 0)
        delete d;
}

static bool Gone(libusb_device_handle* h)
{
    return !h->device->device->present || h->device->device->address != h->device->address;
}

extern "C" {

int LIBUSB_CALL libusb_init(libusb_context** ctx)
{
    *ctx = new libusb_context {};
    return LIBUSB_SUCCESS;
}

void LIBUSB_CALL libusb_exit(libusb_context* ctx)
{
    delete ctx;
}

const char* LIBUSB_CALL libusb_error_name(int code)
{
    switch (code) {
    case LIBUSB_SUCCESS: return "LIBUSB_SUCCESS";
    case LIBUSB_ERROR_ACCESS: return "LIBUSB_ERROR_ACCESS";
    case LIBUSB_ERROR_NO_DEVICE: return "LIBUSB_ERROR_NO_DEVICE";
    case LIBUSB_ERROR_NOT_FOUND: return "LIBUSB_ERROR_NOT_FOUND";
    case LIBUSB_ERROR_BUSY: return "LIBUSB_ERROR_BUSY";
    case LIBUSB_ERROR_TIMEOUT: return "LIBUSB_ERROR_TIMEOUT";
    default: return "LIBUSB_ERROR_OTHER";
    }
}

ssize_t LIBUSB_CALL libusb_get_device_list(libusb_context*, libusb_device*** list)
{
    std::lock_guard lock(TheBus().mutex);
    TheBus().listings++;
    std::vector<libusb_device*> found;
    for (const auto& d : TheBus().devices)
        if (d->present)
            found.push_back(new libusb_device { d, d->address, 1 });
    *list = new libusb_device*[found.size() + 1]();
    std::copy(found.begin(), found.end(), *list);
    return ssize_t(found.size());
}

void LIBUSB_CALL libusb_free_device_list(libusb_device** list, int unref)
{
    std::lock_guard lock(TheBus().mutex);
    for (libusb_device** d = list; unref && *d; d++)
        Drop(*d);
    delete[] list;
}

int LIBUSB_CALL libusb_get_device_descriptor(libusb_device* dev, struct libusb_device_descriptor* desc)
{
    *desc = {};
    desc->idVendor = dev->device->vid;
    desc->idProduct = dev->device->pid;
    return LIBUSB_SUCCESS;
}

int LIBUSB_CALL libusb_open(libusb_device* dev, libusb_device_handle** handle)
{
    std::lock_guard lock(TheBus().mutex);
    *handle = nullptr;
    if (!dev->device->present)
        return LIBUSB_ERROR_NO_DEVICE;
    if (dev->device->held)
        return LIBUSB_ERROR_ACCESS;
    dev->references++;
    dev->device->opened++;
    TheBus().open_handles++;
    *handle = new libusb_device_handle { dev, false };
    return LIBUSB_SUCCESS;
}

void LIBUSB_CALL libusb_close(libusb_device_handle* h)
{
    std::lock_guard lock(TheBus().mutex);
    if (h->claimed && !Gone(h))
        h->device->device->claimed = false;
    TheBus().open_handles--;
    Drop(h->device);
    delete h;
}

int LIBUSB_CALL libusb_claim_interface(libusb_device_handle* h, int)
{
    std::lock_guard lock(TheBus().mutex);
    if (Gone(h))
        return LIBUSB_ERROR_NO_DEVICE;
    if (h->device->device->claimed)
        return LIBUSB_ERROR_BUSY;
    h->claimed = h->device->device->claimed = true;
    return LIBUSB_SUCCESS;
}

int LIBUSB_CALL libusb_release_interface(libusb_device_handle* h, int)
{
    std::lock_guard lock(TheBus().mutex);
    if (h->claimed && !Gone(h))
        h->device->device->claimed = false;
    h->claimed = false;
    return LIBUSB_SUCCESS;
}

int LIBUSB_CALL libusb_set_auto_detach_kernel_driver(libusb_device_handle*, int)
{
    return LIBUSB_ERROR_NOT_SUPPORTED;
}

int LIBUSB_CALL libusb_get_active_config_descriptor(libusb_device*, struct libusb_config_descriptor**)
{
    return LIBUSB_ERROR_NOT_FOUND; // (the driver then takes the pipes for bulk ones, as they are)
}

void LIBUSB_CALL libusb_free_config_descriptor(struct libusb_config_descriptor*) { }

libusb_device* LIBUSB_CALL libusb_get_device(libusb_device_handle* h)
{
    return h->device;
}

int LIBUSB_CALL libusb_get_port_numbers(libusb_device* dev, uint8_t* ports, int size)
{
    int n = std::min(size, int(dev->device->ports.size()));
    std::copy_n(dev->device->ports.begin(), n, ports);
    return n;
}

uint8_t LIBUSB_CALL libusb_get_bus_number(libusb_device* dev)
{
    return uint8_t(dev->device->bus);
}

uint8_t LIBUSB_CALL libusb_get_device_address(libusb_device* dev)
{
    return uint8_t(dev->address);
}

int LIBUSB_CALL libusb_bulk_transfer(libusb_device_handle* h, unsigned char endpoint, unsigned char* data, int length, int* done,
                                     unsigned int timeout)
{
    std::lock_guard lock(TheBus().mutex);
    *done = 0;
    if (Gone(h))
        return LIBUSB_ERROR_NO_DEVICE;
    auto& d = *h->device->device;
    d.timeout = timeout;
    if (!(endpoint & 0x80)) {
        d.out(usbsim::Bytes(data, data + length));
        *done = length;
        return LIBUSB_SUCCESS;
    }
    usbsim::Bytes got = d.in(length);
    if (got.empty())
        return LIBUSB_ERROR_TIMEOUT;
    std::copy(got.begin(), got.end(), data);
    *done = int(got.size());
    return LIBUSB_SUCCESS;
}

int LIBUSB_CALL libusb_interrupt_transfer(libusb_device_handle* h, unsigned char endpoint, unsigned char* data, int length, int* done,
                                          unsigned int timeout)
{
    return libusb_bulk_transfer(h, endpoint, data, length, done, timeout);
}

int LIBUSB_CALL libusb_clear_halt(libusb_device_handle*, unsigned char)
{
    return LIBUSB_SUCCESS;
}

int LIBUSB_CALL libusb_reset_device(libusb_device_handle* h)
{
    std::lock_guard lock(TheBus().mutex);
    return Gone(h) ? LIBUSB_ERROR_NO_DEVICE : LIBUSB_SUCCESS;
}

} // extern "C"
