// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// The settings file: UTF-8 text, one item a line (written with CRLF; LF alone is read too).
//
//   Lightswitch settings file, format 2
//   []
//   GuideShown=dword:00000001
//   [Lighting]
//   Look=binary:640000ff...
//   [Lighting\Presets]
//   Evening=sz:lightswitch-preset%091%0Amaster%091%0A...
//
// The first line names the program and the format version; a file of a newer version is
// refused. "[path]" starts a key: its path below the settings key, parts separated by "\"
// ("[]" is the settings key itself). Each line after it is one value of that key,
// name=type:data, the type one of
//   dword   8 hex digits, the number
//   sz      the text
//   multi   a list of texts (REG_MULTI_SZ), each written as sz text, with %00 between two;
//           nothing after the colon is an empty list
//   binary  2 hex digits a byte
// Names, key parts and sz text are UTF-8 in which every byte outside "!" to "~", and each of
// % = [ ] \, is written %XX: a key or value line then has no spaces, and no character inside a
// field can be taken for the end of one. Empty lines are allowed; nothing else is.
//
// The last line counts what came before it, so a file cut short is known for one:
//   End of the settings: 7 keys, 76 values
// ("1 key", "1 value" when there is one). Format 1, written before 0.9.0, may lack that line
// and is read without it.
//
// Importing reads a file someone else may have made, so it is checked whole before anything is
// written: sizes and counts are capped, only the four value types above are taken, and a key
// part may only be letters, digits, space, "-", "_" and "." (not "." or ".." alone), so nothing
// can land outside the settings key. A picture the program opens later is taken only when its
// path is on a drive of this PC that Windows does not report as a network drive, with no
// network or device path ("\\server\...", "\\.\...", "C:\nul"): such a path would make it reach
// out to another computer or a device. Any other picture is left out of the import, which says
// so; the rest of the file is still taken, so a user's own export with a picture on a network
// share can be brought back.

#include "SettingsFile.hpp"

#include "AppIds.h"
#include "Lang.hpp"
#include "Modal.hpp"
#include "Settings.hpp"
#include "ShellRun.hpp"
#include "lighting/Log.hpp"

#include <commdlg.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace settings_file {

namespace {

constexpr char kHeader[] = "Lightswitch settings file, format ";
constexpr int kFormat = 2;
constexpr int kFirstFormatWithEnd = 2; ///< the end line is required from this format on

// What a file may hold: far more than this program stores (4096 device and 4096 zone switches
// at most, a handful of keys), far less than could tie it up
constexpr size_t kMaxFileBytes = 4 * 1024 * 1024;
constexpr size_t kMaxKeys = 64;
constexpr size_t kMaxValues = 50000;
constexpr size_t kMaxDepth = 4;
constexpr size_t kMaxKeyPartChars = 255; // the registry's own limit
constexpr size_t kMaxNameChars = 1024;
constexpr size_t kMaxDataBytes = 1024 * 1024;

/* Keys that belong to this PC, not to the settings, so they are left out of an export, and kept as
 * they are when the settings are replaced. A file that has one is read without it: 0.11.1 and
 * earlier know only the first three, and write the others into their exports when somebody went
 * back to them from this version.
 *   Lighting\Razer  what this PC's Razer devices answered when they were probed (RazerDock.hpp).
 *                   A cache, learned again by itself; on another PC a device of the same
 *                   product id may have other firmware, which would then get commands it was
 *                   never seen to take.
 *   Lighting\Stats  what the stats page's network tile measured on this PC (its fastest speeds
 *                   and today's traffic): no setting, and meaningless on another PC.
 *   Brightness      which of this PC's monitors answered DDC/CI (for "lights out"): a
 *                   measurement, learned again by itself, keyed by this PC's device paths.
 *   Lighting\SmartKeys    the keys that Hue bridges and Nanoleaf controllers gave this PC:
 *                   secrets, and encrypted for this Windows account, so of no use elsewhere.
 *   Lighting\SmartBefore  how each smart light was before Lightswitch took it over: true for
 *                   the moment only. */
constexpr const wchar_t* kNotMoved[] = { L"Lighting\\Razer", L"Lighting\\Stats", L"Brightness", L"Lighting\\SmartKeys",
                                         L"Lighting\\SmartBefore" };

constexpr const wchar_t* kExportTitle = TLater(L"Lightswitch — Export settings");
constexpr const wchar_t* kImportTitle = TLater(L"Lightswitch — Import settings");
/// The settings an import replaced, in the log's folder. Those of an earlier import get the time of
/// their file into their name, so that no import destroys the way back to what was there before all of them
constexpr wchar_t kBeforeImport[] = L"Settings before import.txt";
/// Beside it while an import is being stored: where it stays, the import was cut off (see FinishImport)
constexpr wchar_t kImporting[] = L"Import under way";

constexpr const wchar_t* kCantOpen = TLater(L"That file can't be opened.");
constexpr const wchar_t* kTooBig = TLater(L"That file is too big to be a Lightswitch settings file.");
constexpr const wchar_t* kNotOurs = TLater(L"That file is not a Lightswitch settings file.");
constexpr const wchar_t* kNewer = TLater(L"That file is from a newer version of Lightswitch and can't be read by this version.");
constexpr const wchar_t* kTooMany = TLater(L"That file contains more settings than Lightswitch allows.");
constexpr const wchar_t* kNoEnd = TLater(L"That file is incomplete: the last line, with the settings count, is missing.");

/// Why a file isn't taken: in the language in use, and in English for the log
struct Problem
{
    std::wstring shown, logged;

