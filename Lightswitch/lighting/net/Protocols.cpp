// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Protocols.hpp"

#include "Json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>

namespace net {

using json::Quote;
using json::Value;

const char* KindId(Kind kind)
{
    switch (kind) {
    case Kind::Wled: return "wled";
    case Kind::Hue: return "hue";
    case Kind::Nanoleaf: return "nanoleaf";
    case Kind::Govee: return "govee";
    }
    return "";
}

const wchar_t* KindName(Kind kind)
{
    switch (kind) {
    case Kind::Wled: return L"WLED";
    case Kind::Hue: return L"Philips Hue";
    case Kind::Nanoleaf: return L"Nanoleaf";
    case Kind::Govee: return L"Govee";
    }
    return L"";
}

std::optional<Kind> KindFromId(std::string_view id)
{
    for (int k = 0; k < kKinds; k++)
        if (id == KindId(Kind(k)))
            return Kind(k);
    return std::nullopt;
}

//---------------------------------------------------------------------------------------------
// Addresses

bool PrivateAddress(uint32_t ip, bool loopback)
{
    if (loopback && ip >> 24 == 127)
        return true;
    if (ip >> 16 == 0xA9FE) // (its first and last 256 addresses are reserved)
        return (ip >> 8 & 0xFF) != 0 && (ip >> 8 & 0xFF) != 255;
    // (not a whole network's own number or its broadcast address, in the usual sizes)
    if ((ip & 0xFF) == 0 || (ip & 0xFF) == 255)
        return false;
    return ip >> 24 == 10 || ip >> 20 == 0xAC1 || ip >> 16 == 0xC0A8;
}

std::optional<uint32_t> ReadAddress(std::string_view text, bool loopback)
{
    uint32_t ip = 0;
    const char *p = text.data(), *end = p + text.size();
    for (int part = 0; part < 4; part++) {
        if (part && (p == end || *p++ != '.'))
            return std::nullopt;
        unsigned v = 0;
        auto [next, error] = std::from_chars(p, end, v);
        // (no leading zero: some programs take it as octal, so it could mean two addresses)
        if (error != std::errc() || v > 255 || next - p > 3 || (next - p > 1 && *p == '0'))
            return std::nullopt;
        ip = ip << 8 | v;
        p = next;
    }
    return p == end && PrivateAddress(ip, loopback) ? std::optional<uint32_t>(ip) : std::nullopt;
}

std::string AddressText(uint32_t ip)
{
    return std::to_string(ip >> 24) + "." + std::to_string(ip >> 16 & 0xFF) + "." + std::to_string(ip >> 8 & 0xFF) + "."
        + std::to_string(ip & 0xFF);
}

//---------------------------------------------------------------------------------------------
// Texts from the network

std::string CleanId(std::string_view id)
{
    if (id.size() < 4 || id.size() > 64)
        return {};
    std::string out;
    for (char c : id) {
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ':' || c == '-' || c == '.'))
            return {};
        out += c;
    }
    return out;
}

std::wstring CleanName(std::string_view s)
{
    std::wstring out;
    if (!json::ValidUtf8(s))
        return out;
    size_t count = 0;
    for (size_t i = 0; i < s.size() && count < 60;) {
        auto c = uint8_t(s[i]);
        size_t more = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
        uint32_t code = more == 0 ? c : c & (0x3F >> more);
        for (size_t k = 1; k <= more; k++)
            code = code << 6 | (uint8_t(s[i + k]) & 0x3F);
        i += more + 1;
        // Control characters, line separators, and those that turn the text around or are invisible
        bool bad = code < 0x20 || (code >= 0x7F && code < 0xA0) || (code >= 0x200B && code <= 0x200F)
            || (code >= 0x2028 && code <= 0x202E) || (code >= 0x2060 && code <= 0x206F) || code == 0xFEFF
            || (code >= 0xFFF0 && code <= 0xFFFF) || code >= 0xE0000;
        if (bad)
            code = ' ';
        if (code == ' ' && (out.empty() || out.back() == L' '))
            continue;
        if (code < 0x10000) {
            out += wchar_t(code);
        } else {
            out += wchar_t(0xD800 + ((code - 0x10000) >> 10));
            out += wchar_t(0xDC00 + ((code - 0x10000) & 0x3FF));
        }
        count++;
    }
    while (!out.empty() && out.back() == L' ')
        out.pop_back();
    return out;
}

