// SPDX-License-Identifier: GPL-3.0-or-later
/* What the Lian Li Universal Screen's LCD shows: a picture or animated GIF from a file, or a
 * page of system readings drawn by Lightswitch. Rendered on its own thread into the panel's
 * 480 x 1920 JPEG frames and handed to the Lian Li manager. */

#ifndef LIGHTING_SCREENPANEL_HPP_
#define LIGHTING_SCREENPANEL_HPP_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lianli {
class Manager;
}

namespace screen {

enum class Mode : int
{
    Off = 0,    ///< leave the panel alone
    Picture,    ///< an image or GIF file
    Stats,      ///< clock, CPU, RAM, GPU
};

/// How the panel is mounted; the panel itself is 480 wide and 1920 tall
enum class Rotation : int
{
    Right = 0,      ///< horizontal, picture turned clockwise onto the panel
    Left,           ///< horizontal, the other way round
    Upright,        ///< vertical, as the panel's own orientation
    UpsideDown,     ///< vertical, turned 180 degrees
};
const wchar_t* RotationName(Rotation r);
const wchar_t* ModeName(Mode m);

/// Part of a picture, in its pixels (w or h zero: the whole picture)
struct Crop
{
    double x = 0, y = 0, w = 0, h = 0;
    bool operator==(const Crop&) const = default;
};

/// The parts of the stats page; the clock (with the date) counts as one of them
enum class StatsTile : int
{
    Clock = 0,
    Cpu,
    Gpu,
    Memory,
    Network,
    Count
};
const wchar_t* StatsTileName(StatsTile t); ///< "Clock and date", "CPU", ...

enum class ClockFormat : int
{
    System = 0, ///< as Windows shows the time
    Hours12,
    Hours24,
};

/// What the stats page shows and how. The default is the page as it always was.
struct StatsOptions
{
    /// Shown, in this order (left to right on a horizontal screen, top to bottom on a vertical one)
    std::vector<StatsTile> tiles = { StatsTile::Clock, StatsTile::Cpu, StatsTile::Gpu, StatsTile::Memory, StatsTile::Network };
    bool fahrenheit = false;
    ClockFormat clock = ClockFormat::System;
    std::optional<uint32_t> accent; ///< 0xRRGGBB for every tile; none: each tile its own colour
    bool operator==(const StatsOptions&) const = default;

    /// "clock,cpu,gpu,ram,net": the stored form of `tiles`
    std::wstring EncodeTiles() const;
    /// Unknown or repeated names are skipped; nothing usable gives the default list
    static std::vector<StatsTile> DecodeTiles(const std::wstring& text);
};

/// Looks of the stats page still being tried, reachable only from --render-stats (--net-look,
/// --case-mark). Once the owner has chosen, the others go with this.
struct StatsLookTrial
{
    enum class NetLook { Asked, Lean, Columns } net = NetLook::Asked;
    enum class CaseMark { Frame, Tower } case_mark = CaseMark::Frame;
};

struct Settings
{
    Mode mode = Mode::Off;
    std::wstring picture;   ///< file path for Mode::Picture
    Rotation rotation = Rotation::Right;
    std::wstring background;    ///< picture behind the stats page (empty: plain dark)
    Crop background_crop;       ///< the part of it that fills the screen
    StatsOptions stats;
    bool operator==(const Settings&) const = default;
};

class Panel
{
public:
    explicit Panel(lianli::Manager& lcd);
    ~Panel();
    Panel(const Panel&) = delete;
    Panel& operator=(const Panel&) = delete;

    void Set(const Settings& settings);
    /// One line for the setup window: "Picture: cat.gif (24 frames)", "Stats", an error
    std::wstring Status() const;

    /// Renders one stats page (as sent to the panel) to a JPEG file: for looking at the design
    /// without a panel. Network history is made up, so the graph has something to show.
    static bool RenderToFile(const std::wstring& path, Rotation rotation, const StatsOptions& options = {}, StatsLookTrial trial = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace screen

#endif // LIGHTING_SCREENPANEL_HPP_