    Problem() = default;
    Problem(const wchar_t* text) : shown(T(text)), logged(text) {}
    Problem(std::wstring shown_, std::wstring logged_) : shown(std::move(shown_)), logged(std::move(logged_)) {}
};

constexpr char kEnd[] = "End of the settings: ";

/// Values the program later opens as files: [key path, value name]
constexpr const wchar_t* kPictures[][2] = { { L"Lighting", L"ScreenPicture" }, { L"Lighting", L"ScreenBackground" } };

struct Value
{
    std::wstring name;
    DWORD type = 0;
    /// REG_SZ: the UTF-16 text without its terminator; REG_MULTI_SZ: the texts with one L'\0'
    /// between two and none after the last (none at all for an empty list)
    std::vector<BYTE> data;
};

struct Key
{
    std::wstring path; ///< below the settings key; empty for the key itself
    std::vector<Value> values;
};

struct Contents
{
    std::vector<Key> keys;
    size_t values = 0;
    /// Import: the pictures not on this PC's own drives, which are not taken (see LocalPath)
    std::vector<std::wstring> pictures_left_out;
};

bool SameText(std::wstring_view a, std::wstring_view b)
{
    return CompareStringOrdinal(a.data(), int(a.size()), b.data(), int(b.size()), TRUE) == CSTR_EQUAL;
}

/// The registry's order of names: case does not count
struct NoCase
{
    bool operator()(const std::wstring& a, const std::wstring& b) const
    {
        return CompareStringOrdinal(a.data(), int(a.size()), b.data(), int(b.size()), TRUE) == CSTR_LESS_THAN;
    }
};

/// The path is one of the keys that stay on this PC, or below one
bool IsNotMoved(const std::wstring& path)
{
    for (std::wstring_view kept : kNotMoved)
        if (path.size() >= kept.size() && SameText(std::wstring_view(path).substr(0, kept.size()), kept)
            && (path.size() == kept.size() || path[kept.size()] == L'\\'))
            return true;
    return false;
}

/// The path is a key above one that stays on this PC (its other contents go, that key stays)
bool HoldsNotMoved(const std::wstring& path)
{
    for (std::wstring_view kept : kNotMoved)
        if (path.size() < kept.size() && kept[path.size()] == L'\\' && SameText(kept.substr(0, path.size()), path))
            return true;
    return false;
}

std::wstring FullPath(const std::wstring& path)
{
    return path.empty() ? std::wstring(app_ids::settings_key) : std::wstring(app_ids::settings_key) + L"\\" + path;
}

bool ValidKeyPart(const std::wstring& part)
{
    if (part.empty() || part.size() > kMaxKeyPartChars || part == L"." || part == L"..")
        return false;
    for (wchar_t c : part) {
        bool fine = (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L' ' || c == L'-'
            || c == L'_' || c == L'.';
        if (!fine)
            return false;
    }
    return true;
}

//---------------------------------------------------------------------------
// Text

std::optional<std::string> ToUtf8(std::wstring_view s)
{
    if (s.empty())
        return std::string();
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return std::nullopt;
    std::string r(size_t(n), 0);
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), r.data(), n, nullptr, nullptr);
    return r;
}

std::optional<std::wstring> FromUtf8(std::string_view s)
{
    if (s.empty())
        return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    if (n <= 0)
        return std::nullopt;
    std::wstring r(size_t(n), 0);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), r.data(), n);
    return r;
}

constexpr char kHex[] = "0123456789abcdef";

int HexDigit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/// A byte written as it is in a name or text field
bool Plain(unsigned char c)
{
    return c > 0x20 && c < 0x7F && c != '%' && c != '=' && c != '[' && c != ']' && c != '\\';
}