std::string Tag(std::string_view key)
{
    // (a light's one zone, "<key>|light", has its light's: a second hash of the same address would give it away)
    if (key.ends_with("|light"))
        key.remove_suffix(6);
    uint32_t h = 2166136261u;
    for (char c : key)
        h = (h ^ uint8_t(c)) * 16777619u;
    static const char digits[] = "0123456789abcdef";
    h ^= h >> 16;
    std::string out;
    for (int shift = 12; shift >= 0; shift -= 4)
        out += digits[h >> shift & 15];
    return out;
}

//---------------------------------------------------------------------------------------------
// Colors

static unsigned Red(uint32_t rgb) { return rgb >> 16 & 0xFF; }
static unsigned Green(uint32_t rgb) { return rgb >> 8 & 0xFF; }
static unsigned Blue(uint32_t rgb) { return rgb & 0xFF; }

Lamp SplitColor(uint32_t rgb)
{
    unsigned most = std::max({ Red(rgb), Green(rgb), Blue(rgb) });
    if (most == 0)
        return { 0, 0xFFFFFF };
    auto full = [most](unsigned v) { return (v * 255 + most / 2) / most; };
    Lamp lamp;
    lamp.level = std::max(1, int(std::lround(std::sqrt(most / 255.0) * 100)));
    lamp.color = full(Red(rgb)) << 16 | full(Green(rgb)) << 8 | full(Blue(rgb));
    return lamp;
}

static double Cross(Xy a, Xy b, Xy p) { return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x); }

static Xy NearestOn(Xy a, Xy b, Xy p)
{
    double dx = b.x - a.x, dy = b.y - a.y, length = dx * dx + dy * dy;
    double t = length > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / length, 0.0, 1.0) : 0.0;
    return { a.x + t * dx, a.y + t * dy };
}

