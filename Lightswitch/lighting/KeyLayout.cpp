// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The places of the keys in Razer's matrix are the row and column numbers of the RZKEY values in
 * Razer's public Chroma SDK documentation (developer.razer.com, the key codes of its keyboard
 * effects); that the BlackWidow V4 Pro has them one column further right, with its macro keys and
 * dial before them and its light bars below, was read from OpenRGB's Razer controller
 * (https://gitlab.com/CalcProgrammer1/OpenRGB, GPL-2.0-or-later). The key names are the ones
 * OpenRGB gives LEDs in its SDK. Usages are the HID Usage Tables' keyboard page, scan codes the
 * translation Microsoft publishes for them. Only those facts are used, no code. */

#include "KeyLayout.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numeric>
#include <utility>

namespace lighting::keylayout {

namespace {

constexpr uint16_t nowhere = 0xFFFF;

constexpr Key keys[] = {
    { L"Escape", 0x29, 0x01, 0x0001, Kind::Other },
    { L"F1", 0x3A, 0x3B, 0x0003, Kind::Function },
    { L"F2", 0x3B, 0x3C, 0x0004, Kind::Function },
    { L"F3", 0x3C, 0x3D, 0x0005, Kind::Function },
    { L"F4", 0x3D, 0x3E, 0x0006, Kind::Function },
    { L"F5", 0x3E, 0x3F, 0x0007, Kind::Function },
    { L"F6", 0x3F, 0x40, 0x0008, Kind::Function },
    { L"F7", 0x40, 0x41, 0x0009, Kind::Function },
    { L"F8", 0x41, 0x42, 0x000A, Kind::Function },
    { L"F9", 0x42, 0x43, 0x000B, Kind::Function },
    { L"F10", 0x43, 0x44, 0x000C, Kind::Function },
    { L"F11", 0x44, 0x57, 0x000D, Kind::Function },
    { L"F12", 0x45, 0x58, 0x000E, Kind::Function },
    { L"F13", 0x68, 0x64, nowhere, Kind::Function },
    { L"F14", 0x69, 0x65, nowhere, Kind::Function },
    { L"F15", 0x6A, 0x66, nowhere, Kind::Function },
    { L"F16", 0x6B, 0x67, nowhere, Kind::Function },
    { L"F17", 0x6C, 0x68, nowhere, Kind::Function },
    { L"F18", 0x6D, 0x69, nowhere, Kind::Function },
    { L"F19", 0x6E, 0x6A, nowhere, Kind::Function },
    { L"F20", 0x6F, 0x6B, nowhere, Kind::Function },
    { L"F21", 0x70, 0x6C, nowhere, Kind::Function },
    { L"F22", 0x71, 0x6D, nowhere, Kind::Function },
    { L"F23", 0x72, 0x6E, nowhere, Kind::Function },
    { L"F24", 0x73, 0x76, nowhere, Kind::Function },
    { L"Print Screen", 0x46, 0x137, 0x000F, Kind::Other },
    { L"Scroll Lock", 0x47, 0x46, 0x0010, Kind::Other },
    { L"Pause/Break", 0x48, 0x45, 0x0011, Kind::Other },
    { L"`", 0x35, 0x29, 0x0101, Kind::Other },
    { L"1", 0x1E, 0x02, 0x0102, Kind::Digit },
    { L"2", 0x1F, 0x03, 0x0103, Kind::Digit },
    { L"3", 0x20, 0x04, 0x0104, Kind::Digit },
    { L"4", 0x21, 0x05, 0x0105, Kind::Digit },
    { L"5", 0x22, 0x06, 0x0106, Kind::Digit },
    { L"6", 0x23, 0x07, 0x0107, Kind::Digit },
    { L"7", 0x24, 0x08, 0x0108, Kind::Digit },
    { L"8", 0x25, 0x09, 0x0109, Kind::Digit },
    { L"9", 0x26, 0x0A, 0x010A, Kind::Digit },
    { L"0", 0x27, 0x0B, 0x010B, Kind::Digit },
    { L"-", 0x2D, 0x0C, 0x010C, Kind::Other },
    { L"=", 0x2E, 0x0D, 0x010D, Kind::Other },
    { L"Backspace", 0x2A, 0x0E, 0x010E, Kind::Other },
    { L"Insert", 0x49, 0x152, 0x010F, Kind::Other },
    { L"Home", 0x4A, 0x147, 0x0110, Kind::Other },
    { L"Page Up", 0x4B, 0x149, 0x0111, Kind::Other },
    { L"Tab", 0x2B, 0x0F, 0x0201, Kind::Other },
    { L"Q", 0x14, 0x10, 0x0202, Kind::Letter },
    { L"W", 0x1A, 0x11, 0x0203, Kind::Letter },
    { L"E", 0x08, 0x12, 0x0204, Kind::Letter },
    { L"R", 0x15, 0x13, 0x0205, Kind::Letter },
    { L"T", 0x17, 0x14, 0x0206, Kind::Letter },
    { L"Y", 0x1C, 0x15, 0x0207, Kind::Letter },
    { L"U", 0x18, 0x16, 0x0208, Kind::Letter },
    { L"I", 0x0C, 0x17, 0x0209, Kind::Letter },
    { L"O", 0x12, 0x18, 0x020A, Kind::Letter },
    { L"P", 0x13, 0x19, 0x020B, Kind::Letter },
    { L"[", 0x2F, 0x1A, 0x020C, Kind::Other },
    { L"]", 0x30, 0x1B, 0x020D, Kind::Other },
    { L"\\", 0x31, 0x2B, 0x020E, Kind::Other },
    { L"Delete", 0x4C, 0x153, 0x020F, Kind::Other },
    { L"End", 0x4D, 0x14F, 0x0210, Kind::Other },
    { L"Page Down", 0x4E, 0x151, 0x0211, Kind::Other },
    { L"Caps Lock", 0x39, 0x3A, 0x0301, Kind::Other },
    { L"A", 0x04, 0x1E, 0x0302, Kind::Letter },
    { L"S", 0x16, 0x1F, 0x0303, Kind::Letter },
    { L"D", 0x07, 0x20, 0x0304, Kind::Letter },
    { L"F", 0x09, 0x21, 0x0305, Kind::Letter },
    { L"G", 0x0A, 0x22, 0x0306, Kind::Letter },
    { L"H", 0x0B, 0x23, 0x0307, Kind::Letter },
    { L"J", 0x0D, 0x24, 0x0308, Kind::Letter },
    { L"K", 0x0E, 0x25, 0x0309, Kind::Letter },
    { L"L", 0x0F, 0x26, 0x030A, Kind::Letter },
    { L";", 0x33, 0x27, 0x030B, Kind::Other },
    { L"'", 0x34, 0x28, 0x030C, Kind::Other },
    { L"#", 0x32, 0x2B, 0x030D, Kind::Other }, // beside Enter on a European keyboard
    { L"Enter", 0x28, 0x1C, 0x030E, Kind::Other },
    { L"Left Shift", 0xE1, 0x2A, 0x0401, Kind::Modifier },
    { L"\\ (ISO)", 0x64, 0x56, 0x0402, Kind::Other }, // beside the left Shift on a European keyboard
    { L"Z", 0x1D, 0x2C, 0x0403, Kind::Letter },
    { L"X", 0x1B, 0x2D, 0x0404, Kind::Letter },
    { L"C", 0x06, 0x2E, 0x0405, Kind::Letter },
    { L"V", 0x19, 0x2F, 0x0406, Kind::Letter },
    { L"B", 0x05, 0x30, 0x0407, Kind::Letter },
    { L"N", 0x11, 0x31, 0x0408, Kind::Letter },
    { L"M", 0x10, 0x32, 0x0409, Kind::Letter },
    { L",", 0x36, 0x33, 0x040A, Kind::Other },
    { L".", 0x37, 0x34, 0x040B, Kind::Other },
    { L"/", 0x38, 0x35, 0x040C, Kind::Other },
    { L"_", 0x87, 0x73, nowhere, Kind::Other }, // Japanese "ro"
    { L"Right Shift", 0xE5, 0x36, 0x040E, Kind::Modifier },
    { L"Up Arrow", 0x52, 0x148, 0x0410, Kind::Arrow },
    { L"Left Control", 0xE0, 0x1D, 0x0501, Kind::Modifier },
    { L"Left Windows", 0xE3, 0x15B, 0x0502, Kind::Modifier },
    { L"Left Alt", 0xE2, 0x38, 0x0503, Kind::Modifier },
    { L"Space", 0x2C, 0x39, 0x0507, Kind::Other },
    { L"Right Alt", 0xE6, 0x138, 0x050B, Kind::Modifier },
    { L"Right Fn", 0x00, 0x00, 0x050C, Kind::Modifier },
    { L"Left Fn", 0x00, 0x00, nowhere, Kind::Modifier },
    { L"Right Windows", 0xE7, 0x15C, nowhere, Kind::Modifier },
    { L"Menu", 0x65, 0x15D, 0x050D, Kind::Modifier },
    { L"Right Control", 0xE4, 0x11D, 0x050E, Kind::Modifier },
    { L"Left Arrow", 0x50, 0x14B, 0x050F, Kind::Arrow },
    { L"Down Arrow", 0x51, 0x150, 0x0510, Kind::Arrow },
    { L"Right Arrow", 0x4F, 0x14D, 0x0511, Kind::Arrow },
    { L"Num Lock", 0x53, 0x145, 0x0112, Kind::Numpad },
    { L"Number Pad /", 0x54, 0x135, 0x0113, Kind::Numpad },
    { L"Number Pad *", 0x55, 0x37, 0x0114, Kind::Numpad },
    { L"Number Pad -", 0x56, 0x4A, 0x0115, Kind::Numpad },
    { L"Number Pad 7", 0x5F, 0x47, 0x0212, Kind::Numpad },
    { L"Number Pad 8", 0x60, 0x48, 0x0213, Kind::Numpad },
    { L"Number Pad 9", 0x61, 0x49, 0x0214, Kind::Numpad },
    { L"Number Pad +", 0x57, 0x4E, 0x0215, Kind::Numpad },
    { L"Number Pad 4", 0x5C, 0x4B, 0x0312, Kind::Numpad },
    { L"Number Pad 5", 0x5D, 0x4C, 0x0313, Kind::Numpad },
    { L"Number Pad 6", 0x5E, 0x4D, 0x0314, Kind::Numpad },
    { L"Number Pad 1", 0x59, 0x4F, 0x0412, Kind::Numpad },
    { L"Number Pad 2", 0x5A, 0x50, 0x0413, Kind::Numpad },
    { L"Number Pad 3", 0x5B, 0x51, 0x0414, Kind::Numpad },
    { L"Number Pad Enter", 0x58, 0x11C, 0x0415, Kind::Numpad },
    { L"Number Pad 0", 0x62, 0x52, 0x0513, Kind::Numpad },
    { L"Number Pad .", 0x63, 0x53, 0x0514, Kind::Numpad },
    { L"Number Pad =", 0x67, 0x59, nowhere, Kind::Numpad },
    { L"Media Play/Pause", 0x00, 0x122, nowhere, Kind::Other },
    { L"Media Previous", 0x00, 0x110, nowhere, Kind::Other },
    { L"Media Next", 0x00, 0x119, nowhere, Kind::Other },
    { L"Media Stop", 0x00, 0x124, nowhere, Kind::Other },
    { L"Media Mute", 0x7F, 0x120, nowhere, Kind::Other },
    { L"Media Volume -", 0x81, 0x12E, nowhere, Kind::Other },
    { L"Media Volume +", 0x80, 0x130, nowhere, Kind::Other },
};

constexpr uint16_t blackwidow_v4_pro = 0x028D;
/// The most cells a window shows; a larger matrix or chain is cut (keycolors::max_leds)
constexpr unsigned max_cells = 4096;

const Key* FindAnyName(const std::wstring& name)
{
    for (const Key& k : keys)
        if (name == k.name)
            return &k;
    return nullptr;
}

/// The LEDs `left` in rows below what is there
void Below(Layout& l, const std::vector<Cell>& left)
{
    if (left.empty())
        return;
    unsigned columns = std::max(unsigned(l.width + 0.5f), 10u);
    float top = l.height > 0 ? l.height + 0.5f : 0.f;
    for (size_t i = 0; i < left.size(); i++) {
        Cell c = left[i];
        c.x = float(i % columns);
        c.y = top + float(i / columns);
        l.cells.push_back(std::move(c));
    }
}

/// Moved to the corner, measured and put in reading order
void Finish(Layout& l)
{
    if (l.cells.empty()) {
        l.width = l.height = 0;
        return;
    }
    float left = l.cells[0].x, top = l.cells[0].y;
    for (const Cell& c : l.cells) {
        left = std::min(left, c.x);
        top = std::min(top, c.y);
    }
    l.width = l.height = 0;
    size_t known = 0;
    for (Cell& c : l.cells) {
        c.x -= left;
        c.y -= top;
        l.width = std::max(l.width, c.x + c.w);
        l.height = std::max(l.height, c.y + c.h);
        known += c.kind != Kind::None;
    }
    l.keys = known >= 4 && known * 2 >= l.cells.size();
    std::stable_sort(l.cells.begin(), l.cells.end(), [](const Cell& a, const Cell& b) {
        // (rows of lamps that are a hair apart are one row)
        int ra = int(std::lround(a.y * 2)), rb = int(std::lround(b.y * 2));
        return ra != rb ? ra < rb : a.x < b.x;
    });
}

/// Wide keys over the empty places around them, as on the keyboard: only a matrix has those
void Widen(Layout& l)
{
    auto taken = [&](float x, float y) {
        return std::any_of(l.cells.begin(), l.cells.end(), [&](const Cell& c) {
            return x + 0.5f > c.x && x + 0.5f < c.x + c.w && y + 0.5f > c.y && y + 0.5f < c.y + c.h;
        });
    };
    for (Cell& c : l.cells) {
        int left = 0, right = 0;
        switch (c.scan) {
        case 0x39: left = 3, right = 3; break; // Space
        case 0x2A: case 0x3A: right = 1; break; // left Shift, Caps Lock
        case 0x0E: case 0x1C: case 0x36: left = 1; break; // Backspace, Enter, right Shift
        case 0x52: left = 1; break; // number pad 0
        case 0x4E: case 0x11C: // number pad + and Enter: two rows
            if (!taken(c.x, c.y + 1) && c.y + 1 < l.height)
                c.h = 2;
            break;
        default: break;
        }
        for (; left > 0 && c.x >= 1 && !taken(c.x - 1, c.y); left--) {
            c.x -= 1;
            c.w += 1;
        }
        for (; right > 0 && c.x + c.w < l.width && !taken(c.x + c.w, c.y); right--)
            c.w += 1;
    }
}

/* Where the lights of some Razer devices are: each reports them as one row, though they go around a
 * mouse, a mat or a dock. A grid of light numbers, -1 where there is none. */
struct Placed
{
    uint16_t pids[7];
    unsigned lights; ///< in the row the device reports
    int width;
    std::vector<int> grid;
};
const std::vector<Placed>& PlacedLights()
{
    static const std::vector<Placed> all {
        // Strider Chroma: around the mat
        { { 0x0C05 }, 19, 9, { -1, 17, 16, 15, 14, 13, 12, 11, 10,
                               18, -1, -1, -1, -1, -1, -1, -1, -1,
                               -1, -1, -1, -1, -1, -1, -1, -1, 9,
                               0, -1, -1, -1, -1, -1, -1, -1, -1,
                               -1, 1, 2, 3, 4, 5, 6, 7, 8 } },
        // Basilisk V3 Pro, by cable and wireless: the wheel, the logo and the underglow
        { { 0x00AA, 0x00AB, 0x00CC, 0x00CD, 0x00D6, 0x00D7 }, 13, 5, { 2, -1, 1, -1, 12,
                                                                       -1, -1, -1, -1, 11,
                                                                       3, -1, -1, -1, 10,
                                                                       4, -1, -1, -1, -1,
                                                                       5, -1, -1, -1, 9,
                                                                       6, -1, 0, -1, 8,
                                                                       -1, -1, 7, -1, -1 } },
        // Mouse Dock Pro: around its foot (it takes a ninth color, and has eight lights)
        { { 0x00A4 }, 9, 3, { -1, 5, -1, 6, -1, 4, 7, -1, 3, 0, -1, 2, -1, 1, -1 } },
    };
    return all;
}

/* Pro Type Ergo: 19 lights from left to right under a whole keyboard, so the keys over one light
 * change together. The scan codes over each (0x100 added for the ones sent with E0). */
constexpr uint16_t pro_type_ergo = 0x02C4;
constexpr unsigned pro_type_ergo_lights = 19;
int ErgoLight(unsigned scan)
{
    static const std::vector<std::vector<uint16_t>> over {
        {}, // (its macro keys)
        { 0x01, 0x29, 0x0F, 0x3A, 0x2A, 0x1D },
        { 0x3B, 0x3C, 0x02, 0x03, 0x10, 0x1E, 0x2C, 0x15B },
        { 0x3D, 0x04, 0x11, 0x1F, 0x2D, 0x38 },
        { 0x3E, 0x05, 0x12, 0x13, 0x20, 0x21, 0x2E, 0x2F, 0x39 },
        { 0x3F, 0x40, 0x06, 0x07, 0x14, 0x22, 0x30 },
        {}, // (between the halves)
        { 0x41, 0x42, 0x08, 0x09, 0x15, 0x16, 0x23, 0x31 },
        { 0x43, 0x0A, 0x17, 0x24, 0x25, 0x32 },
        { 0x44, 0x0B, 0x18, 0x26, 0x33, 0x138 },
        { 0x57, 0x58, 0x0C, 0x19, 0x1A, 0x27, 0x34, 0x35 },
        { 0x0D, 0x1B, 0x28, 0x11D },
        { 0x0E, 0x2B, 0x1C, 0x36, 0x14B },
        { 0x153, 0x147, 0x14F, 0x148, 0x150 },
        { 0x137, 0x149, 0x151, 0x152, 0x14D },
        { 0x145, 0x47, 0x4B, 0x4F, 0x52 },
        { 0x135, 0x48, 0x4C, 0x50 },
        { 0x37, 0x49, 0x4D, 0x51, 0x53 },
        { 0x4A, 0x4E, 0x11C },
    };
    for (size_t light = 0; scan && light < over.size(); light++)
        if (std::find(over[light].begin(), over[light].end(), scan) != over[light].end())
            return int(light);
    return -1;
}
Layout ProTypeErgo()
{
    Layout l;
    for (Cell c : FromRazer(true, 0, 6, 22).cells) {
        const int light = !c.scan && c.name.size() == 2 && c.name[0] == L'M' ? 0 : c.name == L"Right Fn" ? 10 : ErgoLight(c.scan);
        if (light < 0 || c.name == L"#") // (that place is Enter's here)
            continue;
        c.led = light;
        if (c.scan == 0x39 && c.w >= 2) { // (one space bar for each half)
            Cell right = c;
            c.w = right.w = c.w / 2;
            right.x = c.x + c.w;
            right.led = 5;
            l.cells.push_back(std::move(right));
        }
        l.cells.push_back(std::move(c));
    }
    Finish(l);
    Widen(l);
    // The light between the halves has no key over it
    Cell middle;
    middle.led = 6;
    Below(l, { middle });
    l.cells.back().x = 7;
    Finish(l);
    l.shared = true;
    return l;
}

} // namespace

const Key* FindUsage(unsigned usage)
{
    for (const Key& k : keys)
        if (usage && k.usage == usage)
            return &k;
    return nullptr;
}

const Key* FindScan(unsigned scan)
{
    for (const Key& k : keys)
        if (scan && k.scan == scan)
            return &k;
    return nullptr;
}

const Key* FindName(const std::wstring& name)
{
    // OpenRGB tells some keys apart by the keyboard's kind
    static constexpr struct
    {
        const wchar_t* other;
        const wchar_t* name;
    } same[] = {
        { L"\\ (ANSI)", L"\\" }, { L"Enter (ISO)", L"Enter" }, { L"+", L"=" }, { L"< >", L"\\ (ISO)" },
    };
    for (const auto& s : same)
        if (name == s.other)
            return FindAnyName(s.name);
    return FindAnyName(name);
}

const Key* FindRazer(unsigned row, unsigned column)
{
    for (const Key& k : keys)
        if (k.razer != nowhere && k.razer == (row << 8 | column))
            return &k;
    return nullptr;
}

Layout FromChain(unsigned count)
{
    Layout l;
    count = std::min(count, max_cells);
    // One row while it fits; more LEDs in rows about three times as wide as high
    unsigned columns = count <= 24 ? std::max(count, 1u) : std::clamp(unsigned(std::ceil(std::sqrt(count * 3.0))), 16u, 30u);
    for (unsigned i = 0; i < count; i++) {
        Cell c;
        c.led = int(i);
        c.x = float(i % columns);
        c.y = float(i / columns);
        l.cells.push_back(std::move(c));
    }
    Finish(l);
    return l;
}

Layout FromMatrix(unsigned width, unsigned height, const std::vector<uint32_t>& map, unsigned count,
                  const std::vector<std::wstring>& names, const ScanOf& scan_of)
{
    count = std::min(count, max_cells);
    static const std::wstring mark = L"Key: ";
    auto key_name = [&](unsigned led) {
        return led < names.size() && names[led].compare(0, mark.size(), mark) == 0 ? names[led].substr(mark.size())
                                                                                   : std::wstring();
    };
    // A name with a letter no US keyboard has: the whole zone is named in that language
    bool foreign = false;
    for (unsigned i = 0; i < count && !foreign; i++) {
        std::wstring n = key_name(i);
        foreign = !n.empty() && n.size() <= 3 && n[0] > 0x7E;
    }
    auto cell = [&](unsigned led) {
        Cell c;
        c.led = int(led);
        std::wstring n = key_name(led);
        const Key* k = nullptr;
        if (foreign && scan_of && !n.empty() && (n.size() == 1 || (n.size() == 3 && n[1] == L' ')))
            k = FindScan(scan_of(n[0]));
        else if (!n.empty())
            k = FindName(n);
        if (k) {
            c.scan = k->scan;
            c.kind = k->kind;
        } else if (!n.empty()) {
            c.kind = Kind::Other; // (a key this has no place for: a macro key, say)
        }
        c.name = !n.empty() ? n : led < names.size() ? names[led] : std::wstring();
        return c;
    };
    Layout l;
    std::vector<bool> placed(count);
    if (width > 0 && height > 0 && size_t(width) * height <= map.size() && width <= 1024) {
        for (unsigned y = 0; y < height; y++)
            for (unsigned x = 0; x < width; x++) {
                uint32_t led = map[size_t(y) * width + x];
                if (led >= count)
                    continue;
                if (placed[led]) {
                    // The same LED in the next place too: a wide key
                    if (!l.cells.empty() && l.cells.back().led == int(led) && l.cells.back().y == float(y)
                        && l.cells.back().x + l.cells.back().w == float(x))
                        l.cells.back().w += 1;
                    continue;
                }
                placed[led] = true;
                Cell c = cell(led);
                c.x = float(x);
                c.y = float(y);
                l.cells.push_back(std::move(c));
            }
        l.width = float(width);
        l.height = float(height);
    }
    bool any = !l.cells.empty();
    if (!any) {
        l = FromChain(count);
        for (Cell& c : l.cells) {
            Cell named = cell(unsigned(c.led));
            c.scan = named.scan;
            c.kind = named.kind;
            c.name = std::move(named.name);
        }
        Finish(l);
        return l;
    }
    Finish(l);
    if (l.keys && l.cells.size() <= 512)
        Widen(l);
    std::vector<Cell> left;
    for (unsigned i = 0; i < count; i++)
        if (!placed[i])
            left.push_back(cell(i));
    Below(l, left);
    Finish(l);
    return l;
}

Layout FromRazer(bool keyboard, uint16_t pid, unsigned rows, unsigned columns)
{
    if (keyboard && pid == pro_type_ergo && rows == 1 && columns == pro_type_ergo_lights)
        return ProTypeErgo();
    for (const Placed& p : PlacedLights())
        if (rows == 1 && columns == p.lights && pid && std::find(std::begin(p.pids), std::end(p.pids), pid) != std::end(p.pids)) {
            Layout l;
            for (size_t i = 0; i < p.grid.size(); i++)
                if (p.grid[i] >= 0) {
                    Cell c;
                    c.led = p.grid[i];
                    c.x = float(int(i) % p.width);
                    c.y = float(int(i) / p.width);
                    l.cells.push_back(std::move(c));
                }
            Finish(l);
            return l;
        }
    if (rows <= 1 || columns == 0)
        return FromChain(rows * columns);
    // The SDK's six rows of 22; one model has a column of macro keys before them
    const bool v4_pro = pid == blackwidow_v4_pro && rows == 8 && columns == 23;
    if (!keyboard || (!v4_pro && (rows != 6 || columns != 22))) {
        Layout l;
        for (unsigned i = 0; i < std::min(rows * columns, max_cells); i++) {
            Cell c;
            c.led = int(i);
            c.x = float(i % columns);
            c.y = float(i / columns);
            l.cells.push_back(std::move(c));
        }
        Finish(l);
        return l;
    }
    Layout l;
    const unsigned shift = v4_pro ? 1 : 0;
    for (unsigned r = 0; r < 6; r++)
        for (unsigned x = 0; x < columns; x++) {
            Cell c;
            c.led = int(r * columns + x);
            c.x = float(x);
            c.y = float(r);
            if (const Key* k = x >= shift ? FindRazer(r, x - shift) : nullptr) {
                c.scan = k->scan;
                c.kind = k->kind;
                c.name = k->name;
            } else if (!v4_pro && x == 0 && r > 0) {
                // The SDK's five macro keys. Few models have them, but one that does must be able to color them
                c.kind = Kind::Other;
                c.name = L"M" + std::to_wstring(r);
            } else if (v4_pro && x == 1) {
                c.kind = Kind::Other;
                c.name = r == 0 ? std::wstring(L"Dial") : L"M" + std::to_wstring(6 - r);
            } else if (v4_pro && r == 0 && x >= 19) {
                static constexpr const wchar_t* media[] = { L"Media Previous", L"Media Play/Pause", L"Media Next", L"Media Mute" };
                const Key* m = FindName(media[x - 19]);
                c.scan = m->scan;
                c.kind = m->kind;
                c.name = m->name;
            } else {
                continue; // no key there
            }
            l.cells.push_back(std::move(c));
        }
    l.width = float(columns);
    l.height = 6;
    Finish(l);
    Widen(l);
    std::vector<Cell> left;
    if (v4_pro)
        for (unsigned i = 6 * columns; i < rows * columns; i++) {
            Cell c;
            c.led = int(i);
            left.push_back(std::move(c));
        }
    Below(l, left);
    Finish(l);
    return l;
}

Layout FromLamps(bool keyboard, const std::vector<Lamp>& lamps)
{
    const unsigned count = unsigned(std::min<size_t>(lamps.size(), max_cells));
    // The distance to the nearest other lamp, the middle one of them all: a key's width
    std::vector<double> nearest;
    for (unsigned i = 0; i < count; i++) {
        double best = 0;
        for (unsigned j = 0; j < count; j++) {
            double dx = double(lamps[i].x) - lamps[j].x, dy = double(lamps[i].y) - lamps[j].y;
            double d = std::sqrt(dx * dx + dy * dy);
            if (d > 0 && (best == 0 || d < best))
                best = d;
        }
        if (best > 0)
            nearest.push_back(best);
    }
    std::vector<unsigned> chain(count);
    std::iota(chain.begin(), chain.end(), 0u);
    Layout l;
    double unit = 0;
    if (nearest.size() * 2 >= count && !nearest.empty()) {
        std::nth_element(nearest.begin(), nearest.begin() + ptrdiff_t(nearest.size() / 2), nearest.end());
        unit = nearest[nearest.size() / 2];
    }
    // Positions that say nothing (all the same), or that would need a window of kilometers
    bool usable = unit > 0;
    if (usable) {
        uint32_t x0 = lamps[0].x, x1 = x0, y0 = lamps[0].y, y1 = y0;
        for (unsigned i = 0; i < count; i++) {
            x0 = std::min(x0, lamps[i].x), x1 = std::max(x1, lamps[i].x);
            y0 = std::min(y0, lamps[i].y), y1 = std::max(y1, lamps[i].y);
        }
        usable = (x1 - x0) / unit <= 200 && (y1 - y0) / unit <= 200;
        // One long line of lamps: in rows, as a chain is
        if (y0 == y1 && count > 24) {
            usable = false;
            std::stable_sort(chain.begin(), chain.end(), [&](unsigned a, unsigned b) { return lamps[a].x < lamps[b].x; });
        }
    }
    if (!usable)
        l = FromChain(count);
    for (unsigned at = 0; at < count; at++) {
        const unsigned i = chain[at];
        Cell made;
        Cell& c = usable ? made : l.cells[at];
        c.led = int(i);
        if (keyboard && lamps[i].binding)
            if (const Key* k = FindUsage(lamps[i].binding)) {
                c.scan = k->scan;
                c.kind = k->kind;
                c.name = k->name;
            }
        if (usable) {
            c.x = float(lamps[i].x / unit);
            c.y = float(lamps[i].y / unit);
            l.cells.push_back(std::move(made));
        }
    }
    Finish(l);
    return l;
}

Layout Part(const Layout& whole, unsigned first, unsigned count)
{
    Layout l;
    for (const Cell& c : whole.cells)
        if (unsigned(c.led) >= first && unsigned(c.led) - first < count)
            l.cells.push_back(c);
    if (l.cells.size() == whole.cells.size())
        return whole;
    bool chain = !whole.keys && std::all_of(l.cells.begin(), l.cells.end(), [](const Cell& c) { return c.name.empty(); });
    if (chain && !l.cells.empty()) {
        // A part of a strip starts a row of its own
        std::sort(l.cells.begin(), l.cells.end(), [](const Cell& a, const Cell& b) { return a.led < b.led; });
        Layout row = FromChain(unsigned(l.cells.size()));
        for (size_t i = 0; i < l.cells.size(); i++) {
            l.cells[i].x = row.cells[i].x;
            l.cells[i].y = row.cells[i].y;
        }
    }
    Finish(l);
    return l;
}

float CellSize(const Layout& layout, float width, float height)
{
    constexpr float smallest = 14.f, readable = 26.f, largest = 46.f;
    if (layout.width <= 0 || layout.height <= 0)
        return largest;
    float size = std::min(largest, width / layout.width);
    // Too high: smaller, but not so small that a label no longer fits; then it scrolls
    if (size * layout.height > height)
        size = std::min(size, std::max(readable, height / layout.height));
    return std::max(size, smallest);
}

int Next(const Layout& layout, int from, int dx, int dy)
{
    const auto& cells = layout.cells;
    if (from < 0 || from >= int(cells.size()))
        return cells.empty() ? -1 : 0;
    const Cell& a = cells[size_t(from)];
    const float ax = a.x + a.w / 2, ay = a.y + a.h / 2;
    int best = from;
    float best_score = 0;
    for (int i = 0; i < int(cells.size()); i++) {
        if (i == from)
            continue;
        const Cell& b = cells[size_t(i)];
        // How far along, and how far to the side of it (nothing while the two overlap)
        float along = dx ? (b.x + b.w / 2 - ax) * float(dx) : (b.y + b.h / 2 - ay) * float(dy);
        float gap = dx ? std::max({ b.y - (a.y + a.h), a.y - (b.y + b.h), 0.f }) : std::max({ b.x - (a.x + a.w), a.x - (b.x + b.w), 0.f });
        float center = dx ? std::fabs(b.y + b.h / 2 - ay) : std::fabs(b.x + b.w / 2 - ax);
        bool overlaps = dx ? b.y < a.y + a.h - 0.3f && b.y + b.h > a.y + 0.3f : b.x < a.x + a.w - 0.05f && b.x + b.w > a.x + 0.05f;
        if (along < 0.3f || (dx && !overlaps))
            continue;
        float score = along + (overlaps ? 0.f : 1.f + 2.f * gap) + 0.2f * center;
        if (best == from || score < best_score) {
            best = i;
            best_score = score;
        }
    }
    return best;
}

bool Picked(Pick pick, const Layout& layout, size_t index)
{
    if (index >= layout.cells.size())
        return false;
    const Cell& c = layout.cells[index];
    switch (pick) {
    case Pick::All: return true;
    case Pick::Letters: return c.kind == Kind::Letter;
    case Pick::Numbers: return c.kind == Kind::Digit;
    case Pick::Wasd: return c.scan == 0x11 || c.scan == 0x1E || c.scan == 0x1F || c.scan == 0x20;
    case Pick::Arrows: return c.kind == Kind::Arrow;
    case Pick::FunctionKeys: return c.kind == Kind::Function;
    case Pick::Modifiers: return c.kind == Kind::Modifier;
    case Pick::Numpad: return c.kind == Kind::Numpad;
    default: break;
    }
    // By their place along the chain
    int before = 0;
    for (const Cell& o : layout.cells)
        before += o.led < c.led;
    switch (pick) {
    case Pick::EveryOther: return before % 2 == 0;
    case Pick::FirstHalf: return before < int(layout.cells.size() + 1) / 2;
    case Pick::SecondHalf: return before >= int(layout.cells.size() + 1) / 2;
    default: return false;
    }
}

} // namespace lighting::keylayout