std::string Escape(std::string_view bytes)
{
    std::string out;
    for (char ch : bytes) {
        auto c = static_cast<unsigned char>(ch);
        if (Plain(c)) {
            out += ch;
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

std::optional<std::string> Unescape(std::string_view field)
{
    std::string out;
    for (size_t i = 0; i < field.size(); i++) {
        auto c = static_cast<unsigned char>(field[i]);
        if (c == '%') {
            if (i + 2 >= field.size())
                return std::nullopt;
            int hi = HexDigit(field[i + 1]), lo = HexDigit(field[i + 2]);
            if (hi < 0 || lo < 0)
                return std::nullopt;
            out += char(hi * 16 + lo);
            i += 2;
        } else if (Plain(c)) {
            out += char(c);
        } else {
            return std::nullopt;
        }
    }
    return out;
}

/// A name or text from the file: escaped UTF-8, no NUL
std::optional<std::wstring> DecodeText(std::string_view field)
{
    std::optional<std::string> bytes = Unescape(field);
    if (!bytes)
        return std::nullopt;
    std::optional<std::wstring> text = FromUtf8(*bytes);
    if (!text || text->find(L'\0') != std::wstring::npos)
        return std::nullopt;
    return text;
}

std::wstring TextOf(const Value& v)
{
    return std::wstring(reinterpret_cast<const wchar_t*>(v.data.data()), v.data.size() / sizeof(wchar_t));
}

//---------------------------------------------------------------------------
// Export

struct Walk
{
    Contents contents;
    size_t left_out = 0; ///< values and keys an import would refuse (not the program's own)
};

/// Makes a value read from the registry into one an import takes, or says it can't be
bool Exportable(Value& v)
{
    if (v.name.size() > kMaxNameChars || v.name.find(L'\0') != std::wstring::npos || !ToUtf8(v.name))
        return false;
    switch (v.type) {
    case REG_DWORD:
        return v.data.size() == sizeof(DWORD);
    case REG_SZ: {
        std::wstring text = TextOf(v);
        while (!text.empty() && text.back() == L'\0')
            text.pop_back();
        if (text.find(L'\0') != std::wstring::npos || !ToUtf8(text))
            return false;
        v.data.assign(reinterpret_cast<const BYTE*>(text.data()), reinterpret_cast<const BYTE*>(text.data() + text.size()));
        return v.data.size() + sizeof(wchar_t) <= kMaxDataBytes;
    }
    case REG_MULTI_SZ: {
        // The strings as the program reads them: up to the first empty one or the end
        std::wstring all = TextOf(v), list;
        for (size_t start = 0; start < all.size();) {
            size_t end = std::min(all.find(L'\0', start), all.size());
            if (end == start)
                break;
            if (!list.empty())
                list += L'\0';
            list.append(all, start, end - start);
            start = end + 1;
        }
        if (!ToUtf8(list))
            return false;
        v.data.assign(reinterpret_cast<const BYTE*>(list.data()), reinterpret_cast<const BYTE*>(list.data() + list.size()));
        return v.data.size() + 2 * sizeof(wchar_t) <= kMaxDataBytes;
    }
    case REG_BINARY:
        return v.data.size() <= kMaxDataBytes;
    default:
        return false;
    }
}

void ReadKey(HKEY key, const std::wstring& path, size_t depth, Walk& walk)
{
    DWORD subkeys = 0, max_subkey = 0, values = 0, max_name = 0, max_data = 0;
    if (RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, &subkeys, &max_subkey, nullptr, &values, &max_name, &max_data, nullptr,
                         nullptr)
        != ERROR_SUCCESS)
        return;
    if (walk.contents.keys.size() >= kMaxKeys) {
        walk.left_out++;
        return;
    }
    Key out;
    out.path = path;
    std::vector<wchar_t> name(size_t(std::max(max_name, max_subkey)) + 2);
    std::vector<BYTE> data(size_t(max_data) + 2);
    for (DWORD i = 0; i < values; i++) {
        DWORD name_len = DWORD(name.size()), size = DWORD(data.size()), type = 0;
        if (RegEnumValueW(key, i, name.data(), &name_len, nullptr, &type, data.data(), &size) != ERROR_SUCCESS) {
            walk.left_out++;
            continue;
        }
        Value v;
        v.name.assign(name.data(), name_len);
        v.type = type;
        v.data.assign(data.begin(), data.begin() + size);
        if (walk.contents.values >= kMaxValues || !Exportable(v)) {
            walk.left_out++;
            continue;
        }
        out.values.push_back(std::move(v));
        walk.contents.values++;
    }
    walk.contents.keys.push_back(std::move(out));

    std::vector<std::wstring> children;
    for (DWORD i = 0; i < subkeys; i++) {
        DWORD name_len = DWORD(name.size());
        if (RegEnumKeyExW(key, i, name.data(), &name_len, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS)
            children.emplace_back(name.data(), name_len);
    }
    for (const auto& child : children) {
        std::wstring child_path = path.empty() ? child : path + L"\\" + child;
        if (IsNotMoved(child_path))
            continue;
        if (depth + 1 > kMaxDepth || !ValidKeyPart(child)) {
            walk.left_out++;
            continue;
        }
        HKEY sub = nullptr;
        if (RegOpenKeyExW(key, child.c_str(), 0, KEY_READ, &sub) != ERROR_SUCCESS) {
            walk.left_out++;
            continue;
        }
        ReadKey(sub, child_path, depth + 1, walk);
        RegCloseKey(sub);
    }
}

Walk ReadSettings()
{
    Walk walk;
    HKEY root = nullptr;
    if (RegOpenKeyExW(settings::UserHive(), app_ids::settings_key, 0, KEY_READ, &root) == ERROR_SUCCESS) {
        ReadKey(root, L"", 0, walk);
        RegCloseKey(root);
    }
    return walk;
}

std::string Text(const Contents& contents)
{
    std::string t = kHeader + std::to_string(kFormat) + "\r\n";
    for (const auto& key : contents.keys) {
        // Key parts are plain ASCII (ValidKeyPart); only a space needs escaping
        std::string path;
        for (size_t start = 0; !key.path.empty();) {
            size_t bar = key.path.find(L'\\', start);
            if (start > 0)
                path += '\\';
            path += Escape(ToUtf8(key.path.substr(start, bar == std::wstring::npos ? std::wstring::npos : bar - start)).value_or(""));
            if (bar == std::wstring::npos)
                break;
            start = bar + 1;
        }
        t += "[" + path + "]\r\n";
        for (const auto& v : key.values) {
            t += Escape(ToUtf8(v.name).value_or("")) + "=";
            if (v.type == REG_DWORD) {
                DWORD d = 0;
                memcpy(&d, v.data.data(), sizeof(d));
                char number[16];
                snprintf(number, sizeof(number), "%08lx", static_cast<unsigned long>(d));
                t += std::string("dword:") + number;
            } else if (v.type == REG_SZ) {
                t += "sz:" + Escape(ToUtf8(TextOf(v)).value_or(""));
            } else if (v.type == REG_MULTI_SZ) {
                // The L'\0' between two texts comes out as %00
                t += "multi:" + Escape(ToUtf8(TextOf(v)).value_or(""));
            } else {
                t += "binary:";
                for (BYTE b : v.data) {
                    t += kHex[b >> 4];
                    t += kHex[b & 15];
                }
            }
            t += "\r\n";
        }
    }
    t += kEnd + std::to_string(contents.keys.size()) + (contents.keys.size() == 1 ? " key, " : " keys, ")
        + std::to_string(contents.values) + (contents.values == 1 ? " value\r\n" : " values\r\n");
    return t;
}

/// Writes `text` to a new file in the folder of `path` (a full path), and only once all of it is
/// on the disk puts that file in the place of `path`: a failed write leaves the file that was
/// there as it was, and no file of its own behind. Only where no new file can be made in that
/// folder (its path too long for a temporary name, or a folder that lets its files be rewritten
/// but no file be added) is `path` itself written, as it was before there was a temporary file.
bool WriteWhole(const std::wstring& path, const std::string& text)
{
    size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring::npos)
        return false;
    auto write = [&](const wchar_t* name) {
        HANDLE file = CreateFileW(name, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        DWORD written = 0;
        bool ok = WriteFile(file, text.data(), DWORD(text.size()), &written, nullptr) && written == text.size() && FlushFileBuffers(file);
        return CloseHandle(file) && ok;
    };
    wchar_t temp[MAX_PATH] = {};
    if (!GetTempFileNameW(path.substr(0, slash + 1).c_str(), L"lsw", 0, temp))
        return write(path.c_str());
    bool ok = write(temp) && MoveFileExW(temp, path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok)
        DeleteFileW(temp);
    return ok;
}

//---------------------------------------------------------------------------
// Import

std::optional<std::string> ReadWhole(const std::wstring& path, Problem& problem)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        problem = kCantOpen;
        return std::nullopt;
    }
    std::optional<std::string> text;
    LARGE_INTEGER size {};
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileSizeEx(file, &size) || size.QuadPart < 0) {
        problem = kCantOpen;
    } else if (size.QuadPart > LONGLONG(kMaxFileBytes)) {
        problem = kTooBig;
    } else {
        std::string bytes(size_t(size.QuadPart), 0);
        DWORD read = 0;
        if (ReadFile(file, bytes.data(), DWORD(bytes.size()), &read, nullptr) && read == bytes.size())
            text = std::move(bytes);
        else
            problem = kCantOpen;
    }
    CloseHandle(file);
    return text;
}