Xy ColorPoint(uint32_t rgb, const Gamut& g)
{
    auto linear = [](unsigned v) {
        double c = v / 255.0;
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    double r = linear(Red(rgb)), gr = linear(Green(rgb)), b = linear(Blue(rgb));
    double X = 0.4124 * r + 0.3576 * gr + 0.1805 * b;
    double Y = 0.2126 * r + 0.7152 * gr + 0.0722 * b;
    double Z = 0.0193 * r + 0.1192 * gr + 0.9505 * b;
    double sum = X + Y + Z;
    Xy p = sum > 0 ? Xy { X / sum, Y / sum } : Xy { 0.3127, 0.3290 };
    double a = Cross(g.red, g.green, p), c = Cross(g.green, g.blue, p), d = Cross(g.blue, g.red, p);
    if ((a >= 0 && c >= 0 && d >= 0) || (a <= 0 && c <= 0 && d <= 0))
        return p;
    Xy best = p;
    double nearest = 1e9;
    for (Xy q : { NearestOn(g.red, g.green, p), NearestOn(g.green, g.blue, p), NearestOn(g.blue, g.red, p) }) {
        double far = (q.x - p.x) * (q.x - p.x) + (q.y - p.y) * (q.y - p.y);
        if (far < nearest) {
            nearest = far;
            best = q;
        }
    }
    return best;
}

uint32_t Pick(const std::vector<uint32_t>& colors, size_t index, size_t count)
{
    if (colors.empty())
        return 0;
    if (count <= 1 || colors.size() == 1)
        return colors[colors.size() / 2];
    return colors[std::min(colors.size() - 1, (index * (colors.size() - 1) + (count - 1) / 2) / (count - 1))];
}

//---------------------------------------------------------------------------------------------
// JSON pieces

/// A number for JSON, whatever the program's locale
static std::string Num(double v, int decimals = 4)
{
    // (whole numbers put together: see json::Reader::ReadNumber)
    long long scale = 1;
    for (int i = 0; i < decimals; i++)
        scale *= 10;
    long long n = std::isfinite(v) && std::abs(v) < 1e9 ? std::llround(v * double(scale)) : 0;
    std::string part = std::to_string(std::abs(n) % scale);
    return (n < 0 ? "-" : "") + std::to_string(std::abs(n) / scale) + "." + std::string(size_t(decimals) - part.size(), '0') + part;
}

static std::string XyText(Xy p) { return "{\"x\":" + Num(p.x) + ",\"y\":" + Num(p.y) + "}"; }

static std::optional<Xy> ReadXy(const Value& v)
{
    auto x = v["x"].Number(), y = v["y"].Number();
    if (!x || !y || *x < 0 || *x > 1 || *y < 0 || *y > 1)
        return std::nullopt;
    return Xy { *x, *y };
}

static double Percent(const Value& v, double fallback)
{
    auto n = v.Number();
    return n ? std::clamp(*n, 0.0, 100.0) : fallback;
}

/// An effect's name as kept and sent back: a short text without control characters
static std::string EffectName(const Value& v)
{
    const std::string& t = v.Text();
    bool plain = t.size() <= 128 && std::none_of(t.begin(), t.end(), [](char c) { return uint8_t(c) < 0x20 || c == 0x7F; });
    return plain ? t : std::string();
}

std::string WriteKept(const Kept& kept)
{
    const Before& b = kept.before;
    std::string s = std::string("{\"on\":") + (b.on ? "true" : "false") + ",\"level\":" + Num(b.level, 2);
    if (b.xy)
        s += ",\"xy\":" + XyText(*b.xy);
    if (b.white)
        s += ",\"white\":" + std::to_string(*b.white);
    if (!b.points.empty()) {
        s += ",\"points\":[";
        for (size_t i = 0; i < b.points.size(); i++)
            s += (i ? "," : "") + XyText(b.points[i]);
        s += "]";
    }
    if (b.rgb)
        s += ",\"rgb\":" + std::to_string(*b.rgb);
    if (b.hue)
        s += ",\"hue\":" + std::to_string(*b.hue);
    if (b.sat)
        s += ",\"sat\":" + std::to_string(*b.sat);
    if (!b.effect.empty())
        s += ",\"effect\":" + Quote(b.effect);
    return s + ",\"dark\":" + (kept.dark ? "true" : "false") + ",\"when\":" + std::to_string(kept.when) + "}";
}

std::optional<Kept> ReadKept(std::string_view text)
{
    auto v = json::Read(text);
    if (!v || !(*v)["on"].Bool() || !(*v)["when"].Number())
        return std::nullopt;
    Kept k;
    k.before.on = *(*v)["on"].Bool();
    k.before.level = Percent((*v)["level"], 100);
    k.before.xy = ReadXy((*v)["xy"]);
    k.before.white = (*v)["white"].Int(100, 20000);
    for (size_t i = 0; i < std::min<size_t>((*v)["points"].Size(), 16); i++)
        if (auto p = ReadXy((*v)["points"].At(i)))
            k.before.points.push_back(*p);
    if (auto rgb = (*v)["rgb"].Int(0, 0xFFFFFF))
        k.before.rgb = uint32_t(*rgb);
    k.before.hue = (*v)["hue"].Int(0, 360);
    k.before.sat = (*v)["sat"].Int(0, 100);
    k.before.effect = EffectName((*v)["effect"]);
    k.dark = (*v)["dark"].Bool().value_or(false);
    double when = *(*v)["when"].Number();
    k.when = when > 0 && when < 1e12 ? int64_t(when) : 0;
    return k;
}

Before ChooseBefore(const Before& now, const std::optional<Kept>& kept, int64_t time)
{
    if (!kept)
        return now;
    if (kept->dark)
        return now.on ? now : kept->before;
    bool recent = time >= kept->when && time - kept->when < 24 * 3600;
    return now.on && recent ? kept->before : now;
}

//---------------------------------------------------------------------------------------------

namespace wled {

std::optional<Info> ReadInfo(std::string_view answer)
{
    auto v = json::Read(answer);
    if (!v)
        return std::nullopt;
    const Value& i = (*v)["info"].IsObject() ? (*v)["info"] : *v;
    Info info;
    info.id = CleanId(i["mac"].Text());
    auto leds = i["leds"]["count"].Int(1, 65535);
    if (info.id.empty() || !leds || i["ver"].Text().empty())
        return std::nullopt;
    info.name = CleanName(i["name"].Text());
    info.leds = unsigned(*leds);
    auto w = i["leds"]["matrix"]["w"].Int(1, 65535), h = i["leds"]["matrix"]["h"].Int(1, 65535);
    // (only one that adds up: the count is what WLED takes)
    if (w && h && *h > 1 && uint64_t(*w) * uint64_t(*h) == info.leds) {
        info.width = unsigned(*w);
        info.height = unsigned(*h);
    }
    info.udp_port = uint16_t(i["udpport"].Int(1, 65535).value_or(21324));
    info.live = i["live"].Bool().value_or(false);
    info.on = (*v)["state"]["on"].Bool().value_or(true);
    return info;
}

std::vector<std::vector<uint8_t>> Frame(const std::vector<uint32_t>& leds, uint8_t seconds)
{
    constexpr size_t most = 489;
    std::vector<std::vector<uint8_t>> packets;
    for (size_t from = 0; from < leds.size() && from <= 0xFFFF; from += most) {
        size_t n = std::min(most, leds.size() - from);
        std::vector<uint8_t> p { 4, seconds, uint8_t(from >> 8), uint8_t(from) };
        p.reserve(4 + n * 3);
        for (size_t i = 0; i < n; i++) {
            uint32_t c = leds[from + i];
            p.push_back(uint8_t(c >> 16));
            p.push_back(uint8_t(c >> 8));
            p.push_back(uint8_t(c));
        }
        packets.push_back(std::move(p));
    }
    return packets;
}

std::vector<uint8_t> Release() { return { 2, 0 }; }

std::vector<uint32_t> Spread(const std::vector<uint32_t>& colors, const Info& info)
{
    std::vector<uint32_t> out(info.leds);
    size_t across = info.width ? info.width : info.leds;
    for (size_t x = 0; x < across && x < out.size(); x++)
        out[x] = Pick(colors, x, across);
    for (size_t i = across; i < out.size(); i++)
        out[i] = out[i - across];
    return out;
}

} // namespace wled

//---------------------------------------------------------------------------------------------

namespace hue {

std::optional<Bridge> ReadBridge(std::string_view answer)
{
    auto v = json::Read(answer);
    if (!v)
        return std::nullopt;
    Bridge b;
    b.id = CleanId((*v)["bridgeid"].Text());
    if (b.id.size() != 16 || b.id.find_first_not_of("0123456789abcdef") != std::string::npos)
        return std::nullopt;
    b.name = CleanName((*v)["name"].Text());
    return b;
}

std::string PairingRequest() { return "{\"devicetype\":\"lightswitch#pc\"}"; }

std::optional<Pairing> ReadPairing(std::string_view answer)
{
    auto v = json::Read(answer);
    if (!v || !v->IsArray())
        return std::nullopt;
    Pairing p;
    const Value& first = v->At(0);
    const std::string& key = first["success"]["username"].Text();
    // (it goes into a header: letters, digits and the two signs of base64url only)
    if (key.size() >= 8 && key.size() <= 128
        && std::all_of(key.begin(), key.end(), [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
           }))
        p.key = key;
    else if (first["error"]["type"].Int(101, 101))
        p.press_button = true;
    else
        return std::nullopt;
    return p;
}

std::optional<std::vector<Light>> ReadLights(std::string_view answer)
{
    auto v = json::Read(answer);
    if (!v || !(*v)["data"].IsArray())
        return std::nullopt;
    std::vector<Light> lights;
    const Value& data = (*v)["data"];
    for (size_t i = 0; i < data.Size() && lights.size() < 256; i++) {
        const Value& d = data.At(i);
        Light l;
        l.id = CleanId(d["id"].Text());
        if (l.id.empty() || d["type"].Text() != "light" || !d["on"]["on"].Bool())
            continue;
        l.name = CleanName(d["metadata"]["name"].Text());
        l.now.on = *d["on"]["on"].Bool();
        l.now.level = Percent(d["dimming"]["brightness"], 100);
        const Value& color = d["color"];
        if (auto xy = ReadXy(color["xy"])) {
            l.color = true;
            l.now.xy = xy;
            auto r = ReadXy(color["gamut"]["red"]), g = ReadXy(color["gamut"]["green"]), b = ReadXy(color["gamut"]["blue"]);
            if (r && g && b)
                l.gamut = { *r, *g, *b };
        }
        const Value& white = d["color_temperature"];
        l.white = white.IsObject();
        // (while it shows a color, its white is null)
        if (white["mirek_valid"].Bool().value_or(true))
            if (auto mirek = white["mirek"].Int(100, 1000))
                l.now.white = mirek;
        const Value& gradient = d["gradient"];
        l.points = unsigned(gradient["points_capable"].Int(2, 16).value_or(0));
        for (size_t p = 0; l.points && p < std::min<size_t>(gradient["points"].Size(), l.points); p++)
            if (auto xy = ReadXy(gradient["points"].At(p)["color"]["xy"]))
                l.now.points.push_back(*xy);
        std::string effect = EffectName(d["effects"]["status"]);
        if (effect != "no_effect" && effect.find_first_not_of("abcdefghijklmnopqrstuvwxyz_0123456789") == std::string::npos)
            l.now.effect = effect;
        lights.push_back(std::move(l));
    }
    return lights;
}

bool KeyRefused(int status) { return status == 401 || status == 403; }

Shown ToShow(const std::vector<uint32_t>& colors, const Light& light)
{
    Shown shown;
    size_t n = light.points ? light.points : 1;
    uint32_t brightest = 0;
    int level = 0;
    for (size_t i = 0; i < n; i++) {
        Lamp lamp = SplitColor(Pick(colors, i, n));
        if (lamp.level > level) {
            level = lamp.level;
            brightest = lamp.color;
        }
    }
    shown.level = level;
    if (level == 0 || !light.color)
        return shown;
    for (size_t i = 0; i < n; i++) {
        // (a gradient has one brightness: a dark point takes the color of the brightest)
        Lamp lamp = SplitColor(Pick(colors, i, n));
        shown.points.push_back(ColorPoint(lamp.level ? lamp.color : brightest, light.gamut));
    }
    if (std::all_of(shown.points.begin(), shown.points.end(), [&](const Xy& p) { return p == shown.points[0]; }))
        shown.points.resize(1);
    return shown;
}

static std::string Points(const std::vector<Xy>& points)
{
    std::string s = "\"gradient\":{\"points\":[";
    for (size_t i = 0; i < points.size(); i++)
        s += (i ? ",{\"color\":{\"xy\":" : "{\"color\":{\"xy\":") + XyText(points[i]) + "}}";
    return s + "]}";
}

std::string Change(const std::optional<Shown>& was, const Shown& to, const Light& light, int fade_ms)
{
    if (was && *was == to)
        return {};
    std::string s;
    auto add = [&s](const std::string& part) { s += (s.empty() ? "{" : ",") + part; };
    if (to.level == 0) {
        if (was && was->level == 0)
            return {};
        add("\"on\":{\"on\":false}");
    } else {
        bool fresh = !was || was->level == 0;
        if (fresh)
            add("\"on\":{\"on\":true}");
        if (!was && !light.now.effect.empty())
            add("\"effects\":{\"effect\":\"no_effect\"}");
        if (fresh || was->level != to.level)
            add("\"dimming\":{\"brightness\":" + Num(to.level, 2) + "}");
        if (!to.points.empty() && (fresh || was->points != to.points))
            add(to.points.size() > 1 ? Points(to.points) : "\"color\":{\"xy\":" + XyText(to.points[0]) + "}");
    }
    if (s.empty())
        return {};
    add("\"dynamics\":{\"duration\":" + std::to_string(fade_ms) + "}");
    return s + "}";
}

std::vector<std::string> GiveBack(const Before& b, const Light& light)
{
    // (color and level can only be set on a lamp that is on: one that was off gets them first)
    std::string s = "{\"on\":{\"on\":true},\"dimming\":{\"brightness\":" + Num(std::max(1.0, b.level), 2) + "}";
    if (!b.effect.empty())
        s += ",\"effects\":{\"effect\":" + Quote(b.effect) + "}";
    else if (b.points.size() > 1 && light.points)
        s += "," + Points(b.points);
    else if (b.white && light.white)
        s += ",\"color_temperature\":{\"mirek\":" + std::to_string(std::clamp(*b.white, 153, 500)) + "}";
    else if (b.xy && light.color)
        s += ",\"color\":{\"xy\":" + XyText(*b.xy) + "}";
    std::vector<std::string> puts { s + ",\"dynamics\":{\"duration\":" + (b.on ? "400" : "0") + "}}" };
    if (!b.on)
        puts.push_back("{\"on\":{\"on\":false}}");
    return puts;
}

} // namespace hue

//---------------------------------------------------------------------------------------------

namespace nanoleaf {

bool OwnEffect(std::string_view name) { return !name.empty() && name.front() != '*'; }

/// Shapes without a light of their own: the Rhythm module, controllers, connectors and caps
static bool Lit(int shape)
{
    switch (shape) {
    case 1:
    case 12:
    case 16:
    case 19:
    case 20:
        return false;
    default:
        return true;
    }
}

std::optional<Info> ReadInfo(std::string_view answer)
{
    auto v = json::Read(answer);
    if (!v)
        return std::nullopt;
    Info info;
    info.id = CleanId((*v)["serialNo"].Text());
    const Value& layout = (*v)["panelLayout"];
    const Value& places = layout["layout"]["positionData"];
    if (info.id.empty() || !places.IsArray())
        return std::nullopt;
    info.name = CleanName((*v)["name"].Text());
    info.model = CleanId((*v)["model"].Text());

    // From left to right as they hang: the layout is turned by the whole's orientation
    double turn = std::fmod(layout["globalOrientation"]["value"].Number().value_or(0), 360) * std::numbers::pi / 180;
    struct Place
    {
        double x, y;
        uint16_t id;
    };
    std::vector<Place> found;
    for (size_t i = 0; i < places.Size() && found.size() < 1000; i++) {
        const Value& p = places.At(i);
        auto id = p["panelId"].Int(1, 65535);
        auto x = p["x"].Number(), y = p["y"].Number();
        // (a wall is millimeters wide: past that the sums below stop being numbers, and the sort needs numbers)
        if (!id || !x || !y || std::abs(*x) > 1e6 || std::abs(*y) > 1e6 || !Lit(p["shapeType"].Int(0, 1000).value_or(0)))
            continue;
        found.push_back({ *x * std::cos(turn) - *y * std::sin(turn), *x * std::sin(turn) + *y * std::cos(turn), uint16_t(*id) });
    }
    if (found.empty())
        return std::nullopt;
    std::stable_sort(found.begin(), found.end(), [](const Place& a, const Place& b) {
        // (rounded: panels above each other stay together, from the bottom up)
        double ax = std::round(a.x), bx = std::round(b.x);
        return ax != bx ? ax < bx : a.y < b.y;
    });
    for (const auto& p : found)
        info.panels.push_back(p.id);

    const Value& state = (*v)["state"];
    info.now.on = state["on"]["value"].Bool().value_or(true);
    info.now.level = Percent(state["brightness"]["value"], 100);
    const std::string& mode = state["colorMode"].Text();
    if (mode == "ct") {
        info.now.white = state["ct"]["value"].Int(1000, 10000);
    } else if (mode == "hs") {
        info.now.hue = state["hue"]["value"].Int(0, 360);
        info.now.sat = state["sat"]["value"].Int(0, 100);
    }
    std::string selected = EffectName((*v)["effects"]["select"]);
    info.controlled = selected == "*ExtControl*";
    const Value& list = (*v)["effects"]["effectsList"];
    for (size_t i = 0; i < list.Size() && info.first_effect.empty(); i++)
        if (std::string name = EffectName(list.At(i)); OwnEffect(name))
            info.first_effect = name;
    if (OwnEffect(selected))
        info.now.effect = selected;
    else if (!info.now.white && !info.now.hue)
        info.now.effect = info.first_effect; // (one made on the spot has no name to go back to)
    return info;
}

std::string ReadToken(std::string_view answer)
{
    auto v = json::Read(answer);
    if (!v)
        return {};
    // (it becomes part of a path: letters and digits only)
    const std::string& t = (*v)["auth_token"].Text();
    bool plain = t.size() >= 8 && t.size() <= 128
        && std::all_of(t.begin(), t.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); });
    return plain ? t : std::string();
}

