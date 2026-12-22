// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* What the Lian Li driver decides from what it reads: a paired device's record, which device that
 * is and how its LEDs are laid out, whose devices a receiver may drive when there are several, and
 * which of several receivers or screens is which. Pure code: nothing is opened or sent here.
 *
 * The record of a paired device and the fan types with their LED counts are from lian-li-linux by
 * sgtaziz (MIT), https://github.com/sgtaziz/lian-li-linux (crates/lianli-devices/src/wireless,
 * discovery.rs and fan_type.rs); the Strimer types also from openrgb-wireless-strimer-plugin by
 * dejaeghered (GPL-2.0-or-later). Written anew from those facts.
 */
#ifndef LIGHTING_LIANLIRADIO_HPP_
#define LIGHTING_LIANLIRADIO_HPP_

#include "LianLi.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <cwchar>

namespace lianli {

using Mac = std::array<uint8_t, 6>;

/// What Lian Li hardware is on USB, from the ids Windows gives the devices plugged in
struct UsbCount
{
    unsigned tx = 0, rx = 0, rings = 0, lcds = 0, visions = 0;

    /// `id`: an instance id in capitals
    void Add(const wchar_t* id)
    {
        if (wcsstr(id, L"&MI_"))
            return; // one function of a device that is counted itself
        auto has = [&](const wchar_t* s) { return wcsstr(id, s) != nullptr; };
        tx += has(L"VID_0416&PID_8040") || has(L"VID_1A86&PID_E304");
        rx += has(L"VID_0416&PID_8041") || has(L"VID_1A86&PID_E305");
        rings += has(L"VID_0416&PID_8050");
        lcds += has(L"VID_1CBE&PID_A088");
        visions += has(L"VID_1CBE&PID_A092");
    }
    Presence Seen() const
    {
        Presence p;
        p.dongle = tx || rx;
        p.ring = rings > 0;
        p.lcd = lcds > 0;
        p.vision = visions > 0;
        // (a receiver of which only one part has arrived yet counts)
        p.receivers = std::max(tx, rx);
        p.screens = std::max(rings, lcds);
        return p;
    }
};

/// A wireless device as the receiver lists it
struct Record
{
    Mac mac {};
    Mac master_mac {};      ///< the receiver it is paired to
    uint8_t channel = 0;
    uint8_t rx_type = 0;
    uint8_t device_type = 0;
    uint8_t fans = 0;       ///< 1 to 4 (0: none, or not a fan group)
    bool reversed = false;  ///< its fans are chained from the other end
    std::array<uint8_t, 4> fan_types {};
    bool follows_board = false; ///< set to follow the mainboard's lighting: it takes no other then
    uint32_t effect_index = 0;
};

inline constexpr unsigned RECORD_SIZE = 42;
inline constexpr uint8_t RECORD_MARKER = 0x1C;

/// The record in `r` (RECORD_SIZE bytes); nullopt for the receiver's own and for no record at all
inline std::optional<Record> ReadRecord(const uint8_t* r)
{
    if (r[41] != RECORD_MARKER || r[18] == 0xFF)
        return std::nullopt;
    Record rec;
    memcpy(rec.mac.data(), &r[0], 6);
    memcpy(rec.master_mac.data(), &r[6], 6);
    rec.channel = r[12];
    rec.rx_type = r[13];
    rec.device_type = r[18];
    // (10 more than there are: chained from the other end)
    rec.reversed = r[19] >= 10;
    rec.fans = uint8_t(rec.reversed ? r[19] - 10 : r[19]);
    memcpy(rec.fan_types.data(), &r[24], 4);
    rec.follows_board = (r[28] & 0x40) != 0;
    rec.effect_index = (uint32_t(r[20]) << 24) | (uint32_t(r[21]) << 16) | (uint32_t(r[22]) << 8) | r[23];
    if (std::all_of(rec.mac.begin(), rec.mac.end(), [](uint8_t b) { return b == 0; }))
        return std::nullopt;
    return rec;
}

inline bool IsStrimerType(uint8_t t)
{
    return t >= 1 && t <= 9;
}
inline constexpr uint8_t SCREEN_RING_TYPE = 88;

/// The wireless fans of one kind: how many LEDs each has, and whether a chain from the other end
/// wants its fans' colors in the opposite order
struct FanKind
{
    const char* model = nullptr; ///< null: not known
    unsigned leds = 0;
    bool turns = false;
};

inline FanKind KindOfFan(uint8_t type)
{
    if (type >= 20 && type <= 26)
        return { "SL V3 fans", 40, false };
    if (type >= 27 && type <= 35)
        return { "TL fans", 26, false };
    if (type >= 36 && type <= 39)
        return { "SL-INF fans", 44, true };
    if (type >= 40 && type <= 42)
        return { "CL fans", 24, false };
    if (type >= 43 && type <= 50)
        return { "SL-INF V3 fans", 44, true };
    if (type >= 51 && type <= 58)
        return { "TL V3 fans", 26, false };
    if (type >= 59 && type <= 62)
        return { "SL V4 fans", 52, false };
    if (type == 63)
        return { "P28 V2 fans", 9, false };
    if (type == 126 || type == 127)
        return { "CL V2 fans", 24, false };
    return {};
}

/// Which device a record is and how its LEDs are laid out. nullopt: one Lightswitch can't tell for
/// certain (an unknown type, fans of different kinds on one chain), and leaves alone. An upload
/// for the wrong number of LEDs is ignored by the device.
inline std::optional<DeviceInfo> DescribeWireless(const Record& r)
{
    DeviceInfo info;
    info.device_type = r.device_type;
    info.wireless = true;
    auto strimer = [&info](const char* model, unsigned lanes, unsigned leds, bool verified) {
        info.kind = DeviceKind::Strimer;
        info.model = model;
        info.lanes = lanes;
        info.leds_per_lane = leds;
        info.verified = verified;
        return info;
    };
    auto untested = [&info](const char* model, unsigned lanes, unsigned leds) {
        info.kind = DeviceKind::Cooling;
        info.model = model;
        info.lanes = lanes;
        info.leds_per_lane = leds;
        info.verified = false;
        info.untested = true;
        return info;
    };
    switch (r.device_type) {
    case 1: return strimer("GPU Strimer (8 guides)", 4, 29, false);
    case 2: return strimer("24-pin Strimer", 6, 22, true);
    case 3: return strimer("GPU Strimer", 6, 29, true);
    case 4: return strimer("CPU Strimer", 4, 22, false);
    case 5:
    case 6:
    case 7:
    case 8:
    case 9: return strimer("Strimer", 4, 22, false);
    case SCREEN_RING_TYPE:
        info.kind = DeviceKind::ScreenRing;
        info.model = "Universal Screen ring";
        info.lanes = 1;
        info.leds_per_lane = 88;
        info.verified = false;
        return info;
    case 10: // its pump head and its fans, 24 LEDs each
    case 11:
        if (r.fans > 4)
            return std::nullopt;
        info.follows_board = r.follows_board;
        info.cooler = true;
        return untested("HydroShift II cooler", r.fans + 1u, 24);
    case 65: return untested("Lancool 217 lighting", 1, 96);
    case 66:
        if (r.fans > 4)
            return std::nullopt;
        return untested("Lancool V150 lighting", 1, 88);
    case 0: {
        if (r.fans < 1 || r.fans > 4)
            return std::nullopt;
        FanKind kind = KindOfFan(r.fan_types[0]);
        if (!kind.model)
            return std::nullopt;
        for (unsigned i = 1; i < r.fans; i++) {
            FanKind next = KindOfFan(r.fan_types[i]);
            if (!next.model || strcmp(next.model, kind.model) != 0)
                return std::nullopt;
        }
        info = untested(kind.model, r.fans, kind.leds);
        info.fans = r.fans;
        info.follows_board = r.follows_board;
        info.fans_reversed = kind.turns && r.reversed;
        return info;
    }
    default: return std::nullopt;
    }
}

/// The devices whose word counted before fans were supported (see PickMaster)
inline bool IsCable(uint8_t device_type)
{
    return IsStrimerType(device_type) || device_type == SCREEN_RING_TYPE;
}

/// A fan group (or a cooler, a case) that is paired to no receiver: nobody's to drive
inline bool Unpaired(const Record& r)
{
    return !IsCable(r.device_type) && r.master_mac == Mac {};
}

/// Whose devices a receiver drives: the address they are paired to, and their channel
struct Pairing
{
    Mac master {};
    uint8_t channel = 8;
    bool operator==(const Pairing&) const = default;
};

/**
 * Which of the devices a receiver hears are its own.
 *
 * With one receiver on the PC: the address most of the cables name (as always; fans count when
 * there is no cable). A receiver hears another's devices too, so with several, or when the devices
 * name more than one address, that is a guess: `own`, the address the receiver itself gave, then
 * decides alone. One that doesn't give it, next to others: the devices of the receivers that did
 * (`others`) are not its own, and what is left has to be of one address. When it isn't, the first
 * receiver drives what it always drove (the majority) and the rest drive nothing.
 */
inline std::optional<Pairing> PickMaster(const std::vector<Record>& records, const std::optional<Mac>& own, bool several,
                                         const std::vector<Mac>& others, bool first)
{
    std::map<std::pair<Mac, uint8_t>, unsigned> cables, fans;
    for (const auto& r : records) {
        if (r.channel < 1 || r.channel > 39)
            continue;
        if (own ? r.master_mac != *own : std::find(others.begin(), others.end(), r.master_mac) != others.end())
            continue;
        if (IsCable(r.device_type))
            cables[{ r.master_mac, r.channel }]++;
        else if (DescribeWireless(r) && !Unpaired(r))
            fans[{ r.master_mac, r.channel }]++;
    }
    const auto& votes = cables.empty() ? fans : cables;
    if (votes.empty())
        return std::nullopt;
    if (!own && several && !first) {
        const Mac& only = votes.begin()->first.first;
        for (const auto* v : { &cables, &fans })
            for (const auto& [pair, n] : *v)
                if (pair.first != only)
                    return std::nullopt;
    }
    auto best = std::max_element(votes.begin(), votes.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    return Pairing { best->first.first, best->first.second };
}

/// Which receiver this is has to be asked: the devices name more than one, or there are only fans
/// (which may all be a neighbor's; the cables are believed, as they always were)
inline bool OwnAddressNeeded(const std::vector<Record>& records)
{
    const Record* first = nullptr;
    bool cable = false;
    for (const auto& r : records) {
        if (!DescribeWireless(r) || Unpaired(r))
            continue;
        if (first && first->master_mac != r.master_mac)
            return true;
        first = &r;
        cable |= IsCable(r.device_type);
    }
    return first && !cable;
}

/// The colors of one frame with its fans in the opposite order (each fan's own LEDs stay as they are)
inline std::vector<uint8_t> FansReversed(const std::vector<uint8_t>& frame, unsigned fans)
{
    if (fans < 2 || frame.size() % fans)
        return frame;
    std::vector<uint8_t> out;
    out.reserve(frame.size());
    size_t each = frame.size() / fans;
    for (unsigned f = fans; f-- > 0;)
        out.insert(out.end(), frame.begin() + ptrdiff_t(f * each), frame.begin() + ptrdiff_t((f + 1) * each));
    return out;
}

/**
 * Which of several alike things on USB (receivers, screens) is the first, the second and so on, by
 * the places they are plugged in at. One that is in use keeps its number for as long as it is; a
 * new one takes the lowest free number. Alone, a thing is always the first, wherever it is.
 */
class Places
{
public:
    /// `present`: the places now, in the bus's order. `used`: whether the thing with that number
    /// is open (its number then stays its own).
    void Assign(const std::vector<std::string>& present, const std::vector<bool>& used)
    {
        auto there = [&](const std::string& p) { return std::find(present.begin(), present.end(), p) != present.end(); };
        for (size_t i = 0; i < slots.size(); i++) {
            bool open = i < used.size() && used[i];
            // (a number beyond how many there are is given up, so the last one left is the first)
            if (!open && (!there(slots[i]) || i >= present.size()))
                slots[i].clear();
        }
        for (const auto& p : present) {
            if (std::find(slots.begin(), slots.end(), p) != slots.end())
                continue;
            auto free = std::find(slots.begin(), slots.end(), std::string());
            if (free == slots.end())
                slots.push_back(p);
            else
                *free = p;
        }
    }
    /// The place of the thing with that number (empty: there is none)
    std::string At(size_t i) const { return i < slots.size() ? slots[i] : std::string(); }
    /// The thing with that number was found there (opened without looking at the others)
    void Set(size_t i, const std::string& place)
    {
        if (slots.size() <= i)
            slots.resize(i + 1);
        for (auto& s : slots)
            if (s == place)
                s.clear();
        slots[i] = place;
    }

private:
    std::vector<std::string> slots;
};

} // namespace lianli

#endif // LIGHTING_LIANLIRADIO_HPP_
