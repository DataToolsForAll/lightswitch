// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Scrub.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace scrub {

namespace {

std::wstring Widen(const std::string& s)
{
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string Narrow(const std::wstring& w)
{
    if (w.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

wchar_t Lower(wchar_t c)
{
    if (c < 128)
        return (c >= L'A' && c <= L'Z') ? wchar_t(c + 32) : c;
    return wchar_t(reinterpret_cast<ULONG_PTR>(CharLowerW(reinterpret_cast<LPWSTR>(static_cast<ULONG_PTR>(c)))));
}

bool IsWordChar(wchar_t c)
{
    if (c < 128)
        return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || c == L'_';
    WORD type = 0;
    return GetStringTypeW(CT_CTYPE1, &c, 1, &type) && (type & (C1_ALPHA | C1_DIGIT));
}

bool IsHex(wchar_t c)
{
    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
}

bool IsDigit(wchar_t c)
{
    return c >= L'0' && c <= L'9';
}

/// Where a token (a path, an id) ends
bool IsDelimiter(wchar_t c)
{
    return c == L' ' || c == L'\t' || c == L'"' || c == L'\'' || c == L')' || c == L'(' || c == L',' || c == L';' || c == L']'
        || c == L'[' || c == L'>' || c == L'<' || c == L'|';
}

bool MatchAt(const std::wstring& s, size_t at, const std::wstring& lower_needle)
{
    if (at + lower_needle.size() > s.size())
        return false;
    for (size_t i = 0; i < lower_needle.size(); i++)
        if (Lower(s[at + i]) != lower_needle[i])
            return false;
    return true;
}

std::wstring LowerAll(std::wstring s)
{
    for (auto& c : s)
        c = Lower(c);
    return s;
}

size_t TokenEnd(const std::wstring& s, size_t from)
{
    size_t i = from;
    while (i < s.size() && !IsDelimiter(s[i]))
        i++;
    return i;
}

uint32_t Fnv(const std::wstring& s)
{
    uint32_t h = 2166136261u;
    for (wchar_t c : s) {
        h ^= uint32_t(Lower(c));
        h *= 16777619u;
    }
    return h;
}

/// Replaces `what` (any case) where it is not part of a longer name: the character after it
/// must not continue a word (the character before is checked too when `whole_word`)
void ReplaceAll(std::wstring& s, const std::wstring& what, const std::wstring& with, bool whole_word)
{
    if (what.empty())
        return;
    std::wstring needle = LowerAll(what);
    std::wstring out;
    size_t i = 0;
    while (i < s.size()) {
        bool before_ok = !whole_word || i == 0 || !IsWordChar(s[i - 1]);
        if (before_ok && MatchAt(s, i, needle)) {
            size_t end = i + needle.size();
            bool after_ok = end >= s.size() || !IsWordChar(s[end]) || !IsWordChar(needle.back());
            if (after_ok) {
                out += with;
                i = end;
                continue;
            }
        }
        out += s[i++];
    }
    s = std::move(out);
}

/// "\Users\<name>" for any name not already replaced
void UsersFolders(std::wstring& s)
{
    for (const std::wstring marker : { std::wstring(L"\\users\\"), std::wstring(L"/users/") }) {
        size_t i = 0;
        while (i + marker.size() <= s.size()) {
            if (!MatchAt(s, i, marker)) {
                i++;
                continue;
            }
            size_t start = i + marker.size();
            if (start < s.size() && s[start] == L'<') {
                i = start;
                continue;
            }
            size_t end = start;
            while (end < s.size() && s[end] != L'\\' && s[end] != L'/' && s[end] != L'"' && s[end] != L'\'' && s[end] != L')'
                   && s[end] != L']' && s[end] != L'>' && s[end] != L',' && s[end] != L';' && s[end] != L'|')
                end++;
            if (end == start) {
                i = start;
                continue;
            }
            s.replace(start, end - start, L"<user>");
            i = start + 6;
        }
    }
}

/// "VID_xxxx&PID_xxxx" from a device path or id, or ""
std::wstring VidPid(const std::wstring& token)
{
    std::wstring lower = LowerAll(token);
    size_t v = lower.find(L"vid_"), p = lower.find(L"pid_");
    if (v == std::wstring::npos || p == std::wstring::npos || v + 8 > token.size() || p + 8 > token.size())
        return {};
    std::wstring vid = token.substr(v + 4, 4), pid = token.substr(p + 4, 4);
    if (!std::all_of(vid.begin(), vid.end(), IsHex) || !std::all_of(pid.begin(), pid.end(), IsHex))
        return {};
    for (auto& c : vid)
        c = wchar_t(towupper(c));
    for (auto& c : pid)
        c = wchar_t(towupper(c));
    return L"VID_" + vid + L"&PID_" + pid;
}

/// What a device path is replaced by
std::wstring DevicePathText(const std::wstring& body)
{
    std::wstring lower = LowerAll(body);
    if (lower.rfind(L"display#", 0) == 0) {
        size_t end = body.find(L'#', 8);
        std::wstring model = body.substr(8, end == std::wstring::npos ? std::wstring::npos : end - 8);
        bool plain = !model.empty() && model.size() <= 8 && std::all_of(model.begin(), model.end(), [](wchar_t c) { return IsWordChar(c) && c < 128; });
        return plain ? L"<display " + model + L">" : L"<display>";
    }
    std::wstring ids = VidPid(body);
    return ids.empty() ? L"<device path>" : L"<device " + ids + L">";
}

/// "\\?\...", "\\.\...", "\??\..." device paths; "HID#VID_...#..." without the prefix
void DevicePaths(std::wstring& s)
{
    std::wstring out;
    size_t i = 0;
    while (i < s.size()) {
        bool prefixed = i + 4 <= s.size() && ((s[i] == L'\\' && s[i + 1] == L'\\' && (s[i + 2] == L'?' || s[i + 2] == L'.') && s[i + 3] == L'\\')
                                             || (s[i] == L'\\' && s[i + 1] == L'?' && s[i + 2] == L'?' && s[i + 3] == L'\\'));
        bool bare = !prefixed && (i == 0 || !IsWordChar(s[i - 1])) && (MatchAt(s, i, L"hid#") || MatchAt(s, i, L"usb#"));
        if (!prefixed && !bare) {
            out += s[i++];
            continue;
        }
        size_t body_start = prefixed ? i + 4 : i;
        size_t end = TokenEnd(s, body_start);
        std::wstring body = s.substr(body_start, end - body_start);
        bool file = body.size() >= 2 && body[1] == L':';
        bool gdi = !body.empty() && MatchAt(body, 0, L"display") && body.size() > 7
            && std::all_of(body.begin() + 7, body.end(), IsDigit);
        bool unc = MatchAt(body, 0, L"unc\\");
        if (file || gdi || unc || body.empty()) {
            out += s.substr(i, end - i);
        } else {
            out += DevicePathText(body);
        }
        i = end;
    }
    s = std::move(out);
}

/// "BUS\hardware id\instance": the instance becomes <id>
void InstanceIds(std::wstring& s)
{
    static const wchar_t* const buses[] = { L"usb\\",    L"hid\\",       L"bthenum\\", L"bthledevice\\", L"bthle\\", L"swd\\",
                                            L"hdaudio\\", L"display\\",  L"monitor\\", L"pci\\",         L"acpi\\",  L"root\\",
                                            L"usbstor\\", L"scsi\\",     L"storage\\", L"umb\\",         L"wpdbusenumroot\\" };
    std::wstring out;
    size_t i = 0;
    while (i < s.size()) {
        size_t bus_len = 0;
        if (i == 0 || !IsWordChar(s[i - 1]))
            for (const wchar_t* b : buses)
                if (MatchAt(s, i, b)) {
                    bus_len = wcslen(b);
                    break;
                }
        if (!bus_len) {
            out += s[i++];
            continue;
        }
        size_t hw_end = i + bus_len;
        while (hw_end < s.size() && s[hw_end] != L'\\' && !IsDelimiter(s[hw_end]))
            hw_end++;
        if (hw_end >= s.size() || s[hw_end] != L'\\' || hw_end == i + bus_len) {
            out += s.substr(i, hw_end - i);
            i = hw_end;
            continue;
        }
        size_t tail_end = TokenEnd(s, hw_end + 1);
        out += s.substr(i, hw_end + 1 - i);
        if (tail_end > hw_end + 1)
            out += L"<id>";
        i = tail_end;
    }
    s = std::move(out);
}

/// USB port locations: "9&10364D03&0&4"
void PortIds(std::wstring& s)
{
    std::wstring out;
    size_t i = 0;
    while (i < s.size()) {
        if (!IsDigit(s[i]) || (i > 0 && IsWordChar(s[i - 1]))) {
            out += s[i++];
            continue;
        }
        size_t j = i;
        while (j < s.size() && IsDigit(s[j]))
            j++;
        bool ok = j < s.size() && s[j] == L'&';
        size_t hex_start = ++j, k = hex_start;
        while (ok && k < s.size() && IsHex(s[k]))
            k++;
        ok = ok && k - hex_start >= 4 && k < s.size() && s[k] == L'&';
        size_t groups = 0;
        while (ok && k < s.size() && s[k] == L'&' && k + 1 < s.size() && IsDigit(s[k + 1])) {
            k++;
            while (k < s.size() && IsDigit(s[k]))
                k++;
            groups++;
        }
        ok = ok && groups >= 1 && (k >= s.size() || !IsWordChar(s[k]));
        if (ok) {
            out += L"<port>";
            i = k;
        } else {
            out += s[i++];
        }
    }
    s = std::move(out);
}

/// "S-1-5-21-..." and every other SID form
void Sids(std::wstring& s)
{
    std::wstring out;
    size_t i = 0;
    while (i < s.size()) {
        if ((s[i] == L'S' || s[i] == L's') && (i == 0 || !IsWordChar(s[i - 1])) && i + 3 < s.size() && s[i + 1] == L'-'
            && s[i + 2] == L'1' && s[i + 3] == L'-') {
            size_t k = i + 3, groups = 0;
            while (k + 1 < s.size() && s[k] == L'-' && IsDigit(s[k + 1])) {
                k++;
                while (k < s.size() && IsDigit(s[k]))
                    k++;
                groups++;
            }
            if (groups >= 2 && (k >= s.size() || !IsWordChar(s[k]))) {
                out += L"<sid>";
                i = k;
                continue;
            }
        }
        out += s[i++];
    }
    s = std::move(out);
}

void Macs(std::wstring& s)
{
    std::wstring out;
    size_t i = 0;
    while (i < s.size()) {
        bool mac = i + 17 <= s.size() && (i == 0 || !IsHex(s[i - 1])) && (i + 17 == s.size() || !IsWordChar(s[i + 17]));
        wchar_t sep = mac ? s[i + 2] : 0;
        mac = mac && (sep == L':' || sep == L'-');
        for (size_t k = 0; mac && k < 17; k++)
            mac = (k % 3 == 2) ? s[i + k] == sep : IsHex(s[i + k]);
        if (mac) {
            wchar_t code[8];
            swprintf(code, 8, L"%04x", unsigned(Fnv(s.substr(i, 17)) & 0xFFFF));
            out += L"<mac " + std::wstring(code) + L">";
            i += 17;
        } else {
            out += s[i++];
        }
    }
    s = std::move(out);
}

/// The number (0-255) at `i`, of at most three digits; `i` is then behind it. -1: none
int Octet(const std::wstring& s, size_t& i)
{
    size_t from = i;
    int n = 0;
    while (i < s.size() && IsDigit(s[i]) && i - from < 4)
        n = n * 10 + int(s[i++] - L'0');
    return i > from && i - from <= 3 && n <= 255 ? n : -1;
}

/// Addresses in a home network: 192.168.1.20 and the other private ones, with IPv6's fe80::, fd..::.
/// (A version, 10.0.22631.1 or "version 10.1.2.3", isn't one.)
void Addresses(std::wstring& s)
{
    std::wstring out;
    size_t i = 0;
    while (i < s.size()) {
        bool start = i == 0 || !(IsWordChar(s[i - 1]) || s[i - 1] == L'.' || s[i - 1] == L':');
        if (start && IsDigit(s[i])) {
            size_t k = i;
            int part[4];
            bool ok = true;
            for (int p = 0; ok && p < 4; p++) {
                if (p && (k >= s.size() || s[k++] != L'.'))
                    ok = false;
                else
                    ok = (part[p] = Octet(s, k)) >= 0;
            }
            ok = ok && (k >= s.size() || !(IsWordChar(s[k]) || (s[k] == L'.' && k + 1 < s.size() && IsDigit(s[k + 1]))));
            ok = ok && (part[0] == 10 || (part[0] == 192 && part[1] == 168) || (part[0] == 172 && part[1] >= 16 && part[1] < 32)
                        || (part[0] == 169 && part[1] == 254));
            constexpr wchar_t version[] = L"version ";
            ok = ok && !(i >= 8 && MatchAt(s, i - 8, version));
            if (ok) {
                out += L"<address>";
                i = k;
                continue;
            }
        }
        if (start && (MatchAt(s, i, L"fe80:") || ((s[i] == L'f' || s[i] == L'F') && i + 4 < s.size() && Lower(s[i + 1]) == L'd'
                                                  && IsHex(s[i + 2]) && IsHex(s[i + 3]) && s[i + 4] == L':'))) {
            size_t k = i;
            while (k < s.size() && (IsHex(s[k]) || s[k] == L':' || s[k] == L'%'))
                k++;
            if (std::count(s.begin() + ptrdiff_t(i), s.begin() + ptrdiff_t(k), L':') >= 2) {
                out += L"<address>";
                i = k;
                continue;
            }
        }
        out += s[i++];
    }
    s = std::move(out);
}

/// What devices on a network call themselves: "wled-a1b2c3.local", a bare MAC or a bridge's id (12
/// or 16 hex digits, letters and numbers among them), and an id of eight pairs, 1f:80:c5:...
void NetworkIds(std::wstring& s)
{
    std::wstring out;
    size_t i = 0;
    while (i < s.size()) {
        if ((i > 0 && IsWordChar(s[i - 1])) || !IsWordChar(s[i])) {
            out += s[i++];
            continue;
        }
        size_t k = i;
        while (k < s.size() && (IsWordChar(s[k]) || s[k] == L'-'))
            k++;
        if (MatchAt(s, k, L".local") && (k + 6 >= s.size() || !(IsWordChar(s[k + 6]) || s[k + 6] == L'\\'))) {
            out += L"<name>.local";
            i = k + 6;
            continue;
        }
        size_t hex = 0, digits = 0;
        for (k = i; k < s.size() && IsWordChar(s[k]); k++) {
            hex += IsHex(s[k]);
            digits += IsDigit(s[k]);
        }
        size_t size = k - i;
        if (hex == size && (size == 12 || size == 16) && digits && digits < size) {
            out += L"<id>";
            i = k;
            continue;
        }
        bool pairs = i + 23 <= s.size() && (i + 23 == s.size() || !(IsWordChar(s[i + 23]) || s[i + 23] == L':'));
        for (size_t p = 0; pairs && p < 23; p++)
            pairs = p % 3 == 2 ? s[i + p] == L':' : IsHex(s[i + p]);
        if (pairs) {
            out += L"<id>";
            i += 23;
            continue;
        }
        out += s.substr(i, size);
        i = k;
    }
    s = std::move(out);
}

/// A token after "serial" that has a digit in it (a serial number, not a word)
void Serials(std::wstring& s)
{
    size_t i = 0;
    while (i < s.size()) {
        if (!((i == 0 || !IsWordChar(s[i - 1])) && MatchAt(s, i, L"serial"))) {
            i++;
            continue;
        }
        size_t k = i + 6;
        while (k < s.size() && IsWordChar(s[k]))
            k++; // "serials", "serial_number"
        while (k < s.size() && (s[k] == L' ' || s[k] == L':' || s[k] == L'=' || s[k] == L'\t'))
            k++;
        if (k < s.size() && (s[k] == L'#' || s[k] == L'<')) {
            i = k;
            continue;
        }
        size_t end = k;
        bool digit = false;
        while (end < s.size() && (IsWordChar(s[end]) || s[end] == L'-' || s[end] == L'.' || s[end] == L':')) {
            digit |= IsDigit(s[end]);
            end++;
        }
        if (end > k && digit) {
            s.replace(k, end - k, L"<serial>");
            i = k + 8;
        } else {
            i = k > i ? k : i + 1;
        }
    }
}

std::wstring Env(const wchar_t* name)
{
    wchar_t buf[1024] = {};
    DWORD n = GetEnvironmentVariableW(name, buf, 1024);
    return n && n < 1024 ? std::wstring(buf, n) : std::wstring();
}

} // namespace

Context FromSystem()
{
    Context c;
    auto add_path = [&](const std::wstring& path, const char* with) {
        std::wstring p = path;
        while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/'))
            p.pop_back();
        if (p.size() < 4)
            return;
        std::vector<std::wstring> forms = { p };
        wchar_t buf[1024];
        DWORD n = GetLongPathNameW(p.c_str(), buf, 1024);
        if (n && n < 1024)
            forms.emplace_back(buf, n);
        n = GetShortPathNameW(p.c_str(), buf, 1024);
        if (n && n < 1024)
            forms.emplace_back(buf, n);
        for (const auto& f : forms) {
            std::string u = Narrow(f);
            if (std::none_of(c.paths.begin(), c.paths.end(), [&](const auto& e) { return e.first == u; }))
                c.paths.push_back({ u, with });
        }
    };
    add_path(Env(L"LOCALAPPDATA"), "<localappdata>");
    add_path(Env(L"APPDATA"), "<appdata>");
    add_path(Env(L"TEMP"), "<temp>");
    add_path(Env(L"TMP"), "<temp>");
    add_path(Env(L"USERPROFILE"), "<profile>");
    std::stable_sort(c.paths.begin(), c.paths.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
    auto add_word = [&](const std::wstring& w, const char* with) {
        if (!w.empty())
            c.words.push_back({ Narrow(w), with });
    };
    std::wstring user = Env(L"USERNAME"), pc = Env(L"COMPUTERNAME"), domain = Env(L"USERDOMAIN");
    wchar_t name[256] = {};
    DWORD len = 256;
    if (GetUserNameW(name, &len) && name[0] && _wcsicmp(name, user.c_str()) != 0)
        add_word(name, "<user>");
    add_word(user, "<user>");
    add_word(pc, "<pc>");
    if (_wcsicmp(domain.c_str(), pc.c_str()) != 0)
        add_word(domain, "<domain>");
    std::stable_sort(c.words.begin(), c.words.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
    return c;
}

std::string Line(const std::string& line, const Context& context)
{
    std::wstring s = Widen(line);
    for (auto& c : s)
        if ((c < 0x20 && c != L'\t') || c == 0x7F)
            c = L'?';
    for (const auto& [path, with] : context.paths)
        ReplaceAll(s, Widen(path), Widen(with), false);
    UsersFolders(s);
    DevicePaths(s);
    InstanceIds(s);
    PortIds(s);
    Sids(s);
    NetworkIds(s);
    Macs(s);
    Addresses(s);
    Serials(s);
    for (const auto& [word, with] : context.words)
        ReplaceAll(s, Widen(word), Widen(with), true);
    return Narrow(s);
}

std::string Text(const std::string& text, const Context& context)
{
    std::string out;
    size_t start = 0;
    while (start <= text.size()) {
        size_t nl = text.find('\n', start);
        size_t end = nl == std::string::npos ? text.size() : nl;
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        out += Line(line, context);
        if (nl == std::string::npos)
            break;
        out += '\n';
        start = nl + 1;
    }
    return out;
}

} // namespace scrub
