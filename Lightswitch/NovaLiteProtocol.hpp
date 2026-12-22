// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

/*
 * The lines Nova Lite (a controller app for SteelSeries Arctis Nova Pro headsets) exchanges over
 * its volume pipe: one flat JSON object per line, UTF-8. Kept apart from the pipe so it can be
 * tested on its own.
 */

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cwctype>
#include <map>
#include <optional>
#include <string>

namespace nova
{

/// Nova Lite's latest report: whether it sets this endpoint's volume, and that volume
struct Report
{
    bool active = false;
    std::string endpoint; ///< IMMDevice::GetId(), maybe with a prefix (UTF-8)
    int percent = 0;
    bool muted = false;
};

/// The headset itself, as Nova Lite reads it from the base station ("headset" lines). What it
/// hasn't read yet is left out.
struct Headset
{
    bool station = false;                 ///< the base station is on USB
    std::optional<bool> on;               ///< the headset is on and linked to it
    std::optional<int> battery;           ///< 0-100
    std::optional<bool> charging;
    std::optional<int> spare;             ///< the spare battery in the station, 0-100
    bool spare_empty = false;             ///< ... said to be out of its slot
    std::optional<std::string> anc;       ///< "off", "transparency" or "anc"
    std::optional<int> transparency;      ///< 1-10
    std::optional<int> sidetone;          ///< 0 (off) to 3
    std::optional<int> mic_volume;        ///< 1-10
    std::optional<bool> mic_muted;
    bool operator==(const Headset&) const = default;
};

/// Whether an endpoint's device path is a SteelSeries USB device's ("{1}.USB\VID_1038&PID_..."),
/// the only kind Nova Lite runs. A path that couldn't be read may be one.
inline bool SteelSeries(std::wstring path)
{
    for (wchar_t& c : path)
        c = wchar_t(std::towupper(c));
    return path.empty() || path.find(L"VID_1038") != std::wstring::npos;
}

/// One value of a flat JSON object
struct Value
{
    enum class Kind { String, Number, Bool, Null } kind = Kind::Null;
    std::string text;
    double number = 0;
    bool flag = false;
};

namespace detail
{

inline void Skip(const std::string& s, size_t& i)
{
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n'))
        ++i;
}

inline void Utf8(std::string& out, uint32_t c)
{
    if (c < 0x80) {
        out += char(c);
    } else if (c < 0x800) {
        out += char(0xC0 | (c >> 6));
        out += char(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += char(0xE0 | (c >> 12));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    } else {
        out += char(0xF0 | (c >> 18));
        out += char(0x80 | ((c >> 12) & 0x3F));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    }
}

inline bool Hex4(const std::string& s, size_t i, uint32_t& c)
{
    if (i + 4 > s.size())
        return false;
    c = 0;
    for (size_t k = i; k < i + 4; ++k) {
        char h = s[k];
        c <<= 4;
        if (h >= '0' && h <= '9')
            c |= uint32_t(h - '0');
        else if (h >= 'a' && h <= 'f')
            c |= uint32_t(h - 'a' + 10);
        else if (h >= 'A' && h <= 'F')
            c |= uint32_t(h - 'A' + 10);
        else
            return false;
    }
    return true;
}

/// A string starting at the quote at s[i]; i ends past the closing quote
inline bool String(const std::string& s, size_t& i, std::string& out)
{
    if (i >= s.size() || s[i] != '"')
        return false;
    ++i;
    out.clear();
    while (i < s.size()) {
        char ch = s[i++];
        if (ch == '"')
            return true;
        if (ch != '\\') {
            out += ch;
            continue;
        }
        if (i >= s.size())
            return false;
        char e = s[i++];
        switch (e) {
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        case '/': out += '/'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
            uint32_t c = 0;
            if (!Hex4(s, i, c))
                return false;
            i += 4;
            // A surrogate pair
            if (c >= 0xD800 && c < 0xDC00 && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                uint32_t low = 0;
                if (Hex4(s, i + 2, low) && low >= 0xDC00 && low < 0xE000) {
                    c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                    i += 6;
                }
            }
            Utf8(out, c);
            break;
        }
        default: return false;
        }
    }
    return false;
}

} // namespace detail

/// A flat JSON object's members (nested objects and arrays are not read: nullopt)
inline std::optional<std::map<std::string, Value>> ParseObject(const std::string& line)
{
    using namespace detail;
    std::map<std::string, Value> members;
    size_t i = 0;
    Skip(line, i);
    if (i >= line.size() || line[i] != '{')
        return std::nullopt;
    ++i;
    Skip(line, i);
    if (i < line.size() && line[i] == '}')
        return members;
    while (i < line.size()) {
        std::string key;
        Skip(line, i);
        if (!String(line, i, key))
            return std::nullopt;
        Skip(line, i);
        if (i >= line.size() || line[i] != ':')
            return std::nullopt;
        ++i;
        Skip(line, i);
        if (i >= line.size())
            return std::nullopt;
        Value v;
        char c = line[i];
        if (c == '"') {
            v.kind = Value::Kind::String;
            if (!String(line, i, v.text))
                return std::nullopt;
        } else if (line.compare(i, 4, "true") == 0) {
            v.kind = Value::Kind::Bool;
            v.flag = true;
            i += 4;
        } else if (line.compare(i, 5, "false") == 0) {
            v.kind = Value::Kind::Bool;
            i += 5;
        } else if (line.compare(i, 4, "null") == 0) {
            i += 4;
        } else if (c == '-' || (c >= '0' && c <= '9')) {
            size_t start = i;
            while (i < line.size() && (std::isdigit(static_cast<unsigned char>(line[i])) || line[i] == '-' ||
                                       line[i] == '+' || line[i] == '.' || line[i] == 'e' || line[i] == 'E'))
                ++i;
            try {
                v.number = std::stod(line.substr(start, i - start));
            } catch (...) {
                return std::nullopt;
            }
            v.kind = Value::Kind::Number;
        } else {
            return std::nullopt; // (a nested object or array)
        }
        members[key] = std::move(v);
        Skip(line, i);
        if (i < line.size() && line[i] == ',') {
            ++i;
            continue;
        }
        if (i < line.size() && line[i] == '}')
            return members;
        return std::nullopt;
    }
    return std::nullopt;
}

/// A "state" line as a report; nullopt for any other line or one that can't be read
inline std::optional<Report> ParseState(const std::string& line)
{
    auto members = ParseObject(line);
    if (!members)
        return std::nullopt;
    auto get = [&](const char* name, Value::Kind kind) -> const Value* {
        auto it = members->find(name);
        return it != members->end() && it->second.kind == kind ? &it->second : nullptr;
    };
    const Value* type = get("type", Value::Kind::String);
    if (!type || type->text != "state")
        return std::nullopt;
    Report r;
    if (const Value* v = get("active", Value::Kind::Bool))
        r.active = v->flag;
    if (const Value* v = get("endpointId", Value::Kind::String))
        r.endpoint = v->text;
    const Value* percent = get("percent", Value::Kind::Number);
    if (!percent)
        return std::nullopt;
    r.percent = std::clamp(int(percent->number + 0.5), 0, 100);
    if (const Value* v = get("muted", Value::Kind::Bool))
        r.muted = v->flag;
    return r;
}

/// A "headset" line; nullopt for any other line
inline std::optional<Headset> ParseHeadset(const std::string& line)
{
    auto members = ParseObject(line);
    if (!members)
        return std::nullopt;
    auto get = [&](const char* name, Value::Kind kind) -> const Value* {
        auto it = members->find(name);
        return it != members->end() && it->second.kind == kind ? &it->second : nullptr;
    };
    const Value* type = get("type", Value::Kind::String);
    if (!type || type->text != "headset")
        return std::nullopt;
    auto number = [&](const char* name, int lo, int hi) -> std::optional<int> {
        if (const Value* v = get(name, Value::Kind::Number))
            return std::clamp(int(v->number + (v->number < 0 ? -0.5 : 0.5)), lo, hi);
        return std::nullopt;
    };
    auto flag = [&](const char* name) -> std::optional<bool> {
        if (const Value* v = get(name, Value::Kind::Bool))
            return v->flag;
        return std::nullopt;
    };
    Headset h;
    h.station = flag("station").value_or(false);
    if (!h.station)
        return h;
    h.on = flag("headsetOn");
    h.battery = number("battery", 0, 100);
    h.charging = flag("charging");
    h.spare = number("spare", 0, 100);
    h.spare_empty = get("spare", Value::Kind::Null) != nullptr;
    if (const Value* v = get("anc", Value::Kind::String); v && (v->text == "off" || v->text == "transparency" || v->text == "anc"))
        h.anc = v->text;
    h.transparency = number("transparency", 1, 10);
    h.sidetone = number("sidetone", 0, 3);
    h.mic_volume = number("micVolume", 1, 10);
    h.mic_muted = flag("micMuted");
    return h;
}

/// The part of an endpoint id that names it ("{0.0.0.00000000}.{guid}"), lower-cased: some APIs
/// put "SWD\MMDEVAPI\" in front of it
inline std::string EndpointKey(const std::string& id)
{
    size_t at = id.rfind("{0.");
    std::string key = at == std::string::npos ? id : id.substr(at);
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return key;
}

inline bool SameEndpoint(const std::string& a, const std::string& b)
{
    return !a.empty() && !b.empty() && EndpointKey(a) == EndpointKey(b);
}

/// What an arrow key adds to a volume. The base station has 56 steps, so a change of 1 % can
/// round back to the step it is on and never move; 2 % always moves.
inline int KeyStep(bool nova_lite, int delta)
{
    return nova_lite && (delta == 1 || delta == -1) ? delta * 2 : delta;
}

// The commands, each a line
inline std::string SetLine(int percent)
{
    return "{\"type\":\"set\",\"percent\":" + std::to_string(std::clamp(percent, 0, 100)) + "}\n";
}

inline std::string GetLine()
{
    return "{\"type\":\"get\"}\n";
}

/// Noise control: "off", "transparency" or "anc" (anything else: empty, nothing to send)
inline std::string SetAncLine(const std::string& mode)
{
    if (mode != "off" && mode != "transparency" && mode != "anc")
        return {};
    return "{\"type\":\"setAnc\",\"mode\":\"" + mode + "\"}\n";
}

inline std::string SetSidetoneLine(int level)
{
    return "{\"type\":\"setSidetone\",\"level\":" + std::to_string(std::clamp(level, 0, 3)) + "}\n";
}

} // namespace nova
