// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* What smart lights say and are told, as pure functions: the bytes and the JSON of the four
 * local protocols, the addresses that are allowed, and the way colors become what a lamp
 * takes. Nothing here opens a socket (Http.hpp, Udp.hpp, Discovery.hpp do) or decides when
 * something is sent (SmartLights.cpp does).
 *
 * Where the knowledge comes from (facts only; no code was taken over):
 *  - WLED: its own documentation, kno.wled.ge ("UDP Realtime", "JSON API"), and for a timeout
 *    of 0 and a strip that is off the project's source, wled00/udp.cpp (EUPL-1.2).
 *  - Philips Hue: Signify's "Hue API v2" documentation (developers.meethue.com): the light
 *    resource, "Core concepts" (10 light commands a second), and "Create user" of API v1.
 *  - Nanoleaf: the "Nanoleaf OpenAPI" documentation (forum.nanoleaf.me/docs): authorization,
 *    the panel layout, and external control version 2.
 *  - Govee: the "WLAN Guide" (app-h5.govee.com/user-manual/wlan-guide).
 *  - The sRGB matrix and curve: IEC 61966-2-1. */
#ifndef LIGHTING_NET_PROTOCOLS_HPP_
#define LIGHTING_NET_PROTOCOLS_HPP_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace net {

enum class Kind
{
    Wled,
    Hue,
    Nanoleaf,
    Govee,
};
inline constexpr int kKinds = 4;
const char* KindId(Kind kind);              ///< "wled": in stored keys, never changed
const wchar_t* KindName(Kind kind);         ///< "Philips Hue": a brand, not translated
std::optional<Kind> KindFromId(std::string_view id);

//---------------------------------------------------------------------------------------------
// Addresses

/* Only lights in the home: 10.x, 172.16-31.x, 192.168.x and the addresses devices give
 * themselves without a router (169.254.x). Anything else, a public address above all, is
 * refused wherever an address comes from: typed, found, stored or imported. The numbers are
 * in the host's order. 127.x only in the tests. */
bool PrivateAddress(uint32_t ip, bool loopback = false);
/// "192.168.1.20", and nothing else around it or written differently, when it is such an address
std::optional<uint32_t> ReadAddress(std::string_view text, bool loopback = false);
std::string AddressText(uint32_t ip);

//---------------------------------------------------------------------------------------------
// Texts from the network

/// A device's id in lower case, when it is made only of what such ids are made of (letters,
/// digits, ":", "-", "."; 4 to 64 of them); else empty
std::string CleanId(std::string_view id);
/// A light's name for the screen: control and direction characters out, at most 60 characters
std::wstring CleanName(std::string_view utf8);
/// Four characters that tell two lights apart in the log, and say nothing about which they are
/// (16 bits of a hash: far too few to find the id again). A light and its zone have the same ones.
std::string Tag(std::string_view key);

//---------------------------------------------------------------------------------------------
// Colors

struct Xy
{
    double x = 0, y = 0;
    bool operator==(const Xy&) const = default;
};
struct Gamut
{
    Xy red { 0.6915, 0.3083 }, green { 0.17, 0.7 }, blue { 0.1532, 0.0475 }; // (Hue's gamut C)
};

/* A light's color taken apart into what a lamp takes: the color at full, and how bright, 0 to
 * 100, as the brightness slider shows it. (The color a zone gets has the slider's square as
 * its level, which suits a plain LED; a lamp makes its own brightness look even.) */
struct Lamp
{
    int level = 0;           ///< 0: off
    uint32_t color = 0xFFFFFF;
    bool operator==(const Lamp&) const = default;
};
Lamp SplitColor(uint32_t rgb);
/// Where a color lies in the CIE diagram, moved to the nearest one the lamp can show
Xy ColorPoint(uint32_t rgb, const Gamut& gamut);
/// The color of one place of a row of `count`, out of another number of colors
uint32_t Pick(const std::vector<uint32_t>& colors, size_t index, size_t count);

//---------------------------------------------------------------------------------------------
// How a light was before Lightswitch took it over

struct Before
{
    bool on = true;
    double level = 100;              ///< 0 to 100
    std::optional<Xy> xy;            ///< Hue: its color, or
    std::optional<int> white;        ///< its white (Hue: mired; Nanoleaf and Govee: kelvin)
    std::vector<Xy> points;          ///< Hue: a gradient's colors
    std::optional<uint32_t> rgb;     ///< Govee
    std::optional<int> hue, sat;     ///< Nanoleaf
    std::string effect;              ///< Nanoleaf and Hue: the effect by its name
    bool operator==(const Before&) const = default;
};

/* Kept in the settings from the moment a light is taken over until it is given back: after a
 * crash, or a night in which it stayed dark with the PC, the light's state at the next start is
 * what Lightswitch left, not what the user had. */
