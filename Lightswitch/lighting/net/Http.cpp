// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Http.hpp"

#include "Protocols.hpp"

#include <winhttp.h>

#include <bcrypt.h>
#include <wincrypt.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

namespace net {

bool LoadParts()
{
    // By name from System32 first: the delay-loaded calls then find them loaded, whatever lies
    // beside a portable copy of this program
    static const bool loaded = [] {
        for (const wchar_t* dll : { L"crypt32.dll", L"dnsapi.dll", L"winhttp.dll" })
            if (!LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
                return false;
        return true;
    }();
    return loaded;
}

namespace {

/// SHA-256 over a server certificate's public key (its algorithm and its bits), in hex
std::string PublicKeyHash(PCCERT_CONTEXT certificate)
{
    const CERT_PUBLIC_KEY_INFO& key = certificate->pCertInfo->SubjectPublicKeyInfo;
    std::vector<uint8_t> bytes;
    if (key.Algorithm.pszObjId)
        bytes.assign(key.Algorithm.pszObjId, key.Algorithm.pszObjId + strlen(key.Algorithm.pszObjId) + 1);
    if (key.Algorithm.Parameters.pbData)
        bytes.insert(bytes.end(), key.Algorithm.Parameters.pbData, key.Algorithm.Parameters.pbData + key.Algorithm.Parameters.cbData);
    if (!key.PublicKey.pbData || !key.PublicKey.cbData)
        return {};
    bytes.insert(bytes.end(), key.PublicKey.pbData, key.PublicKey.pbData + key.PublicKey.cbData);
    uint8_t hash[32] = {};
    if (!BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, bytes.data(), ULONG(bytes.size()), hash, sizeof(hash))))
        return {};
    static const char digits[] = "0123456789abcdef";
    std::string hex;
    for (uint8_t b : hash) {
        hex += digits[b >> 4];
        hex += digits[b & 15];
    }
    return hex;
}

/* One request under way. WinHTTP calls back on threads of its own until it says the handle is
 * closed (HANDLE_CLOSING, always the last call): the callback holds a reference until then,
 * so whoever gave up waiting can leave. */
struct Call
{
    HANDLE changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::atomic<DWORD> done { 0 };  ///< the last step that finished (its callback status)
    std::atomic<DWORD> error { 0 };
    std::atomic<DWORD> read { 0 };
    std::atomic<bool> wrong_key { false };
    std::atomic<bool> closed { false }; ///< the handle was closed (by whoever set this)
    std::string want_pin;
    std::string body; ///< what is sent: WinHTTP may still read it when nobody waits any more
    std::mutex mutex;
    std::string pin; ///< mutex
    char buffer[8192];
    Call() = default;
    Call(const Call&) = delete;
    Call& operator=(const Call&) = delete;
    ~Call()
    {
        if (changed)
            CloseHandle(changed);
    }
};
using Reference = std::shared_ptr<Call>;

void CALLBACK OnStatus(HINTERNET handle, DWORD_PTR context, DWORD status, LPVOID info, DWORD length)
{
    auto* reference = reinterpret_cast<Reference*>(context);
    if (!reference)
        return;
    Call& call = **reference;
    switch (status) {
    case WINHTTP_CALLBACK_STATUS_SENDING_REQUEST: {
        /* The connection is encrypted now and nothing of the request has been sent. (Called for
         * each connection the request is tried on.) */
        PCCERT_CONTEXT certificate = nullptr;
        DWORD size = sizeof(certificate);
        std::string pin;
        if (WinHttpQueryOption(handle, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &certificate, &size) && certificate) {
            pin = PublicKeyHash(certificate);
            CertFreeCertificateContext(certificate);
        }
        {
            std::lock_guard lock(call.mutex);
            call.pin = pin;
        }
        if (pin.empty() || (!call.want_pin.empty() && pin != call.want_pin)) {
            // (closing the handle here ends the request before it is sent)
            call.wrong_key = true;
            if (!call.closed.exchange(true))
                WinHttpCloseHandle(handle);
        }
        break;
    }
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        call.done = status;
        SetEvent(call.changed);
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        call.read = length;
        call.done = status;
        SetEvent(call.changed);
        break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        call.error = info ? static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError : ERROR_WINHTTP_INTERNAL_ERROR;
        SetEvent(call.changed);
        break;
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
        if (!call.error)
            call.error = ERROR_WINHTTP_OPERATION_CANCELLED;
        SetEvent(call.changed);
        delete reference;
        break;
    default:
        break;
    }
}

} // namespace

Http::~Http() { Close(); }

void Http::Close()
{
    if (connection)
        WinHttpCloseHandle(connection);
    if (session)
        WinHttpCloseHandle(session);
    connection = session = nullptr;
    to_ip = 0;
}