Problem BadLine(size_t line)
{
    const wchar_t* text = TLater(L"Line %1 of that file isn't in the Lightswitch format."); // lang: %1 is the line's number
    return { lang::Fill(T(text), { std::to_wstring(line) }), lang::Fill(text, { std::to_wstring(line) }) };
}

/// The first line: the program's name and a format this version reads, which goes to `format`
bool CheckHeader(std::string_view line, int& format, Problem& problem)
{
    std::string_view header = kHeader;
    std::string_view version = line.substr(std::min(line.size(), header.size()));
    if (line.substr(0, header.size()) != header || version.empty() || version.size() > 4) {
        problem = kNotOurs;
        return false;
    }
    int number = 0;
    for (char c : version) {
        if (c < '0' || c > '9') {
            problem = kNotOurs;
            return false;
        }
        number = number * 10 + (c - '0');
    }
    if (number > kFormat) {
        problem = kNewer;
        return false;
    }
    if (number < 1) {
        problem = kNotOurs;
        return false;
    }
    format = number;
    return true;
}

/// "[path]": the key's path below the settings key, or nothing when it isn't one
std::optional<std::wstring> ParseKeyLine(std::string_view line)
{
    if (line.size() < 2 || line.back() != ']')
        return std::nullopt;
    std::string_view inside = line.substr(1, line.size() - 2);
    std::wstring path;
    size_t depth = 0;
    while (!inside.empty()) {
        size_t bar = inside.find('\\');
        std::optional<std::wstring> part = DecodeText(inside.substr(0, bar));
        if (!part || !ValidKeyPart(*part) || ++depth > kMaxDepth)
            return std::nullopt;
        path += path.empty() ? *part : L"\\" + *part;
        if (bar == std::string_view::npos)
            break;
        inside = inside.substr(bar + 1);
        if (inside.empty())
            return std::nullopt; // a trailing "\"
    }
    return path;
}

/// "name=type:data", or nothing when it isn't one
std::optional<Value> ParseValueLine(std::string_view line)
{
    size_t equals = line.find('=');
    if (equals == std::string_view::npos)
        return std::nullopt;
    std::string_view rest = line.substr(equals + 1);
    size_t colon = rest.find(':');
    if (colon == std::string_view::npos)
        return std::nullopt;
    std::string_view type = rest.substr(0, colon), data = rest.substr(colon + 1);

    Value v;
    std::optional<std::wstring> name = DecodeText(line.substr(0, equals));
    if (!name || name->size() > kMaxNameChars)
        return std::nullopt;
    v.name = std::move(*name);

    auto hex_bytes = [&v](std::string_view digits) {
        if (digits.size() % 2 || digits.size() / 2 > kMaxDataBytes)
            return false;
        for (size_t i = 0; i < digits.size(); i += 2) {
            int hi = HexDigit(digits[i]), lo = HexDigit(digits[i + 1]);
            if (hi < 0 || lo < 0)
                return false;
            v.data.push_back(BYTE(hi * 16 + lo));
        }
        return true;
    };
    if (type == "dword") {
        v.type = REG_DWORD;
        if (data.size() != 8 || !hex_bytes(data))
            return std::nullopt;
        // Written as the number: the bytes are the other way round in the registry
        std::swap(v.data[0], v.data[3]);
        std::swap(v.data[1], v.data[2]);
    } else if (type == "sz") {
        v.type = REG_SZ;
        std::optional<std::wstring> text = DecodeText(data);
        if (!text || (text->size() + 1) * sizeof(wchar_t) > kMaxDataBytes)
            return std::nullopt;
        v.data.assign(reinterpret_cast<const BYTE*>(text->data()), reinterpret_cast<const BYTE*>(text->data() + text->size()));
    } else if (type == "multi") {
        v.type = REG_MULTI_SZ;
        std::optional<std::string> bytes = Unescape(data);
        std::optional<std::wstring> list = bytes ? FromUtf8(*bytes) : std::nullopt;
        // No empty text in the list: in the registry an empty one ends it
        if (!list || (!list->empty() && (list->front() == L'\0' || list->back() == L'\0'))
            || list->find(std::wstring_view(L"\0\0", 2)) != std::wstring::npos
            || (list->size() + 2) * sizeof(wchar_t) > kMaxDataBytes)
            return std::nullopt;
        v.data.assign(reinterpret_cast<const BYTE*>(list->data()), reinterpret_cast<const BYTE*>(list->data() + list->size()));
    } else if (type == "binary") {
        v.type = REG_BINARY;
        if (!hex_bytes(data))
            return std::nullopt;
    } else {
        return std::nullopt;
    }
    return v;
}

