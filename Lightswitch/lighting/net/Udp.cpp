// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Udp.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include "Protocols.hpp"

#include <iphlpapi.h>

#include <algorithm>

namespace net {

static bool StartWinsock()
{
    static const bool started = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return started;
}

static sockaddr_in To(uint32_t ip, uint16_t port)
{
    sockaddr_in a {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(ip);
    a.sin_port = htons(port);
    return a;
}

bool Udp::Open(uint16_t port, bool loopback)
{
    Close();
    if (!StartWinsock())
        return false;
    SOCKET s = WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, nullptr, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if (s == INVALID_SOCKET)
        return false;
    handle = s;
    BOOL yes = TRUE, no = FALSE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&yes), sizeof(yes));
    // (a light that is gone must not make the next Receive fail)
    DWORD got = 0;
    constexpr DWORD kConnectionReset = _WSAIOW(IOC_VENDOR, 12); // SIO_UDP_CONNRESET (not in every SDK's headers)
    WSAIoctl(s, kConnectionReset, &no, sizeof(no), nullptr, 0, &got, nullptr, nullptr);
    sockaddr_in local = To(loopback ? INADDR_LOOPBACK : INADDR_ANY, port);
    readable = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    // (bound only where answers are read: an unbound socket gets its port with its first datagram)
    if (!readable || (port && bind(s, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0)
        || WSAEventSelect(s, readable, FD_READ) != 0) { // (makes it non-blocking too)
        Close();
        return false;
    }
    return true;
}

void Udp::Close()
{
    if (handle != kNone)
        closesocket(SOCKET(handle));
    if (readable)
        CloseHandle(readable);
    handle = kNone;
    readable = nullptr;
}

bool Udp::Send(uint32_t ip, uint16_t port, const void* data, size_t size)
{
    if (!IsOpen() || size > 65000)
        return false;
    sockaddr_in to = To(ip, port);
    int sent = sendto(SOCKET(handle), static_cast<const char*>(data), int(size), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
    // (a full send buffer drops this frame, as the network might: the next one is on its way)
    return sent == int(size) || WSAGetLastError() == WSAEWOULDBLOCK;
}

void Udp::SendToGroup(uint32_t group, uint16_t port, const std::string& text)
{
    if (!IsOpen())
        return;
    DWORD hops = 1; // (this network only, never past a router)
    setsockopt(SOCKET(handle), IPPROTO_IP, IP_MULTICAST_TTL, reinterpret_cast<const char*>(&hops), sizeof(hops));
    for (uint32_t own : OwnAddresses()) {
        in_addr card {};
        card.s_addr = htonl(own);
        if (setsockopt(SOCKET(handle), IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&card), sizeof(card)) == 0)
            Send(group, port, text);
    }
}

bool Udp::Receive(std::string& data, uint32_t& from, unsigned ms, HANDLE stop)
{
    if (!IsOpen())
        return false;
    uint64_t end = GetTickCount64() + ms;
    data.resize(65536);
    for (;;) {
        sockaddr_in who {};
        int size = sizeof(who);
        int n = recvfrom(SOCKET(handle), data.data(), int(data.size()), 0, reinterpret_cast<sockaddr*>(&who), &size);
        if (n >= 0) {
            data.resize(size_t(n));
            from = ntohl(who.sin_addr.s_addr);
            return true;
        }
        if (WSAGetLastError() != WSAEWOULDBLOCK)
            return false;
        uint64_t now = GetTickCount64();
        if (now >= end)
            return false;
        HANDLE both[] = { readable, stop };
        if (WaitForMultipleObjects(stop ? 2 : 1, both, FALSE, DWORD(end - now)) != WAIT_OBJECT_0)
            return false;
    }
}

std::vector<uint32_t> OwnAddresses()
{
    std::vector<uint32_t> out;
    ULONG size = 32 * 1024;
    std::vector<uint8_t> buffer;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int tries = 0; tries < 4 && result == ERROR_BUFFER_OVERFLOW; tries++) {
        buffer.resize(size);
        result = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
                                      reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (result != ERROR_SUCCESS)
        return out;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); a; a = a->Next) {
        // Cards of a home network only: a tunnel (VPN) leads out of it
        if (a->OperStatus != IfOperStatusUp || (a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_IEEE80211))
            continue;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            uint32_t ip = ntohl(reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr)->sin_addr.s_addr);
            if (PrivateAddress(ip) && std::find(out.begin(), out.end(), ip) == out.end())
                out.push_back(ip);
        }
    }
    return out;
}

} // namespace net
