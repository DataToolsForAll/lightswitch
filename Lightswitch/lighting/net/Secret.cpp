// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Secret.hpp"

#include "Http.hpp"
#include "Json.hpp"

#include <wincrypt.h>

namespace net {

// Mixed in, so that another program's CryptUnprotectData on the bare value gives nothing
static const BYTE purpose[] = "Lightswitch smart light key";
static DATA_BLOB Purpose() { return { sizeof(purpose), const_cast<BYTE*>(purpose) }; }

std::vector<uint8_t> Protect(const Secret& secret)
{
    if (!LoadParts())
        return {};
    std::string text = "{\"key\":" + json::Quote(secret.key) + ",\"pin\":" + json::Quote(secret.pin) + "}";
    DATA_BLOB in { DWORD(text.size()), reinterpret_cast<BYTE*>(text.data()) }, out {}, extra = Purpose();
    std::vector<uint8_t> stored;
    if (CryptProtectData(&in, nullptr, &extra, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        stored.assign(out.pbData, out.pbData + out.cbData);
        LocalFree(out.pbData);
    }
    SecureZeroMemory(text.data(), text.size());
    return stored;
}

std::optional<Secret> Unprotect(const std::vector<uint8_t>& stored)
{
    if (stored.empty() || stored.size() > 16384 || !LoadParts())
        return std::nullopt;
    DATA_BLOB in { DWORD(stored.size()), const_cast<BYTE*>(stored.data()) }, out {}, extra = Purpose();
    if (!CryptUnprotectData(&in, nullptr, &extra, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return std::nullopt;
    auto v = json::Read(std::string_view(reinterpret_cast<const char*>(out.pbData), out.cbData));
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    if (!v || (*v)["key"].Text().empty())
        return std::nullopt;
    // (they go into a path and a header: only what the pairing let through)
    Secret s { (*v)["key"].Text(), (*v)["pin"].Text() };
    for (char c : s.key + s.pin)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
            return std::nullopt;
    return s;
}

} // namespace net
