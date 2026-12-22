// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The keys a bridge or a controller hands out when it is paired, as they are stored: encrypted
 * by Windows for the signed-in account (CryptProtectData). Another account or another PC can't
 * read them, and they are never written anywhere else (not in the log, not in an exported
 * settings file, not in the self-test report). */
#ifndef LIGHTING_NET_SECRET_HPP_
#define LIGHTING_NET_SECRET_HPP_

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace net {

struct Secret
{
    std::string key; ///< Hue's application key, Nanoleaf's token
    std::string pin; ///< Hue: SHA-256 of the bridge's public key (Http.hpp)
};

/// Empty when Windows couldn't
std::vector<uint8_t> Protect(const Secret& secret);
std::optional<Secret> Unprotect(const std::vector<uint8_t>& stored);

} // namespace net

#endif // LIGHTING_NET_SECRET_HPP_
