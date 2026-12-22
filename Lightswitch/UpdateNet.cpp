// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "UpdateNet.hpp"

#include "WinSdk.h"

#include <winhttp.h>

#include <algorithm>
#include <ctime>
#include <vector>

namespace update {

namespace {

struct Net
{
    HINTERNET h = nullptr;
    explicit Net(HINTERNET handle)
        : h(handle)
    {
    }
    ~Net()
    {
        if (h)
            WinHttpCloseHandle(h);
    }
    Net(const Net&) = delete;
    Net& operator=(const Net&) = delete;
};

Problem FromWindows(DWORD error)
{
    switch (error) {
    case ERROR_WINHTTP_TIMEOUT:
        return { Error::TimedOut, error };
    case ERROR_WINHTTP_SECURE_FAILURE:
    case ERROR_WINHTTP_SECURE_CHANNEL_ERROR:
    case ERROR_WINHTTP_SECURE_INVALID_CERT:
    case ERROR_WINHTTP_SECURE_INVALID_CA:
    case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:
    case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID:
    case ERROR_WINHTTP_SECURE_CERT_REVOKED:
    case ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE:
        return { Error::Tls, error };
    case ERROR_WINHTTP_INVALID_SERVER_RESPONSE:
    case ERROR_WINHTTP_HEADER_SIZE_OVERFLOW:
    case ERROR_WINHTTP_HEADER_COUNT_EXCEEDED:
        return { Error::Malformed, error };
    default:
        return { Error::Offline, error };
    }
}

std::wstring Header(HINTERNET request, const wchar_t* name)
{
    wchar_t text[4096];
    DWORD bytes = sizeof(text);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM, name, text, &bytes, WINHTTP_NO_HEADER_INDEX))
        return {};
    return std::wstring(text, bytes / sizeof(wchar_t));
}

/// When a server that has had enough questions wants the next one, as Unix time; 0 when it
/// doesn't say, or says something unlikely
uint64_t NextQuestion(HINTERNET request)
{
    uint64_t now = uint64_t(time(nullptr)), when = 0;
    if (std::wstring wait = Header(request, L"Retry-After"); !wait.empty())
        when = now + uint64_t(std::max(0ll, _wtoi64(wait.c_str())));
    else if (std::wstring reset = Header(request, L"X-RateLimit-Reset"); !reset.empty())
        when = uint64_t(std::max(0ll, _wtoi64(reset.c_str())));
    return when > now && when < now + 24 * 3600 ? when : 0;
}

/// winhttp.dll is loaded at the first request, not at the program's start, and from System32: the
/// linker's delayed import finds this copy
bool LoadLibraryNow()
{
    static const HMODULE library = LoadLibraryExW(L"winhttp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return library != nullptr;
}

} // namespace

