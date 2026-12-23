// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Client for the OpenRGB SDK protocol, written from OpenRGB's protocol documentation
 * (Documentation/OpenRGBSDK.md, NetworkProtocol.h; https://gitlab.com/CalcProgrammer1/OpenRGB).
 *
 * Checked on 2026-11-26 against the GitHub mirror CalcProgrammer1/OpenRGB: OpenRGBSDK.md at
 * master dc0e9b2 (identical in release_1.0 and release_1.1, protocol 6), and the sources at
 * release_0.9 (protocol 4), release_candidate_1.0rc1 (protocol 5), release_1.0 and master
 * f899bc8 (NetworkProtocol.h, RGBController.cpp Get/SetModeDescription, GetZoneDescriptionData,
 * GetSegmentDescriptionData, NetworkServer.cpp ProcessRequest_RGBController_UpdateSaveMode). */

#include "OpenRGBClient.hpp"

#include "Log.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace orgb {

// Highest protocol version this client implements. OpenRGB 1.0 (protocol 6) takes zone colors
// only from protocol 6 clients: from a protocol 5 client it drops them without a word (only
// single-LED writes get through), so its devices stayed dark.
static constexpr uint32_t client_protocol = 6;

enum : uint32_t
{
    PKT_REQUEST_CONTROLLER_COUNT = 0,
    PKT_REQUEST_CONTROLLER_DATA = 1,
    PKT_ACK = 10, // (protocol 6: after a write was carried out; the write's ID and a status)
    PKT_REQUEST_PROTOCOL_VERSION = 40,
    PKT_SET_CLIENT_NAME = 50,
    PKT_DEVICE_LIST_UPDATED = 100,
    PKT_REQUEST_RESCAN_DEVICES = 140,
    PKT_RESIZEZONE = 1000,
    PKT_UPDATEZONELEDS = 1051,
    PKT_SETCUSTOMMODE = 1100,
    PKT_UPDATEMODE = 1101,
};

static constexpr uintptr_t invalid_sock = ~uintptr_t(0);

/* Whatever answers on the port is untrusted: any local program can listen there before OpenRGB
 * does. These limits are far above what real devices need (a 300-key keyboard's controller data
 * is well under 64 KB) and keep a hostile server from making this program allocate its way out
 * of memory or wait forever. */
static constexpr uint32_t max_packet = 4u << 20;      ///< one packet's body
static constexpr size_t max_fetch = 32u << 20;        ///< all controller data of one device-list fetch
static constexpr uint16_t max_string = 256;           ///< characters kept of any name
static constexpr uint16_t max_modes = 512;            ///< per controller, and per zone
static constexpr uint16_t max_zones = 256;            ///< per controller
/* The whole list: each controller and zone becomes a device or zone with a switch of its own in
 * the tray (and a line in Lighting setup), so the totals are kept to what a real PC has */
static constexpr size_t max_listed_controllers = 128;
static constexpr size_t max_listed_zones = 2048;
static constexpr uint16_t max_segments = 256;         ///< per zone
static constexpr uint16_t max_colors = 1024;          ///< per mode
static constexpr size_t max_led_name = 48;            ///< bytes kept of one LED's name
static constexpr size_t max_led_names = 64u << 10;    ///< ... of all of a controller's
static constexpr uint64_t packet_deadline_ms = 10000; ///< to receive one whole packet
static constexpr int max_drained = 256;               ///< packets read by one Drain

struct Header
{
    char magic[4];
    uint32_t device;
    uint32_t id;
    uint32_t size;
};
static_assert(sizeof(Header) == 16);

static bool InitWinsock()
{
    static bool ok = []() {
        WSADATA wsa;
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    return ok;
}

Client::Client() : sock(invalid_sock) { }

Client::~Client()
{
    Disconnect();
}

bool Client::Connect(const char* host, uint16_t port, int timeout_ms)
{
    Disconnect();
    if (!InitWinsock())
        return false;

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return false;

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, host, &addr.sin_addr);

    // Non-blocking connect with timeout, so a missing server doesn't stall anything
    u_long nonblocking = 1;
    ioctlsocket(s, FIONBIO, &nonblocking);
    connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    fd_set write_set, error_set;
    FD_ZERO(&write_set);
    FD_ZERO(&error_set);
    FD_SET(s, &write_set);
    FD_SET(s, &error_set);
    timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
    if (select(0, nullptr, &write_set, &error_set, &tv) <= 0 || FD_ISSET(s, &error_set)) {
        closesocket(s);
        // The server is gone (restarting, or updated): try protocol 6 again when it comes back
        force_protocol5 = false;
        return false;
    }
    nonblocking = 0;
    ioctlsocket(s, FIONBIO, &nonblocking);
    BOOL nodelay = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
    // If OpenRGB hangs it stops reading; don't let our sends block forever then
    DWORD send_timeout = 2000;
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&send_timeout), sizeof(send_timeout));
    consecutive_timeouts = 0;
    sock = static_cast<uintptr_t>(s);

    const char client_name[] = "Lightswitch";
    SendPacket(0, PKT_SET_CLIENT_NAME, client_name, sizeof(client_name));

    /* Negotiate protocol version. Every OpenRGB from 0.6 on answers; with no answer in time (a
     * busy server, or another program on the port) the connection is dropped and tried afresh,
     * since OpenRGB 1.0 drops the colors of a client taken for protocol 0 without a word. */
    protocol = 0;
    ids.clear();
    backlog.Clear();
    last_id_poll = 0;
    uint32_t version = force_protocol5 ? 5 : client_protocol;
    if (!SendPacket(0, PKT_REQUEST_PROTOCOL_VERSION, &version, sizeof(version))) {
        Disconnect();
        return false;
    }
    std::vector<uint8_t> reply;
    if (ReadPacket(PKT_REQUEST_PROTOCOL_VERSION, reply, 1000) && reply.size() >= 4) {
        uint32_t server_version;
        memcpy(&server_version, reply.data(), 4);
        protocol = server_version < version ? server_version : version;
        hdrlog::Write("OpenRGB: server protocol %u, using %u", server_version, protocol);
        version_unanswered = false;
    } else {
        if (!std::exchange(version_unanswered, true))
            hdrlog::Write("OpenRGB: no protocol version reply within 1 s (connected=%d); tried again on the next connect",
                          IsConnected());
        Disconnect();
        return false;
    }
    if (!IsConnected())
        return false;
    device_list_changed = false;
    return true;
}