struct Counts
{
    size_t keys = 0, values = 0;
};

/// "End of the settings: 7 keys, 76 values" ("1 key", "1 value"; earlier builds wrote "1 keys"
/// too), or nothing when it isn't one
std::optional<Counts> ParseEndLine(std::string_view line)
{
    auto number = [&line](size_t& n) {
        size_t digits = 0;
        n = 0;
        while (digits < line.size() && line[digits] >= '0' && line[digits] <= '9' && digits < 9)
            n = n * 10 + size_t(line[digits++] - '0');
        line.remove_prefix(digits);
        return digits > 0;
    };
    auto word = [&line](std::string_view w) {
        if (line.substr(0, w.size()) != w)
            return false;
        line.remove_prefix(w.size());
        return true;
    };
    Counts c;
    if (!word(kEnd) || !number(c.keys) || !(word(" keys, ") || word(" key, ")) || !number(c.values)
        || !(word(" values") || word(" value")) || !line.empty())
        return std::nullopt;
    return c;
}

/// "C:\..." or "C:/..."
bool DrivePath(std::wstring_view path)
{
    return path.size() >= 3 && ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) && path[1] == L':'
        && (path[2] == L'\\' || path[2] == L'/');
}

/// A path that names a file on a drive of this PC ("C:\...", also "\\?\C:\..."), or no path. Not
/// a network share or a device ("\\server\...", "\\?\UNC\...", "\\.\..."), nor a name Windows
/// takes for a device ("C:\nul" is "\\.\nul" to it), nor a drive that Windows reports as a
/// network drive at the time of the import.
bool LocalPath(std::wstring_view path)
{
    if (path.empty())
        return true;
    if (path.starts_with(L"\\\\?\\") && DrivePath(path.substr(4)))
        path.remove_prefix(4);
    if (!DrivePath(path))
        return false;
    std::wstring name(path);
    DWORD size = GetFullPathNameW(name.c_str(), 0, nullptr, nullptr);
    if (size == 0)
        return false;
    std::wstring full(size, L'\0');
    DWORD length = GetFullPathNameW(name.c_str(), size, full.data(), nullptr);
    if (length == 0 || length >= size)
        return false;
    full.resize(length);
    if (!DrivePath(full))
        return false;
    wchar_t root[] = { full[0], L':', L'\\', L'\0' };
    return GetDriveTypeW(root) != DRIVE_REMOTE;
}

/// A path from a file as a message may show it: control characters, line and paragraph breaks
/// and text direction marks replaced, and at most 100 characters
std::wstring Shown(std::wstring_view path)
{
    constexpr size_t kMost = 100;
    size_t take = std::min(path.size(), kMost);
    if (take < path.size() && IS_HIGH_SURROGATE(path[take - 1]))
        take--; // not half a character
    std::wstring shown;
    for (wchar_t c : path.substr(0, take)) {
        bool odd = c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0x200E || c == 0x200F || (c >= 0x2028 && c <= 0x202E)
            || (c >= 0x2066 && c <= 0x2069);
        shown += odd ? L'\xFFFD' : c;
    }
    if (take < path.size())
        shown += L'…';
    return shown;
}

bool IsPicture(const std::wstring& key, const Value& v)
{
    for (const auto& picture : kPictures)
        if (SameText(key, picture[0]) && SameText(v.name, picture[1]))
            return true;
    return false;
}