struct Kept
{
    Before before;
    bool dark = false;      ///< left dark on purpose, else lit in Lightswitch's colors
    int64_t when = 0;       ///< seconds since 1970
};
std::string WriteKept(const Kept& kept);
std::optional<Kept> ReadKept(std::string_view text);
/// The state to give back later: what was kept, while it can still be true (left dark and still
/// dark, or left lit less than a day ago), else what the light says now
Before ChooseBefore(const Before& now, const std::optional<Kept>& kept, int64_t time);

//---------------------------------------------------------------------------------------------

namespace wled {

struct Info
{
    std::string id; ///< its MAC address
    std::wstring name;
    unsigned leds = 0;
    unsigned width = 0, height = 0; ///< a matrix; 0 for a strip
    uint16_t udp_port = 21324;
    bool live = false; ///< it shows colors a program sends right now
    bool on = true;    ///< (from the state, when that came along)
};
/// The answer to GET /json/si (state and info) or /json/info
std::optional<Info> ReadInfo(std::string_view answer);
/* DNRGB: every LED's color, in packets of at most 489. WLED goes back to its own effect by
 * itself `seconds` after the last one, so nothing is ever left behind on it. */
std::vector<std::vector<uint8_t>> Frame(const std::vector<uint32_t>& leds, uint8_t seconds);
/// Go back to its own effect now
std::vector<uint8_t> Release();
/// The colors for the LEDs of a matrix (or a strip) from those for its columns (its length)
std::vector<uint32_t> Spread(const std::vector<uint32_t>& colors, const Info& info);

} // namespace wled

namespace hue {

struct Bridge
{
    std::string id;
    std::wstring name;
};
/// The answer to GET /api/0/config, which a bridge gives anybody
std::optional<Bridge> ReadBridge(std::string_view answer);

struct Pairing
{
    std::string key;           ///< the application key, once the button was pressed
    bool press_button = false; ///< not pressed yet
};
std::optional<Pairing> ReadPairing(std::string_view answer);
std::string PairingRequest();

struct Light
{
    std::string id; ///< the light resource's id
    std::wstring name;
    bool color = false;
    bool white = false; ///< white whose warmth can be set
    Gamut gamut;
    unsigned points = 0; ///< a gradient light's (0 for others)
    Before now;
};
/// The answer to GET /clip/v2/resource/light (or .../light/<id>)
std::optional<std::vector<Light>> ReadLights(std::string_view answer);
/// Whether it says the key isn't known (any more)
bool KeyRefused(int http_status);

/// What a lamp is to show, and the PUT that takes it there from what it was last told: only
/// what changed, as each part is a radio message of its own. Empty when nothing did.
struct Shown
{
    int level = 0;
    std::vector<Xy> points; ///< one, or a gradient light's
    bool operator==(const Shown&) const = default;
};
Shown ToShow(const std::vector<uint32_t>& colors, const Light& light);
std::string Change(const std::optional<Shown>& was, const Shown& to, const Light& light, int fade_ms);
/// The PUTs that give it back, in order
std::vector<std::string> GiveBack(const Before& before, const Light& light);

} // namespace hue

namespace nanoleaf {

struct Info
{
    std::string id; ///< its serial number
    std::wstring name;
    std::string model;
    std::vector<uint16_t> panels; ///< the ones that light up, from left to right
    Before now;
    bool controlled = false; ///< already showing what a program sends
    std::string first_effect;
};
std::optional<Info> ReadInfo(std::string_view answer);
/// The answer to POST /api/v1/new: the token; empty when there is none in it
std::string ReadToken(std::string_view answer);
std::string ControlRequest(); ///< PUT /effects: take colors by UDP (version 2)
/// One frame; `fade` in tenths of a second
std::vector<uint8_t> Frame(const std::vector<uint16_t>& panels, const std::vector<uint32_t>& colors, uint16_t fade);
struct Put
{
    std::string path, body; ///< the path after the token
};
std::vector<Put> GiveBack(const Before& before);
bool OwnEffect(std::string_view name); ///< a name that can be selected again ("*...*" can't)

} // namespace nanoleaf

namespace govee {

struct Found
{
    std::string id;
    std::string sku;
    uint32_t ip = 0;
};
std::string ScanRequest();
std::optional<Found> ReadFound(std::string_view answer);
std::string StatusRequest();
std::optional<Before> ReadStatus(std::string_view answer);
std::string Turn(bool on);
std::string Brightness(int percent);
std::string Color(uint32_t rgb, int kelvin = 0);
std::vector<std::string> GiveBack(const Before& before);

} // namespace govee

} // namespace net

#endif // LIGHTING_NET_PROTOCOLS_HPP_