std::string ControlRequest()
{
    return "{\"write\":{\"command\":\"display\",\"animType\":\"extControl\",\"extControlVersion\":\"v2\"}}";
}

std::vector<uint8_t> Frame(const std::vector<uint16_t>& panels, const std::vector<uint32_t>& colors, uint16_t fade)
{
    std::vector<uint8_t> p;
    p.reserve(2 + panels.size() * 8);
    p.push_back(uint8_t(panels.size() >> 8));
    p.push_back(uint8_t(panels.size()));
    for (size_t i = 0; i < panels.size(); i++) {
        uint32_t c = Pick(colors, i, panels.size());
        for (unsigned b : { unsigned(panels[i] >> 8), unsigned(panels[i]), Red(c), Green(c), Blue(c), 0u, unsigned(fade >> 8), unsigned(fade) })
            p.push_back(uint8_t(b));
    }
    return p;
}

std::vector<Put> GiveBack(const Before& b)
{
    std::vector<Put> puts;
    // (on, too: one that is dark with the PC doesn't come on by its color or brightness for certain)
    std::string level = std::string(b.on ? "\"on\":{\"value\":true}," : "") + "\"brightness\":{\"value\":" + std::to_string(int(std::lround(b.level))) + "}";
    if (!b.effect.empty())
        puts.push_back({ "/effects", "{\"select\":" + Quote(b.effect) + "}" });
    else if (b.white)
        puts.push_back({ "/state", "{\"ct\":{\"value\":" + std::to_string(*b.white) + "}}" });
    else if (b.hue)
        puts.push_back({ "/state", "{\"hue\":{\"value\":" + std::to_string(*b.hue) + "},\"sat\":{\"value\":"
                                       + std::to_string(b.sat.value_or(100)) + "}}" });
    puts.push_back({ "/state", "{" + level + "}" });
    // (choosing an effect switches the panels on)
    if (!b.on)
        puts.push_back({ "/state", "{\"on\":{\"value\":false}}" });
    return puts;
}

} // namespace nanoleaf

