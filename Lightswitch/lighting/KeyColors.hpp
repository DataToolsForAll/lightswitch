// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_KEYCOLORS_HPP_
#define LIGHTING_KEYCOLORS_HPP_

#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

/**
 * Colors the user gave to single keys or LEDs of a zone (the "Key colors" window). They lie on top
 * of the zone's look: an LED without one shows the look, whatever effect that is.
 *
 * They are kept by the LED's number within the whole zone, also for a zone split into parts, so
 * splitting it, making it whole or giving it another LED count loses none.
 */
namespace lighting::keycolors {

/// By LED number: 0xRRGGBB, or `none` for an LED that shows the look. LEDs past the end have none.
using Colors = std::vector<uint32_t>;
/// By zone key (a whole zone's, never a part's)
using ByZone = std::map<std::string, Colors>;

inline constexpr uint32_t none = 0xFFFFFFFF;
/// LEDs further along a zone can't have a color of their own (no zone seen comes near it)
inline constexpr size_t max_leds = 4096;
/// At most this many zones' colors are stored and loaded: the names come from devices
inline constexpr size_t max_zones = 256;
/// The longest text that is read; what Encode writes for max_leds LEDs stays below it
inline constexpr size_t max_text = 64 * 1024;

/// Without the empty places at the end; a zone with no color left has no entries at all
inline void Trim(Colors& c)
{
    if (c.size() > max_leds)
        c.resize(max_leds);
    while (!c.empty() && c.back() == none)
        c.pop_back();
}

inline uint32_t At(const Colors& c, size_t led) { return led < c.size() ? c[led] : none; }

/**
 * What an LED shows: its own color at `level` (0-1, the zone's look's), or `under`, what the look
 * makes of it. `colors` is null for a zone without key colors, and for one that has to show
 * something else now (dark, an alert).
 */
inline uint32_t Over(const Colors* colors, float level, size_t led, uint32_t under)
{
    uint32_t c = colors ? At(*colors, led) : none;
    if (c == none)
        return under;
    uint32_t out = 0;
    for (int shift = 16; shift >= 0; shift -= 8)
        out |= uint32_t(float(c >> shift & 0xFF) * std::clamp(level, 0.f, 1.f) + 0.5f) << shift;
    return out;
}

/// "FF0000:0-5,9;00FF00:12": each color with its LEDs, counted from 0. Empty for no colors.
inline std::wstring Encode(Colors c)
{
    Trim(c);
    for (uint32_t& v : c)
        if (v != none)
            v &= 0xFFFFFF;
    std::map<uint32_t, std::wstring> leds;
    for (size_t i = 0; i < c.size();) {
        size_t end = i + 1;
        while (end < c.size() && c[end] == c[i])
            end++;
        if (c[i] != none) {
            std::wstring& s = leds[c[i]];
            if (!s.empty())
                s += L',';
            s += std::to_wstring(i);
            if (end > i + 1)
                s += L'-' + std::to_wstring(end - 1);
        }
        i = end;
    }
    std::wstring out;
    for (const auto& [color, list] : leds) {
        wchar_t b[16];
        swprintf(b, 16, L"%06X:", unsigned(color));
        out += (out.empty() ? L"" : L";") + std::wstring(b) + list;
    }
    return out;
}

/// What Encode wrote. Text from elsewhere (an edited registry, a settings file) gives the colors
/// that can be read in it; nothing in it can make this large or slow.
inline Colors Decode(const std::wstring& text)
{
    Colors out;
    if (text.size() > max_text)
        return out;
    size_t p = 0;
    auto number = [&](size_t& value) {
        size_t from = p;
        value = 0;
        while (p < text.size() && text[p] >= L'0' && text[p] <= L'9') {
            value = std::min(value * 10 + size_t(text[p] - L'0'), max_leds);
            p++;
        }
        return p > from;
    };
    size_t painted = 0;
    while (p < text.size()) {
        size_t end = std::min(text.find(L';', p), text.size());
        uint32_t color = 0;
        int digits = 0;
        for (; p < end && digits < 7; p++, digits++) {
            wchar_t c = text[p];
            int v = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'A' && c <= L'F' ? c - L'A' + 10
                : c >= L'a' && c <= L'f'                                       ? c - L'a' + 10
                                                                               : -1;
            if (v < 0)
                break;
            color = color << 4 | uint32_t(v);
        }
        bool good = digits == 6 && p < end && text[p] == L':';
        while (good && p < end) {
            p++; // the ':' or ','
            size_t first, last;
            if (!number(first))
                break;
            last = first;
            if (p < end && text[p] == L'-') {
                p++;
                if (!number(last))
                    break;
            }
            if (first < max_leds && last >= first) {
                last = std::min(last, max_leds - 1);
                painted += last - first + 1;
                if (painted > 4 * max_leds) // (the same LEDs over and over: not Encode's)
                    return out;
                if (out.size() <= last)
                    out.resize(last + 1, none);
                std::fill(out.begin() + ptrdiff_t(first), out.begin() + ptrdiff_t(last) + 1, color);
            }
            if (p < end && text[p] != L',')
                break;
        }
        p = end + 1;
    }
    Trim(out);
    return out;
}

/// `from`'s zones under `to`'s name (a device Windows lists under a new key). What `to` already
/// has stays; an empty `to` forgets them. The keys that changed, old and new.
inline std::vector<std::string> MoveKey(ByZone& zones, const std::string& from, const std::string& to)
{
    std::vector<std::string> changed;
    if (from == to)
        return changed;
    const std::string prefix = from + "|";
    std::vector<std::pair<std::string, Colors>> moved; // (put back once all are out: a new name may begin with the old one)
    for (auto it = zones.lower_bound(prefix); it != zones.end() && it->first.compare(0, prefix.size(), prefix) == 0;) {
        changed.push_back(it->first);
        if (!to.empty())
            moved.emplace_back(to + it->first.substr(from.size()), std::move(it->second));
        it = zones.erase(it);
    }
    for (auto& [key, colors] : moved)
        if (zones.emplace(key, std::move(colors)).second)
            changed.push_back(key);
    return changed;
}

/**
 * The key colors in a scene's text: a line "keycolors" that says the scene knows of them, and one
 * "keycolor", zone, colors for each zone that has some. A scene without the first (saved by a
 * version before 0.12.0, or a ready-made one) leaves the colors set now as they are; those versions
 * skip both lines, as every line they don't know.
 */
struct InScene
{
    bool named = false;
    ByZone zones;

    /// `text`: a zone's key as it goes into a field
    template <typename Text> std::wstring Lines(Text text) const
    {
        if (!named)
            return {};
        std::wstring out = L"keycolors\n";
        for (const auto& [key, colors] : zones)
            out += L"keycolor\t" + text(key) + L"\t" + Encode(colors) + L"\n";
        return out;
    }
    /// One line's fields; false when it is not one of these. `key`: a field as a zone's key.
    template <typename Key> bool Read(const std::vector<std::wstring>& fields, Key key)
    {
        if (fields[0] == L"keycolors") {
            named = true;
            return true;
        }
        if (fields[0] != L"keycolor")
            return false;
        if (fields.size() >= 3 && zones.size() < max_zones)
            if (Colors c = Decode(fields[2]); !c.empty())
                zones[key(fields[1])] = std::move(c);
        return true;
    }
    /// The colors there are once the scene is applied where there were `now`
    const ByZone& Applied(const ByZone& now) const { return named ? zones : now; }
};

} // namespace lighting::keycolors

#endif // LIGHTING_KEYCOLORS_HPP_
