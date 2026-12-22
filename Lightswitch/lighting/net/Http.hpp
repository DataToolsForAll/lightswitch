// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* One HTTP request at a time to a light in the home, through Windows' own WinHTTP.
 *
 * Made for answers that can't be trusted and devices that can vanish: the whole request has one
 * deadline (connecting, sending, and reading together), it ends at once when `stop` is
 * signaled, an answer larger than asked for is refused, and nothing is followed: no redirects,
 * no proxy, no cookies, no sign-in, no name lookup (addresses only).
 *
 * A Hue bridge speaks HTTPS with a certificate no authority Windows knows has signed. So the
 * bridge's public key is noted when it is paired (the user has just pressed its button) and
 * from then on only a server with that key gets a request: the check runs after the encrypted
 * connection is made and before the first byte of the request, the key it carries included,
 * leaves the PC. */
#ifndef LIGHTING_NET_HTTP_HPP_
#define LIGHTING_NET_HTTP_HPP_

#include "WinSdk.h"

#include <cstdint>
#include <memory>
#include <string>

namespace net {

/// Loads the parts of Windows this needs (winhttp, dnsapi, crypt32) from System32, once. They
/// are not loaded with the program: only for somebody who uses smart lights.
bool LoadParts();

struct Request
{
    uint32_t ip = 0;
    uint16_t port = 80;
    bool tls = false;
    std::string pin;       ///< with tls: the server's public key as it has to be (see Response::pin); empty: any
    const wchar_t* method = L"GET";
    std::string path = "/";
    std::string body;      ///< JSON
    std::string app_key;   ///< Hue: sent as "hue-application-key"
    size_t most = 64 * 1024; ///< bytes of answer
    unsigned timeout_ms = 3000;
};

struct Response
{
    enum class Problem
    {
        None,
        NoAnswer,   ///< refused, unreachable, or not in time
        Stopped,
        WrongKey,   ///< another server than the one paired
        TooLarge,
    };
    Problem problem = Problem::NoAnswer;
    int status = 0;
    std::string body;
    std::string pin;       ///< with tls: SHA-256 of the server's public key, in hex
    unsigned long error = 0; ///< Windows' error code, for the log
    bool Ok() const { return problem == Problem::None && status >= 200 && status < 300; }
};

/// Keeps the connection open between requests to the same light. For one thread.
class Http
{
public:
    /// `stop`: ends a request that is under way (not owned; may be null)
    explicit Http(HANDLE stop) : stop(stop) {}
    ~Http();
    Http(const Http&) = delete;
    Http& operator=(const Http&) = delete;
    Response Send(const Request& request);
    /// From now on requests aren't ended by `stop` (for giving a light back while quitting)
    void IgnoreStop() { stop = nullptr; }
    void Close();

private:
    HANDLE stop;
    void* session = nullptr;
    void* connection = nullptr;
    uint32_t to_ip = 0;
    uint16_t to_port = 0;
};

} // namespace net

#endif // LIGHTING_NET_HTTP_HPP_