std::optional<Contents> Parse(std::string_view text, Problem& problem)
{
    if (text.substr(0, 3) == "\xEF\xBB\xBF")
        text.remove_prefix(3); // a byte order mark, as some editors add
    Contents contents;
    std::set<std::wstring, NoCase> names; // of the values of the key read now
    std::optional<Counts> counted; // by the end line
    int format = 0;
    size_t number = 0;
    size_t listed = 0; // values in the file, those left out too
    while (!text.empty()) {
        size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        number++;
        if (number == 1) {
            if (!CheckHeader(line, format, problem))
                return std::nullopt;
            continue;
        }
        if (line.empty())
            continue;
        if (counted) {
            problem = BadLine(number); // nothing after the last line
            return std::nullopt;
        }
        if (line.starts_with(kEnd)) {
            counted = ParseEndLine(line);
            if (!counted) {
                problem = BadLine(number);
                return std::nullopt;
            }
            continue;
        }
        if (line.front() == '[') {
            std::optional<std::wstring> path = ParseKeyLine(line);
            if (!path) {
                problem = BadLine(number);
                return std::nullopt;
            }
            for (const auto& key : contents.keys)
                if (SameText(key.path, *path)) {
                    problem = BadLine(number);
                    return std::nullopt;
                }
            if (contents.keys.size() >= kMaxKeys) {
                problem = kTooMany;
                return std::nullopt;
            }
            contents.keys.push_back({ std::move(*path), {} });
            names.clear();
            continue;
        }
        std::optional<Value> value = contents.keys.empty() ? std::nullopt : ParseValueLine(line);
        if (!value) {
            problem = BadLine(number);
            return std::nullopt;
        }
        if (!names.insert(value->name).second) {
            problem = BadLine(number);
            return std::nullopt;
        }
        if (listed >= kMaxValues) {
            problem = kTooMany;
            return std::nullopt;
        }
        listed++;
        // Counted by the end line all the same, but not taken
        if (IsNotMoved(contents.keys.back().path))
            continue;
        if (value->type == REG_SZ && IsPicture(contents.keys.back().path, *value) && !LocalPath(TextOf(*value))) {
            contents.pictures_left_out.push_back(TextOf(*value));
            continue;
        }
        contents.keys.back().values.push_back(std::move(*value));
        contents.values++;
    }
    if (number == 0) {
        problem = kNotOurs;
        return std::nullopt;
    }
    if (!counted && format >= kFirstFormatWithEnd) {
        problem = kNoEnd;
        return std::nullopt;
    }
    if (counted && (counted->keys != contents.keys.size() || counted->values != listed)) {
        // lang: %1 and %3 are "3 keys", %2 and %4 are "20 values"
        const wchar_t* text = TLater(L"That file is incomplete or was edited: its last line lists %1 and %2, but it contains %3 and %4.");
        const wchar_t* keys = TLater(L"%1 key|%1 keys");         // lang: a part of a settings file: a group of settings, "3 keys"
        const wchar_t* values = TLater(L"%1 value|%1 values"); // lang: a part of a settings file: one setting, "20 values"
        auto shown = [](const wchar_t* forms, size_t n) { return lang::Fill(lang::Counted(forms, static_cast<long long>(n)).c_str(), { std::to_wstring(n) }); };
        auto logged = [](const wchar_t* forms, size_t n) { return lang::Fill(lang::Form(forms, n == 1 ? 0 : 1).c_str(), { std::to_wstring(n) }); };
        problem = { lang::Fill(T(text), { shown(keys, counted->keys), shown(values, counted->values), shown(keys, contents.keys.size()),
                                          shown(values, listed) }),
                    lang::Fill(text, { logged(keys, counted->keys), logged(values, counted->values), logged(keys, contents.keys.size()),
                                       logged(values, listed) }) };
        return std::nullopt;
    }
    std::erase_if(contents.keys, [](const Key& key) { return IsNotMoved(key.path); });
    return contents;
}

std::optional<Contents> Load(const std::wstring& path, Problem& problem)
{
    std::optional<std::string> text = ReadWhole(path, problem);
    if (!text)
        return std::nullopt;
    return Parse(*text, problem);
}

/// Deletes every value and subkey of the key at `path` (open as `key`) but the keys that stay on
/// this PC
bool Clear(HKEY key, const std::wstring& path)
{
    bool ok = true;
    std::vector<wchar_t> name(16384);
    for (;;) {
        DWORD name_len = DWORD(name.size());
        LSTATUS status = RegEnumValueW(key, 0, name.data(), &name_len, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status != ERROR_SUCCESS || RegDeleteValueW(key, std::wstring(name.data(), name_len).c_str()) != ERROR_SUCCESS) {
            ok = false;
            break;
        }
    }
    // The names first: a key's subkeys are numbered afresh as they go
    std::vector<std::wstring> children;
    for (DWORD i = 0;; i++) {
        DWORD name_len = DWORD(name.size());
        if (RegEnumKeyExW(key, i, name.data(), &name_len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        children.emplace_back(name.data(), name_len);
    }
    for (const auto& child : children) {
        std::wstring child_path = path.empty() ? child : path + L"\\" + child;
        if (IsNotMoved(child_path))
            continue;
        if (HoldsNotMoved(child_path)) {
            HKEY sub = nullptr;
            if (RegOpenKeyExW(key, child.c_str(), 0, KEY_READ | KEY_WRITE | DELETE, &sub) != ERROR_SUCCESS) {
                ok = false;
                continue;
            }
            ok = Clear(sub, child_path) && ok;
            RegCloseKey(sub);
        } else if (RegDeleteTreeW(key, child.c_str()) != ERROR_SUCCESS) {
            ok = false;
        }
    }
    return ok;
}

/// Makes room for a new kBeforeImport: an earlier one with other settings in it gets another name
bool KeepEarlier(const std::wstring& path, const std::string& next)
{
    WIN32_FILE_ATTRIBUTE_DATA file {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &file))
        return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND;
    Problem problem;
    if (const std::optional<std::string> earlier = ReadWhole(path, problem); earlier && *earlier == next)
        return true;
    FILETIME local {};
    SYSTEMTIME at {};
    FileTimeToLocalFileTime(&file.ftLastWriteTime, &local);
    FileTimeToSystemTime(&local, &at);
    wchar_t when[40];
    swprintf(when, 40, L" %04u-%02u-%02u %02u.%02u.%02u", at.wYear, at.wMonth, at.wDay, at.wHour, at.wMinute, at.wSecond);
    const std::wstring base = path.substr(0, path.find_last_of(L'.')) + when;
    for (int n = 1; n < 100; n++)
        if (MoveFileExW(path.c_str(), (base + (n > 1 ? L" (" + std::to_wstring(n) + L")" : L"") + L".txt").c_str(), MOVEFILE_WRITE_THROUGH))
            return true;
        else if (GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS)
            return false;
    return false;
}

bool Store(const Contents& contents)
{
    bool ok = true;
    for (const auto& key : contents.keys) {
        HKEY k = nullptr;
        if (RegCreateKeyExW(settings::UserHive(), FullPath(key.path).c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr)
            != ERROR_SUCCESS) {
            ok = false;
            continue;
        }
        for (const auto& v : key.values) {
            std::vector<BYTE> bytes = v.data;
            if (v.type == REG_SZ)
                bytes.insert(bytes.end(), sizeof(wchar_t), 0); // the terminator
            if (v.type == REG_MULTI_SZ) {
                // The last text's end and the list's end; an empty list is the list's end alone
                if (!bytes.empty())
                    bytes.insert(bytes.end(), sizeof(wchar_t), 0);
                bytes.insert(bytes.end(), sizeof(wchar_t), 0);
            }
            if (RegSetValueExW(k, v.name.c_str(), 0, v.type, bytes.data(), DWORD(bytes.size())) != ERROR_SUCCESS)
                ok = false;
        }
        RegCloseKey(k);
    }
    return ok;
}

/// The stored settings become exactly the file's (with this PC's Razer cache and network
/// measurements kept)
bool Replace(const Contents& contents)
{
    HKEY root = nullptr;
    if (RegCreateKeyExW(settings::UserHive(), app_ids::settings_key, 0, nullptr, 0, KEY_READ | KEY_WRITE | DELETE, nullptr, &root,
                        nullptr)
        != ERROR_SUCCESS)
        return false;
    bool cleared = Clear(root, L"");
    const bool stored = Store(contents);
    RegFlushKey(root); // (on the disk before anybody says that it is)
    RegCloseKey(root);
    return stored && cleared;
}

/// The kinds of file, for Windows' dialogs
std::wstring FileKinds()
{
    // lang: a kind of file, in Windows' dialog
    return std::wstring(T(L"Text files (*.txt)")) + L'\0' + L"*.txt" + L'\0' + T(L"All files") + L'\0' + L"*.*" + L'\0';
}

int Tell(HWND owner, const std::wstring& text, const wchar_t* title, UINT flags)
{
    if (say)
        return say(owner, T(title), text, (flags & MB_OKCANCEL) != 0) ? IDOK : IDCANCEL;
    modal::Scope scope;
    return MessageBoxW(owner, text.c_str(), T(title), flags | MB_SETFOREGROUND);
}

} // namespace