void Client::Disconnect()
{
    if (sock != invalid_sock) {
        closesocket(static_cast<SOCKET>(sock));
        sock = invalid_sock;
    }
}

void Client::Close(int timeout_ms)
{
    if (sock == invalid_sock)
        return;
    /* The server applies what it was sent before it reads the end of it. Its replies are read
     * and dropped meanwhile: left unread, they turn the close into a reset, and the server then
     * drops what it hasn't read yet. */
    SOCKET s = static_cast<SOCKET>(sock);
    if (shutdown(s, SD_SEND) == 0) {
        uint64_t deadline = GetTickCount64() + timeout_ms;
        char buf[4096];
        for (uint64_t now = GetTickCount64(); now < deadline; now = GetTickCount64()) {
            DWORD wait = static_cast<DWORD>(deadline - now);
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait), sizeof(wait));
            if (recv(s, buf, sizeof(buf), 0) <= 0)
                break;
        }
    }
    Disconnect();
}

bool Client::SendPacket(uint32_t device, uint32_t id, const void* data, uint32_t size)
{
    if (protocol >= 6)
        Drain(); // acks and signals for the last writes; left to pile up they'd stall the server
    if (!IsConnected())
        return false;
    std::vector<uint8_t> buf(sizeof(Header) + size);
    Header h = { { 'O', 'R', 'G', 'B' }, device, id, size };
    memcpy(buf.data(), &h, sizeof(h));
    if (size)
        memcpy(buf.data() + sizeof(h), data, size);
    size_t sent = 0;
    while (sent < buf.size()) {
        int n = send(static_cast<SOCKET>(sock), reinterpret_cast<const char*>(buf.data() + sent),
                     static_cast<int>(buf.size() - sent), 0);
        if (n <= 0) {
            Disconnect();
            return false;
        }
        sent += n;
    }
    return true;
}