//---------------------------------------------------------------------------------------------

namespace govee {

static std::string Message(const char* command, const std::string& data)
{
    return std::string("{\"msg\":{\"cmd\":\"") + command + "\",\"data\":" + data + "}}";
}

std::string ScanRequest() { return Message("scan", "{\"account_topic\":\"reserve\"}"); }
std::string StatusRequest() { return Message("devStatus", "{}"); }
std::string Turn(bool on) { return Message("turn", on ? "{\"value\":1}" : "{\"value\":0}"); }

std::string Brightness(int percent) { return Message("brightness", "{\"value\":" + std::to_string(std::clamp(percent, 1, 100)) + "}"); }

std::string Color(uint32_t rgb, int kelvin)
{
    return Message("colorwc", "{\"color\":{\"r\":" + std::to_string(Red(rgb)) + ",\"g\":" + std::to_string(Green(rgb)) + ",\"b\":"
                       + std::to_string(Blue(rgb)) + "},\"colorTemInKelvin\":" + std::to_string(kelvin) + "}");
}

std::optional<Found> ReadFound(std::string_view answer)
{
    auto v = json::Read(answer);
    if (!v || (*v)["msg"]["cmd"].Text() != "scan")
        return std::nullopt;
    const Value& d = (*v)["msg"]["data"];
    Found f;
    f.id = CleanId(d["device"].Text());
    f.sku = d["sku"].Text();
    if (f.id.empty() || f.sku.empty() || f.sku.size() > 16
        || !std::all_of(f.sku.begin(), f.sku.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }))
        return std::nullopt;
    return f;
}

std::optional<Before> ReadStatus(std::string_view answer)
{
    auto v = json::Read(answer);
    if (!v || (*v)["msg"]["cmd"].Text() != "devStatus")
        return std::nullopt;
    const Value& d = (*v)["msg"]["data"];
    auto on = d["onOff"].Int(0, 1);
    if (!on)
        return std::nullopt;
    Before b;
    b.on = *on == 1;
    b.level = Percent(d["brightness"], 100);
    auto r = d["color"]["r"].Int(0, 255), g = d["color"]["g"].Int(0, 255), bl = d["color"]["b"].Int(0, 255);
    if (r && g && bl)
        b.rgb = uint32_t(*r) << 16 | uint32_t(*g) << 8 | uint32_t(*bl);
    b.white = d["colorTemInKelvin"].Int(1000, 12000);
    return b;
}

std::vector<std::string> GiveBack(const Before& b)
{
    std::vector<std::string> out;
    if (b.white || b.rgb)
        out.push_back(Color(b.rgb.value_or(0xFFFFFF), b.white.value_or(0)));
    out.push_back(Brightness(int(std::lround(b.level))));
    out.push_back(Turn(b.on));
    return out;
}

} // namespace govee

} // namespace net