Problem Get(const std::string& address, const Rules& rules, unsigned whole_ms, uint64_t most, std::optional<uint64_t> exactly,
            const std::atomic<bool>& cancel, const Sink& sink)
{
    if (!LoadLibraryNow())
        return { Error::Offline, GetLastError() };
    if (exactly && *exactly > most)
        return { Error::TooBig, *exactly };
    const ULONGLONG start = GetTickCount64();
    auto late = [&] { return GetTickCount64() - start >= whole_ms; };

    Net session(WinHttpOpen(L"Lightswitch", rules.use_proxy ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY,
                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h)
        return FromWindows(GetLastError());
    // TLS 1.2 and, where Windows has it, 1.3 (an older Windows refuses the pair, not 1.2 alone)
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        if (!WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols)))
            return FromWindows(GetLastError());
    }
    int step = int(rules.step_ms);
    WinHttpSetTimeouts(session.h, step, step, step, step);

    std::string at = address;
    for (int hop = 0;; hop++) {
        std::optional<Url> url = ParseUrl(at);
        if (!url || !rules.allowed(*url))
            return { Error::Address };
        if (cancel)
            return { Error::Cancelled };
        if (late())
            return { Error::TimedOut };

        Net connection(WinHttpConnect(session.h, Wide(url->host).c_str(), url->port, 0));
        if (!connection.h)
            return FromWindows(GetLastError());
        const wchar_t* wanted[] = { L"application/vnd.github+json", L"application/octet-stream", L"*/*", nullptr };
        Net request(WinHttpOpenRequest(connection.h, L"GET", Wide(url->path).c_str(), nullptr, WINHTTP_NO_REFERER, wanted,
                                       WINHTTP_FLAG_ESCAPE_DISABLE | WINHTTP_FLAG_ESCAPE_DISABLE_QUERY
                                           | (url->https ? WINHTTP_FLAG_SECURE : 0u)));
        if (!request.h)
            return FromWindows(GetLastError());
        /* Sent on: judged here first, address by address. No sign-in either, to a server or a proxy:
         * nobody's name leaves the PC because of this. */
        DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        if (!WinHttpSetOption(request.h, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off)))
            return FromWindows(GetLastError());
        if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
            || !WinHttpReceiveResponse(request.h, nullptr))
            return FromWindows(GetLastError());

        DWORD status = 0, size = sizeof(status);
        if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                                 &size, WINHTTP_NO_HEADER_INDEX))
            return { Error::Malformed };
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            if (hop >= rules.hops)
                return { Error::Address };
            at = Utf8(Header(request.h, L"Location"));
            if (!at.empty() && at[0] == '/' && at.substr(0, 2) != "//") // the same server
                at = std::string(url->https ? "https://" : "http://") + url->host + ":" + std::to_string(url->port) + at;
            continue;
        }
        if (status == 407)
            return { Error::Proxy, status };
        if (status == 429 || (status == 403 && (Header(request.h, L"X-RateLimit-Remaining") == L"0" || !Header(request.h, L"Retry-After").empty())))
            return { Error::RateLimited, NextQuestion(request.h) };
        if (status != 200)
            return { Error::Server, status };

        std::wstring length = Header(request.h, L"Content-Length");
        std::optional<uint64_t> says_size;
        if (!length.empty()) {
            uint64_t says = uint64_t(std::max(0ll, _wtoi64(length.c_str())));
            if (says > most || (exactly && says > *exactly))
                return { Error::TooBig, says };
            if (exactly && says < *exactly)
                return { Error::Truncated, says };
            says_size = says;
        }
        uint64_t limit = exactly.value_or(most), got = 0;
        std::vector<uint8_t> part(64 * 1024);
        for (;;) {
            if (cancel)
                return { Error::Cancelled };
            if (late())
                return { Error::TimedOut };
            // (asked first: a read alone waits until its buffer is full, however slowly that goes)
            DWORD ready = 0, read = 0;
            if (!WinHttpQueryDataAvailable(request.h, &ready)
                || (ready && !WinHttpReadData(request.h, part.data(), std::min(ready, DWORD(part.size())), &read))) {
                DWORD error = GetLastError();
                // The connection broke in the middle of the answer
                return error == ERROR_WINHTTP_TIMEOUT ? Problem { Error::TimedOut, error } : Problem { Error::Truncated, got };
            }
            if (read == 0)
                break;
            got += read;
            if (got > limit)
                return { Error::TooBig, got };
            if (!sink(part.data(), read))
                return { Error::Disk, GetLastError() };
        }
        // (a connection that ends early comes as the end of the answer)
        if ((exactly && got != *exactly) || (says_size && got != *says_size))
            return { Error::Truncated, got };
        return {};
    }
}

Problem GetText(const std::string& address, const Rules& rules, uint64_t most, std::optional<uint64_t> exactly,
                const std::atomic<bool>& cancel, std::string& text)
{
    text.clear();
    return Get(address, rules, rules.answer_ms, most, exactly, cancel, [&text](const uint8_t* data, size_t size) {
        text.append(reinterpret_cast<const char*>(data), size);
        return true;
    });
}

} // namespace update