bool Client::ReadExact(void* buf, size_t size, uint64_t deadline, size_t* got)
{
    // SO_RCVTIMEO bounds each recv; the deadline bounds the whole read (a peer that trickles
    // one byte at a time can't hold the thread)
    auto* p = static_cast<char*>(buf);
    if (got)
        *got = 0;
    while (size > 0) {
        if (deadline && GetTickCount64() > deadline) {
            WSASetLastError(WSAECONNABORTED);
            return false;
        }
        int n = recv(static_cast<SOCKET>(sock), p, static_cast<int>(std::min<size_t>(size, 1 << 20)), 0);
        if (n <= 0) {
            if (n == 0)
                WSASetLastError(WSAECONNRESET); // graceful close (recv == 0 leaves thread last error stale)
            return false;
        }
        p += n;
        size -= n;
        if (got)
            *got += n;
    }
    return true;
}

bool Client::ReadPacket(uint32_t expected_id, std::vector<uint8_t>& data, int timeout_ms)
{
    if (!IsConnected())
        return false;
    DWORD tv = static_cast<DWORD>(timeout_ms);
    setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    /* Protocol 6 servers send an ack and a color-change signal for every write: allow plenty,
     * within one deadline for the whole wait (the time asked for plus one packet's) */
    uint64_t overall = GetTickCount64() + static_cast<uint64_t>(timeout_ms) + packet_deadline_ms;
    for (int guard = 0; guard < 4096; guard++) {
        Header h;
        size_t got = 0;
        if (!ReadExact(&h, sizeof(h), overall, &got)) {
            // (only a wait with nothing received is a timeout; half a header leaves the stream unusable)
            int err = WSAGetLastError();
            if (err != WSAETIMEDOUT || got)
                Disconnect();
            else if (expected_id != PKT_DEVICE_LIST_UPDATED)
                consecutive_timeouts++;
            return false;
        }
        if (memcmp(h.magic, "ORGB", 4) != 0 || h.size > max_packet) {
            if (h.size > max_packet)
                hdrlog::Write("OpenRGB: the server sent a packet of %u bytes (more than %u); disconnecting", h.size, max_packet);
            Disconnect();
            return false;
        }
        data.resize(h.size);
        if (h.size && !ReadExact(data.data(), h.size, std::min(overall, GetTickCount64() + packet_deadline_ms))) {
            Disconnect();
            return false;
        }
        if (h.id == PKT_DEVICE_LIST_UPDATED) {
            device_list_changed = true;
            if (expected_id == PKT_DEVICE_LIST_UPDATED)
                return true;
            continue;
        }
        if (h.id == expected_id) {
            consecutive_timeouts = 0;
            return true;
        }
        NoteDone(h.device, h.id, data);
        // Something else (eg profile notifications), ignore
    }
    Disconnect(); // (a server that sends nothing but other packets)
    return false;
}

bool Client::RequestRescan()
{
    return SendPacket(0, PKT_REQUEST_RESCAN_DEVICES, nullptr, 0);
}

void Client::Drain()
{
    std::vector<uint8_t> data;
    // A server that streams packets without pause would keep this loop busy: a bounded number
    // per call (the rest waits for the next one), within one deadline for the whole call
    uint64_t deadline = GetTickCount64() + packet_deadline_ms;
    for (int drained = 0; IsConnected() && drained < max_drained; drained++) {
        u_long available = 0;
        if (ioctlsocket(static_cast<SOCKET>(sock), FIONREAD, &available) != 0) {
            Disconnect();
            return;
        }
        if (available < sizeof(Header))
            return;
        // A whole header is in; its body is right behind it
        DWORD tv = 1000;
        setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
        Header h;
        if (!ReadExact(&h, sizeof(h), deadline) || memcmp(h.magic, "ORGB", 4) != 0 || h.size > max_packet) {
            Disconnect();
            return;
        }
        data.resize(h.size);
        if (h.size && !ReadExact(data.data(), h.size, deadline)) {
            Disconnect();
            return;
        }
        if (h.id == PKT_DEVICE_LIST_UPDATED)
            device_list_changed = true;
        NoteDone(h.device, h.id, data);
    }
}