bool (*say)(HWND owner, const std::wstring& caption, const std::wstring& text, bool question) = nullptr;

void Export(HWND owner)
{
    wchar_t file[1024] = L"Lightswitch settings.txt";
    const std::wstring kinds = FileKinds();
    OPENFILENAMEW ofn {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = kinds.c_str();
    ofn.lpstrFile = file;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = T(L"Export settings");
    ofn.lpstrDefExt = L"txt";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    {
        modal::Scope picker_loop;
        if (!GetSaveFileNameW(&ofn))
            return;
    }
    Walk walk = ReadSettings();
    std::string text = Text(walk.contents);
    bool written = text.size() <= kMaxFileBytes && WriteWhole(file, text);
    hdrlog::Write("Settings: export %s, %zu keys and %zu values (%zu left out)", written ? "written" : "failed",
                  walk.contents.keys.size(), walk.contents.values, walk.left_out);
    if (!written) {
        Tell(owner, T(L"The settings could not be written to that file."), kExportTitle, MB_OK | MB_ICONWARNING);
        return;
    }
    std::wstring name = file + ofn.nFileOffset;
    // Only values Lightswitch never writes itself can be left out (another type, or past a cap)
    std::wstring left_out;
    if (walk.left_out)
        left_out = L"\n\n"
            + TN(L"%1 item not created by Lightswitch was left out.|%1 items not created by Lightswitch were left out.", // lang: settings
                 static_cast<long long>(walk.left_out));
    // The lights are in the file, what lets Lightswitch control them isn't: said where there are any
    HKEY keys = nullptr;
    if (RegOpenKeyExW(settings::UserHive(), FullPath(L"Lighting\\SmartKeys").c_str(), 0, KEY_READ, &keys) == ERROR_SUCCESS) {
        DWORD count = 0;
        if (RegQueryInfoKeyW(keys, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &count, nullptr, nullptr, nullptr, nullptr)
                == ERROR_SUCCESS
            && count)
            left_out += std::wstring(L"\n\n")
                + T(L"The keys of your Hue and Nanoleaf lights aren’t in the file, because anyone who has them could control the lights. "
                    L"On another PC, pair them again under Smart lights.");
        RegCloseKey(keys);
    }
    Tell(owner,
         // lang: %1 is a file's name; "Import settings…" as in the menu
         lang::Fill(T(L"Settings saved to “%1”.\n\nTo restore them after a reinstall or on another PC, choose Import settings… and select "
                      L"this file."),
                    { name })
             + left_out,
         kExportTitle, MB_OK | MB_ICONINFORMATION);
}

bool Import(HWND owner)
{
    wchar_t file[1024] = {};
    const std::wstring kinds = FileKinds();
    OPENFILENAMEW ofn {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = kinds.c_str();
    ofn.lpstrFile = file;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = T(L"Import settings");
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    {
        modal::Scope picker_loop;
        if (!GetOpenFileNameW(&ofn))
            return false;
    }
    // Checked here so a bad file is reported at once; the new copy checks it again before writing
    Problem problem;
    std::optional<Contents> contents = Load(file, problem);
    if (!contents) {
        hdrlog::Write("Settings: import refused: %ls", problem.logged.c_str());
        Tell(owner, problem.shown, kImportTitle, MB_OK | MB_ICONWARNING);
        return false;
    }
    std::wstring name = file + ofn.nFileOffset;
    std::wstring left_out;
    for (const std::wstring& picture : contents->pictures_left_out)
        left_out += L"\n\n"
            + lang::Fill(T(L"The picture “%1” isn't on a drive in this PC, so it will be skipped. You can choose it again after importing."),
                         { Shown(picture) });
    if (Tell(owner,
             lang::Fill(T(L"Replace the current settings with the ones in “%1”?"), { name }) + left_out + L"\n\n" // lang: %1 is a file's name
                 + T(L"Lightswitch will restart to apply them."), // lang: "them" are the settings
             kImportTitle, MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2)
        != IDOK)
        return false;

    std::wstring exe = settings::ExePath();
    std::wstring folder = exe.substr(0, exe.find_last_of(L'\\'));
    std::wstring args = L"--import-settings " + std::to_wstring(GetCurrentProcessId()) + L" \"" + file + L"\"";
    if (!shell_run::OpenAsUser(exe, args, folder)) {
        hdrlog::Write("Settings: import checked, but the new copy could not be started");
        Tell(owner, T(L"Lightswitch could not restart, so the settings were not imported."), kImportTitle, MB_OK | MB_ICONWARNING);
        return false;
    }
    hdrlog::Write("Settings: import checked (%zu keys, %zu values, %zu pictures not on this PC left out); restarting to write it",
                  contents->keys.size(), contents->values, contents->pictures_left_out.size());
    return true;
}

void WaitForOldCopy(DWORD pid)
{
    if (!pid || pid == GetCurrentProcessId())
        return;
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!process)
        return; // ended already
    // It gives itself 6 s to hand the devices back before it ends regardless (Controller::Quit)
    if (WaitForSingleObject(process, 15000) != WAIT_OBJECT_0)
        hdrlog::Write("Settings: the old copy (pid %lu) has not ended in 15 s", static_cast<unsigned long>(pid));
    CloseHandle(process);
}

void ImportAtStart(const std::wstring& file)
{
    Problem problem;
    std::optional<Contents> contents = Load(file, problem);
    if (!contents) {
        hdrlog::Write("Settings: import refused: %ls", problem.logged.c_str());
        Tell(nullptr, problem.shown, kImportTitle, MB_OK | MB_ICONWARNING);
        return;
    }
    /* What is replaced is kept: written to a file beside the log first, and held here to be put
     * back when the import cannot be stored whole */
    Walk before = ReadSettings();
    std::string before_text = Text(before.contents);
    std::wstring backup = hdrlog::Folder() + L"\\" + kBeforeImport;
    bool saved = backup.size() > 2 && backup[1] == L':' && before_text.size() <= kMaxFileBytes && KeepEarlier(backup, before_text)
        && WriteWhole(backup, before_text);
    hdrlog::Write("Settings: the settings before the import (%zu keys, %zu values) %s", before.contents.keys.size(),
                  before.contents.values, saved ? "are saved beside the log" : "could not be saved to a file");
    // (cut off from here on, by a power cut say, the next start puts back what was there)
    const std::wstring under_way = hdrlog::Folder() + L"\\" + kImporting;
    if (saved)
        WriteWhole(under_way, "The settings are being replaced; those from before are in the file beside this one.\r\n");
    bool ok = Replace(*contents);
    hdrlog::Write("Settings: imported %zu keys and %zu values (%zu pictures not on this PC left out)%s", contents->keys.size(),
                  contents->values, contents->pictures_left_out.size(), ok ? "" : "; some could not be written");
    if (ok) {
        DeleteFileW(under_way.c_str());
        if (!saved)
            Tell(nullptr,
                 lang::Fill(T(L"The settings were imported, but your previous settings couldn't be backed up to “%1”."), { backup }), // lang: %1 is a file
                 kImportTitle, MB_OK | MB_ICONWARNING);
        return;
    }
    bool restored = Replace(before.contents);
    DeleteFileW(under_way.c_str());
    hdrlog::Write("Settings: the settings before the import %s", restored ? "are put back" : "could not all be put back");
    std::wstring text = restored ? T(L"Some settings couldn't be saved, so your previous settings were restored.")
                                 : T(L"Some settings couldn't be saved, and your previous settings couldn't be fully restored. "
                                     L"Some settings may be back to their defaults.");
    // lang: %1 is a file; "Import settings…" as in the menu
    text += L"\n\n"
        + lang::Fill(saved ? T(L"A backup of your previous settings is in “%1”. Use Import settings… to restore it.")
                           : T(L"Your previous settings couldn't be backed up to “%1”."),
                     { backup });
    Tell(nullptr, text, kImportTitle, MB_OK | MB_ICONWARNING);
}

void FinishImport()
{
    const std::wstring under_way = hdrlog::Folder() + L"\\" + kImporting, backup = hdrlog::Folder() + L"\\" + kBeforeImport;
    if (GetFileAttributesW(under_way.c_str()) == INVALID_FILE_ATTRIBUTES)
        return;
    Problem problem;
    const std::optional<Contents> before = Load(backup, problem);
    const bool restored = before && Replace(*before);
    DeleteFileW(under_way.c_str()); // (tried once: the file stays, for another try by hand)
    hdrlog::Write("Settings: an import was cut off; the settings from before it %s", restored ? "are put back" : "could not all be put back");
    Tell(nullptr,
         restored ? T(L"The last import of settings was interrupted, so your previous settings were restored.")
                  // lang: %1 is a file; "Import settings…" as in the menu
                  : lang::Fill(T(L"The last import of settings was interrupted, and your previous settings couldn't be fully restored. They are in "
                                 L"“%1”. Use Import settings… to restore them."),
                               { backup }),
         kImportTitle, MB_OK | MB_ICONWARNING);
}

void ImportNotDone()
{
    hdrlog::Write("Settings: another copy is running; nothing imported");
    Tell(nullptr, T(L"Another copy of Lightswitch is still running, so the settings were not imported."), kImportTitle,
         MB_OK | MB_ICONWARNING);
}

} // namespace settings_file
