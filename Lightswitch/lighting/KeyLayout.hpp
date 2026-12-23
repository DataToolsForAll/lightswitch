// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_KEYLAYOUT_HPP_
#define LIGHTING_KEYLAYOUT_HPP_

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

/**
 * Where a zone's LEDs are, for the "Key colors" window: a keyboard's keys as they lie on it, any
 * other LEDs in their matrix, at their positions or in chain order. Pure decisions from what the
 * devices said; nothing here talks to a device.
 */
namespace lighting::keylayout {

enum class Kind : uint8_t
{
    None, ///< no key of a keyboard: a strip's LED, a logo, a light bar
    Letter,
    Digit,
    Function,
    Modifier,
    Numpad,
    Arrow,
    Other,
};

/// One key of a keyboard, by the place it has on a US keyboard
struct Key
{
    const wchar_t* name;  ///< OpenRGB's name for it, without its "Key: "
    uint8_t usage;        ///< on the HID keyboard page
    uint16_t scan;        ///< PC scan code (set 1), 0x100 added for the ones sent with E0
    uint16_t razer;       ///< row << 8 | column in Razer's key matrix, 0xFFFF: no fixed place
    Kind kind;
};

const Key* FindUsage(unsigned usage);
const Key* FindScan(unsigned scan);
const Key* FindName(const std::wstring& name);
const Key* FindRazer(unsigned row, unsigned column);

struct Cell
{
    int led = 0;                ///< within the whole zone
    float x = 0, y = 0;         ///< in keys: a plain key is 1 x 1
    float w = 1, h = 1;
    uint16_t scan = 0;          ///< which key it is (Key::scan); 0: none, or one we can't tell
    Kind kind = Kind::None;
    std::wstring name;          ///< the device's own name for the LED; may be empty
};

struct Layout
{
    std::vector<Cell> cells; ///< in reading order: by row, then left to right
    float width = 0, height = 0;
    bool keys = false; ///< a keyboard: most of the cells are keys we can name
    bool shared = false; ///< several keys lie over one light, and change with it
};

/// Which key prints `character` on the keyboard layout in use (a scan code), 0: none
using ScanOf = std::function<unsigned(wchar_t character)>;

/// `count` LEDs in chain order, in rows as wide as suits their number
Layout FromChain(unsigned count);

/**
 * OpenRGB's matrix map: `height` rows of `width` LED numbers within the zone (0xFFFFFFFF: nothing
 * there), and the zone's LED names ("Key: A"), which may be missing. LEDs the matrix leaves out come
 * in rows below it. A keyboard OpenRGB describes in another language has that language's names
 * at its places; `scan_of` tells which keys those are.
 */
Layout FromMatrix(unsigned width, unsigned height, const std::vector<uint32_t>& map, unsigned count,
                  const std::vector<std::wstring>& names, const ScanOf& scan_of = {});

/// A device driven with Razer's own protocol: `rows` x `columns`, LED numbers row by row. A keyboard
/// whose matrix has the places of Razer's SDK shows its keys; any other shows the whole grid. Models
/// known to have their lights elsewhere than in a row, or fewer lights than keys, are shown as they are.
Layout FromRazer(bool keyboard, uint16_t pid, unsigned rows, unsigned columns);

/// One lamp of a LampArray device, as it describes it
struct Lamp
{
    uint32_t x = 0, y = 0;  ///< micrometers from the device's left, back corner
    uint32_t binding = 0;   ///< the key it belongs to (a keyboard page usage), 0: none
};
Layout FromLamps(bool keyboard, const std::vector<Lamp>& lamps);

/// Only LEDs `first` to `first` + `count` - 1 (one part of a split zone), moved to the corner
Layout Part(const Layout& whole, unsigned first, unsigned count);

/**
 * How large a plain key is drawn (in the units of `width` and `height`, the room there is): as large
 * as fits up to `largest`, and at least large enough to click, so a big layout is scrolled instead.
 */
float CellSize(const Layout& layout, float width, float height);

/// The cell an arrow key goes to from `from`; the same one at the edge. dx, dy: -1, 0 or 1.
int Next(const Layout& layout, int from, int dx, int dy);

/// The ready-made selections
enum class Pick
{
    All,
    Letters,
    Numbers,
    Wasd,
    Arrows,
    FunctionKeys,
    Modifiers,
    Numpad,
    EveryOther, ///< the next three: for zones that are no keyboard
    FirstHalf,
    SecondHalf,
};
/// Whether cell `index` belongs to it
bool Picked(Pick pick, const Layout& layout, size_t index);

} // namespace lighting::keylayout

#endif // LIGHTING_KEYLAYOUT_HPP_