Response Http::Send(const Request& r)
{
    Response out;
    if (!LoadParts()) {
        out.error = ERROR_MOD_NOT_FOUND;
        return out;
    }
    uint64_t end = GetTickCount64() + r.timeout_ms;
    if (!session) {
        session = WinHttpOpen(L"Lightswitch", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS,
                              WINHTTP_FLAG_ASYNC);
        if (!session) {
            out.error = GetLastError();
            return out;
        }
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        if (!WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
            protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2; // (Windows 10 knows no TLS 1.3 here)
            WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
        }
        DWORD one = 1;
        WinHttpSetOption(session, WINHTTP_OPTION_MAX_CONNS_PER_SERVER, &one, sizeof(one));
    }
    if (connection && (to_ip != r.ip || to_port != r.port)) {
        WinHttpCloseHandle(connection);
        connection = nullptr;
    }
    if (!connection) {
        std::string address = AddressText(r.ip);
        connection = WinHttpConnect(session, std::wstring(address.begin(), address.end()).c_str(), r.port, 0);
        to_ip = r.ip;
        to_port = r.port;
    }
    HINTERNET request = connection
        ? WinHttpOpenRequest(connection, r.method, std::wstring(r.path.begin(), r.path.end()).c_str(), nullptr, WINHTTP_NO_REFERER,
                             WINHTTP_DEFAULT_ACCEPT_TYPES, r.tls ? WINHTTP_FLAG_SECURE : 0)
        : nullptr;
    if (!request) {
        out.error = GetLastError();
        return out;
    }
    auto call = std::make_shared<Call>();
    call->want_pin = r.pin;
    call->body = r.body;
    DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    bool ready = call->changed && WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off));
    if (r.tls) {
        // (none of these is what the pin checks: the server's own key)
        DWORD ignore = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID
            | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        ready = ready && WinHttpSetOption(request, WINHTTP_OPTION_SECURITY_FLAGS, &ignore, sizeof(ignore));
    }
    int step = int(std::max(1u, r.timeout_ms));
    ready = ready && WinHttpSetTimeouts(request, step, step, step, step);
    if (!ready) {
        out.error = GetLastError();
        WinHttpCloseHandle(request);
        return out;
    }
    auto* reference = new Reference(call);
    DWORD_PTR context = reinterpret_cast<DWORD_PTR>(reference);
    DWORD calls = WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES;
    if (r.tls)
        calls |= WINHTTP_CALLBACK_FLAG_SEND_REQUEST;
    // (the context first: it must be there by the first call, the closing one included)
    if (!WinHttpSetOption(request, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context))
        || WinHttpSetStatusCallback(request, OnStatus, calls, 0) == WINHTTP_INVALID_STATUS_CALLBACK) {
        out.error = GetLastError();
        delete reference;
        WinHttpCloseHandle(request);
        return out;
    }

    // Waits for a step to finish; false when it failed, wasn't in time or was stopped
    auto finished = [&](DWORD wanted) {
        for (;;) {
            if (call->error)
                return false;
            if (call->done.exchange(0) == wanted)
                return true;
            uint64_t now = GetTickCount64();
            if (now >= end)
                return false;
            HANDLE both[] = { call->changed, stop };
            DWORD got = WaitForMultipleObjects(stop ? 2 : 1, both, FALSE, DWORD(end - now));
            if (got == WAIT_OBJECT_0 + 1) {
                out.problem = Response::Problem::Stopped;
                return false;
            }
        }
    };

    std::wstring headers = r.body.empty() ? L"" : L"Content-Type: application/json\r\n";
    if (!r.app_key.empty())
        headers += L"hue-application-key: " + std::wstring(r.app_key.begin(), r.app_key.end()) + L"\r\n";
    auto step_failed = [&](BOOL started) {
        if (started || GetLastError() == ERROR_IO_PENDING)
            return false;
        if (!call->error)
            call->error = GetLastError();
        return true;
    };
    bool ok = !step_failed(WinHttpSendRequest(request, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                              headers.empty() ? 0 : DWORD(-1),
                                              r.body.empty() ? WINHTTP_NO_REQUEST_DATA : call->body.data(),
                                              DWORD(call->body.size()), DWORD(call->body.size()), context))
        && finished(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE) && !step_failed(WinHttpReceiveResponse(request, nullptr))
        && finished(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE);
    DWORD announced = 0;
    if (ok) {
        DWORD status = 0, size = sizeof(status);
        ok = WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                                 &size, WINHTTP_NO_HEADER_INDEX);
        out.status = int(status);
        // (WinHTTP reports an answer that ends before its announced length as a whole one)
        size = sizeof(announced);
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                 &announced, &size, WINHTTP_NO_HEADER_INDEX))
            announced = 0;
    }
    while (ok) {
        ok = !step_failed(WinHttpReadData(request, call->buffer, sizeof(call->buffer), nullptr))
            && finished(WINHTTP_CALLBACK_STATUS_READ_COMPLETE);
        if (!ok)
            break;
        DWORD n = std::min<DWORD>(call->read, sizeof(call->buffer));
        if (n == 0) {
            if (out.body.size() >= announced)
                out.problem = Response::Problem::None;
            break;
        }
        if (out.body.size() + n > r.most) {
            out.problem = Response::Problem::TooLarge;
            break;
        }
        out.body.append(call->buffer, n);
    }
    if (!call->closed.exchange(true))
        WinHttpCloseHandle(request);
    if (call->wrong_key)
        out.problem = Response::Problem::WrongKey;
    out.error = call->error;
    {
        std::lock_guard lock(call->mutex);
        out.pin = call->pin;
    }
    if (out.problem != Response::Problem::None) {
        out.body.clear();
        // (what a broken-off request left on the connection must not be read as the next one's answer)
        Close();
    }
    return out;
}

} // namespace net