void Client::NoteDone(uint32_t device, uint32_t id, const std::vector<uint8_t>& data)
{
    if (protocol >= 6) {
        uint32_t what = 0;
        if (id != PKT_ACK || data.size() < sizeof(what))
            return;
        memcpy(&what, data.data(), sizeof(what));
        if (what == PKT_UPDATEZONELEDS)
            backlog.Done(device, GetTickCount64());
    } else if (id == PKT_REQUEST_CONTROLLER_COUNT) {
        backlog.Done(0, GetTickCount64()); // (all controllers in one line there)
    }
}

bool Client::Ready(uint32_t device)
{
    Drain();
    return IsConnected() && backlog.Ready(protocol >= 6 ? Wire(device) : 0, GetTickCount64());
}

void Client::FrameSent()
{
    if (protocol < 6 && SendPacket(0, PKT_REQUEST_CONTROLLER_COUNT, nullptr, 0))
        backlog.Sent(0, GetTickCount64());
}

bool Client::CheckDeviceListChanged()
{
    if (!IsConnected())
        return false;
    Drain();
    // Protocol 6 servers give devices new IDs after a rescan; watch the ID list as well, in
    // case the device-list notice isn't sent the way it used to be
    uint64_t now = GetTickCount64();
    if (protocol >= 6 && IsConnected() && now - last_id_poll >= 5000) {
        last_id_poll = now;
        std::vector<uint32_t> list;
        if (RequestIds(list) && list != ids)
            device_list_changed = true;
    }
    bool changed = device_list_changed;
    device_list_changed = false;
    return changed;
}

bool Client::RequestIds(std::vector<uint32_t>& out)
{
    out.clear();
    if (!SendPacket(0, PKT_REQUEST_CONTROLLER_COUNT, nullptr, 0))
        return false;
    std::vector<uint8_t> data;
    if (!ReadPacket(PKT_REQUEST_CONTROLLER_COUNT, data, 3000) || data.size() < 4)
        return false;
    uint32_t count;
    memcpy(&count, data.data(), 4);
    if (count > 256)
        return false;
    if (protocol >= 6) {
        // count, then one ID per controller
        if (data.size() < 4 + 4 * size_t(count))
            return false;
        out.resize(count);
        if (count)
            memcpy(out.data(), data.data() + 4, 4 * size_t(count));
    } else {
        for (uint32_t i = 0; i < count; i++)
            out.push_back(i);
    }
    return true;
}

namespace {
class Reader
{
    const uint8_t* p;
    const uint8_t* end;

public:
    bool ok = true;
    Reader(const std::vector<uint8_t>& data) : p(data.data()), end(data.data() + data.size()) { }

    template<typename T> T Get()
    {
        T v {};
        if (end - p < static_cast<ptrdiff_t>(sizeof(T))) {
            ok = false;
            p = end;
            return v;
        }
        memcpy(&v, p, sizeof(T));
        p += sizeof(T);
        return v;
    }
    /// A length-prefixed string: at most max_string characters kept (the rest skipped), cut at
    /// the first NUL, control characters made spaces (names go into the log and the UI)
    std::string String()
    {
        uint16_t len = Get<uint16_t>();
        if (end - p < len) {
            ok = false;
            p = end;
            return {};
        }
        size_t keep = std::min<size_t>(len, max_string);
        std::string s(reinterpret_cast<const char*>(p), keep);
        p += len;
        if (auto nul = s.find('\0'); nul != std::string::npos)
            s.resize(nul);
        for (char& c : s)
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F)
                c = ' ';
        /* Made valid UTF-8 (a byte that is not, as some controllers send for a character above
         * U+007F, becomes U+FFFD): names and serials make the keys stored in the registry as
         * UTF-16, and one that changed on the way back would no longer match its device */
        if (int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0); n > 0) {
            std::wstring w(n, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
            if (int m = WideCharToMultiByte(CP_UTF8, 0, w.data(), n, nullptr, 0, nullptr, nullptr); m > 0) {
                s.assign(m, '\0');
                WideCharToMultiByte(CP_UTF8, 0, w.data(), n, s.data(), m, nullptr, nullptr);
            }
        }
        return s;
    }
    void Skip(size_t n)
    {
        if (static_cast<size_t>(end - p) < n) {
            ok = false;
            p = end;
        } else
            p += n;
    }
};

