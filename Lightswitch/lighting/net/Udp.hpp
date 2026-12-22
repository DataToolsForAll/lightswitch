// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Datagrams to and from lights in the home. Nothing here waits longer than it is told to. */
#ifndef LIGHTING_NET_UDP_HPP_
#define LIGHTING_NET_UDP_HPP_

#include "WinSdk.h"

#include <cstdint>
#include <string>
#include <vector>

namespace net {

class Udp
{
public:
    Udp() = default;
    ~Udp() { Close(); }
    Udp(const Udp&) = delete;
    Udp& operator=(const Udp&) = delete;

    /// `port`: the one answers come to, 0 for any. False when it can't be had (another program
    /// has it: ports are never shared, so no answer goes to the wrong one).
    bool Open(uint16_t port = 0, bool loopback = false);
    void Close();
    bool IsOpen() const { return handle != kNone; }
    /// Sends without waiting. False when Windows couldn't even try.
    bool Send(uint32_t ip, uint16_t port, const void* data, size_t size);
    bool Send(uint32_t ip, uint16_t port, const std::vector<uint8_t>& data) { return Send(ip, port, data.data(), data.size()); }
    bool Send(uint32_t ip, uint16_t port, const std::string& text) { return Send(ip, port, text.data(), text.size()); }
    /// To a multicast group, out of each of the PC's network cards that has a private address
    void SendToGroup(uint32_t group, uint16_t port, const std::string& text);
    /// The next datagram (at most 64 KB) and who sent it. False: none came in `ms`, or `stop`.
    bool Receive(std::string& data, uint32_t& from, unsigned ms, HANDLE stop);

private:
    static constexpr uintptr_t kNone = ~uintptr_t(0);
    uintptr_t handle = kNone;
    HANDLE readable = nullptr;
};

/// The PC's own private addresses (one per network card that is up)
std::vector<uint32_t> OwnAddresses();

} // namespace net

#endif // LIGHTING_NET_UDP_HPP_
