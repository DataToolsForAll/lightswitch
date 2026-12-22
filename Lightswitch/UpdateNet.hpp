// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// The one place where Lightswitch reaches the internet: a plain HTTPS question to GitHub, made only
// for "Look for a new version", for "Tell me about new versions" while that is switched on, and for
// the download someone asked for. Windows' own HTTP library (WinHTTP) does it, and checks the
// server's certificate. Sent: the address, "Lightswitch" as the program's name, and what form of
// answer is wanted. No cookies, no sign-in, no version number, nothing about this PC.

#ifndef UPDATENET_HPP_
#define UPDATENET_HPP_

#include "UpdateCore.hpp"

#include <atomic>
#include <functional>

namespace update {

/// What a request keeps to. The tests put their own server on 127.0.0.1 in here.
struct Rules
{
    /// Every address, the first one and each one the server sends on to, before it is connected to
    bool (*allowed)(const Url&) = AllowedUrl;
    bool use_proxy = true;            ///< the one Windows is set to
    unsigned step_ms = 20000;         ///< for the connection and for each part of an answer
    unsigned answer_ms = 45000;       ///< for a whole small answer
    unsigned download_ms = 30 * 60000; ///< for a whole package
    int hops = 5;                     ///< how often it may be sent on
};

/// Takes the parts of an answer as they come; false ends the request (a full disk, say)
using Sink = std::function<bool(const uint8_t* data, size_t size)>;

/**
 * Gets `address`. At most `most` bytes are taken, and with `exactly` it must be that many. Nothing of
 * an answer that is not a plain "200 OK" reaches `sink`. Runs on the calling thread, which must not
 * be the window's; `cancel` is looked at between the parts.
 */
Problem Get(const std::string& address, const Rules& rules, unsigned whole_ms, uint64_t most, std::optional<uint64_t> exactly,
            const std::atomic<bool>& cancel, const Sink& sink);

/// The same into memory
Problem GetText(const std::string& address, const Rules& rules, uint64_t most, std::optional<uint64_t> exactly,
                const std::atomic<bool>& cancel, std::string& text);

} // namespace update

#endif // UPDATENET_HPP_