/// A zone's matrix map: height, width, then a LED number for each place. One that doesn't add up is
/// left out; the zone is as good without.
void ReadMatrix(Reader& r, uint16_t length, Zone& z)
{
    if (length < 8 || length % 4 != 0) {
        r.Skip(length);
        return;
    }
    uint32_t height = r.Get<uint32_t>(), width = r.Get<uint32_t>();
    const size_t places = length / 4 - 2;
    if (!r.ok || height == 0 || width == 0 || height > places || width > places || size_t(height) * width != places) {
        r.Skip(length - 8);
        return;
    }
    std::vector<uint32_t> map(places);
    for (uint32_t& v : map)
        v = r.Get<uint32_t>();
    if (!r.ok)
        return;
    z.matrix_width = width;
    z.matrix_height = height;
    z.matrix = std::move(map);
}
} // anonymous namespace

bool Client::ParseController(const std::vector<uint8_t>& data, Controller& c, bool* cap_exceeded) const
{
    if (cap_exceeded)
        *cap_exceeded = false;
    Reader r(data);
    r.Get<uint32_t>(); // data size
    c.type = r.Get<int32_t>();
    c.name = r.String();
    if (protocol >= 1)
        c.vendor = r.String();
    c.description = r.String();
    c.version = r.String();
    c.serial = r.String();
    c.location = r.String();
    // Protocol 6 drops the mode's value
    auto read_mode = [&](Mode& m) {
        m.name = r.String();
        if (protocol < 6)
            m.value = r.Get<int32_t>();
        m.flags = r.Get<uint32_t>();
        m.speed_min = r.Get<uint32_t>();
        m.speed_max = r.Get<uint32_t>();
        if (protocol >= 3) {
            m.brightness_min = r.Get<uint32_t>();
            m.brightness_max = r.Get<uint32_t>();
        }
        m.colors_min = r.Get<uint32_t>();
        m.colors_max = r.Get<uint32_t>();
        m.speed = r.Get<uint32_t>();
        if (protocol >= 3)
            m.brightness = r.Get<uint32_t>();
        m.direction = r.Get<uint32_t>();
        m.color_mode = r.Get<uint32_t>();
        uint16_t num_colors = r.Get<uint16_t>();
        if (num_colors > max_colors) {
            r.ok = false;
            return;
        }
        for (uint16_t k = 0; k < num_colors && r.ok; k++)
            m.colors.push_back(r.Get<uint32_t>());
    };
    uint16_t num_modes = r.Get<uint16_t>();
    if (num_modes > max_modes) {
        if (cap_exceeded)
            *cap_exceeded = true;
        return false;
    }
    c.active_mode = r.Get<int32_t>();
    c.modes.clear();
    for (uint16_t i = 0; i < num_modes && r.ok; i++) {
        Mode m;
        read_mode(m);
        c.modes.push_back(std::move(m));
    }
    uint16_t num_zones = r.Get<uint16_t>();
    if (num_zones > max_zones)
        return false;
    c.zones.clear();
    for (uint16_t i = 0; i < num_zones && r.ok; i++) {
        Zone z;
        z.name = r.String();
        z.type = r.Get<int32_t>();
        z.leds_min = r.Get<uint32_t>();
        z.leds_max = r.Get<uint32_t>();
        z.leds_count = r.Get<uint32_t>();
        // The counts size buffers here: a server that sends nonsense is not believed. (A large
        // panel is one zone of thousands; more than 16 bits can't be sent to a zone at all.)
        if (z.leds_count > 0xFFFF)
            r.ok = false;
        uint16_t matrix_len = r.Get<uint16_t>();
        ReadMatrix(r, matrix_len, z);
        if (protocol >= 4) {
            uint16_t num_segments = r.Get<uint16_t>();
            if (num_segments > max_segments)
                r.ok = false;
            for (uint16_t k = 0; k < num_segments && r.ok; k++) {
                r.String();          // name
                r.Get<int32_t>();    // type
                r.Get<uint32_t>();   // start index
                r.Get<uint32_t>();   // LED count
                if (protocol >= 6) {
                    r.Skip(r.Get<uint16_t>()); // the segment's matrix map
                    r.Get<uint32_t>();         // flags
                }
            }
        }
        if (protocol >= 5)
            z.flags = r.Get<uint32_t>();
        if (protocol >= 6) {
            // OpenRGB 1.0's per-zone modes: the zone's own mode and its mode list, then the zone's
            // display name (usually empty: the "01 00 00" seen on every zone so far)
            z.active_mode = r.Get<int32_t>();
            uint16_t zone_modes = r.Get<uint16_t>();
            if (zone_modes > max_modes)
                r.ok = false;
            for (uint16_t k = 0; k < zone_modes && r.ok; k++) {
                Mode m;
                read_mode(m);
            }
            r.String();
        }
        c.zones.push_back(std::move(z));
    }
    c.num_leds = r.Get<uint16_t>();
    if (protocol >= 6 && r.ok && !c.zones.empty()) {
        // A misread zone shows as LED counts that don't add up (a controller with no zones at
        // all still reports its total LED count in c.num_leds)
        uint64_t sum = 0;
        for (const Zone& z : c.zones)
            sum += z.leds_count;
        if (sum != c.num_leds)
            return false;
    }
    if (!r.ok)
        return false;
    // The names only help the user find an LED: a list that can't be read costs nothing else
    c.led_names.clear();
    if (std::any_of(c.zones.begin(), c.zones.end(), [](const Zone& z) { return z.leds_count > 1; })) {
        for (uint32_t i = 0; i < c.num_leds; i++) {
            std::string name = r.String();
            if (protocol < 6)
                r.Get<uint32_t>(); // the LED's value, the driver's own business
            if (!r.ok || c.led_names.size() + max_led_name + 1 > max_led_names)
                break;
            if (name.size() > max_led_name) {
                size_t keep = max_led_name;
                while (keep > 0 && (static_cast<unsigned char>(name[keep]) & 0xC0) == 0x80)
                    keep--; // (not in the middle of a character)
                name.resize(keep);
            }
            c.led_names += name;
            c.led_names += '\0';
        }
        c.led_names.shrink_to_fit();
    }
    return true;
}

std::vector<std::string> Controller::LedNames(size_t first, size_t count) const
{
    std::vector<std::string> out;
    size_t at = 0;
    for (size_t i = 0; at < led_names.size() && out.size() < count; i++) {
        size_t end = led_names.find('\0', at);
        if (end == std::string::npos)
            break;
        if (i >= first)
            out.push_back(led_names.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

bool Client::GetControllers(std::vector<Controller>& controllers)
{
    controllers.clear();
    std::vector<uint32_t> list;
    if (!RequestIds(list)) {
        hdrlog::Write("OpenRGB: controller count request failed (connected=%d, err=%d)", IsConnected(), WSAGetLastError());
        return false;
    }
    if (list.size() > max_listed_controllers) {
        hdrlog::Write("OpenRGB: the server lists %zu controllers (more than %zu); disconnecting", list.size(), max_listed_controllers);
        Disconnect();
        return false;
    }
    std::vector<uint8_t> data;
    size_t fetched = 0, zones = 0;
    for (uint32_t i = 0; i < list.size(); i++) {
        uint32_t version = protocol;
        if (!SendPacket(list[i], PKT_REQUEST_CONTROLLER_DATA, &version, protocol >= 1 ? 4 : 0))
            return false;
        if (!ReadPacket(PKT_REQUEST_CONTROLLER_DATA, data, 8000)) {
            hdrlog::Write("OpenRGB: controller %u data request failed (connected=%d, err=%d)", i, IsConnected(),
                          WSAGetLastError());
            return false;
        }
        fetched += data.size();
        if (fetched > max_fetch) {
            hdrlog::Write("OpenRGB: the server's device list is larger than %zu MB; disconnecting", max_fetch >> 20);
            Disconnect();
            controllers.clear();
            return false;
        }
        Controller c;
        bool cap_exceeded = false;
        if (!ParseController(data, c, &cap_exceeded)) {
            hdrlog::Write("OpenRGB: could not parse controller %u (%zu bytes, protocol %u)", i, data.size(), protocol);
            if (protocol >= 6 && !cap_exceeded) {
                // Rather a list with no zone colors than none at all: older protocol from now on
                hdrlog::Write("OpenRGB: using protocol 5 from the next connection on");
                force_protocol5 = true;
                Disconnect();
            } else if (protocol < 6 && force_protocol5) {
                // Protocol 5 couldn't parse it either: don't keep protocol 5 latched
                force_protocol5 = false;
            }
            return false;
        }
        zones += std::max<size_t>(c.zones.size(), 1); // (a controller without zones is listed with one)
        if (zones > max_listed_zones) {
            hdrlog::Write("OpenRGB: the server's devices have more than %zu zones; disconnecting", max_listed_zones);
            Disconnect();
            controllers.clear();
            return false;
        }
        for (const Zone& z : c.zones) {
            if (z.active_mode >= 0)
                hdrlog::Write("OpenRGB: %s zone %s has a mode of its own (%d), so it may not show direct colors",
                              c.name.c_str(), z.name.c_str(), z.active_mode);
        }
        controllers.push_back(std::move(c));
    }
    ids = std::move(list);
    backlog.Clear();
    last_id_poll = GetTickCount64();
    device_list_changed = false;
    return true;
}

bool Client::SetCustomMode(uint32_t device)
{
    return SendPacket(Wire(device), PKT_SETCUSTOMMODE, nullptr, 0);
}

bool Client::UpdateMode(uint32_t device, int32_t mode_index, const Mode& mode)
{
    // The mode description as the server sends it in the controller data (see ParseController),
    // after the packet's size and the mode's index
    std::vector<uint8_t> buf(4, 0);
    auto put = [&](const void* p, size_t n) {
        auto* b = static_cast<const uint8_t*>(p);
        buf.insert(buf.end(), b, b + n);
    };
    auto u32 = [&](uint32_t v) { put(&v, 4); };
    put(&mode_index, 4);
    uint16_t name_len = static_cast<uint16_t>(std::min<size_t>(mode.name.size(), 1000) + 1);
    put(&name_len, 2);
    put(mode.name.data(), name_len - 1);
    buf.push_back(0);
    if (protocol < 6)
        put(&mode.value, 4);
    u32(mode.flags);
    u32(mode.speed_min);
    u32(mode.speed_max);
    if (protocol >= 3) {
        u32(mode.brightness_min);
        u32(mode.brightness_max);
    }
    u32(mode.colors_min);
    u32(mode.colors_max);
    u32(mode.speed);
    if (protocol >= 3)
        u32(mode.brightness);
    u32(mode.direction);
    u32(mode.color_mode);
    uint16_t num_colors = static_cast<uint16_t>(std::min<size_t>(mode.colors.size(), 1024));
    put(&num_colors, 2);
    for (uint16_t i = 0; i < num_colors; i++)
        u32(mode.colors[i]);
    uint32_t size = static_cast<uint32_t>(buf.size());
    memcpy(buf.data(), &size, 4);
    return SendPacket(Wire(device), PKT_UPDATEMODE, buf.data(), size);
}

bool Client::UpdateZoneLEDs(uint32_t device, uint32_t zone, const std::vector<uint32_t>& colors)
{
    uint16_t num = static_cast<uint16_t>(colors.size());
    uint32_t size = 4 + 4 + 2 + 4 * num;
    std::vector<uint8_t> buf(size);
    memcpy(buf.data(), &size, 4);
    memcpy(buf.data() + 4, &zone, 4);
    memcpy(buf.data() + 8, &num, 2);
    if (num)
        memcpy(buf.data() + 10, colors.data(), 4 * num);
    if (!SendPacket(Wire(device), PKT_UPDATEZONELEDS, buf.data(), size))
        return false;
    if (protocol >= 6)
        backlog.Sent(Wire(device), GetTickCount64());
    return true;
}

bool Client::ResizeZone(uint32_t device, uint32_t zone, uint32_t new_size)
{
    int32_t payload[2] = { static_cast<int32_t>(zone), static_cast<int32_t>(new_size) };
    return SendPacket(Wire(device), PKT_RESIZEZONE, payload, sizeof(payload));
}

} // namespace orgb
