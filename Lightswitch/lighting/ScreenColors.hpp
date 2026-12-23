// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The Screen effect's colors: what the main display shows, made small.
 *
 * A thread of its own copies the main display's picture through DXGI's desktop duplication
 * (on the graphics card, shrunk there by its mipmaps, so only a few hundred pixels come back to
 * the processor) about 30 times a second, and keeps a coarse grid of its colors, eased from
 * one picture to the next so the lights glide rather than flicker. An HDR desktop comes as
 * linear light and is brought back to what SDR white is on that display. Where the display is
 * driven by another graphics card than this program is given (some laptops with two), Windows
 * refuses that; then the picture is taken the slow way, through GDI, a few times a second.
 * Nothing is kept or sent anywhere: the grid is the only thing that leaves the thread. */

#ifndef LIGHTING_SCREENCOLORS_HPP_
#define LIGHTING_SCREENCOLORS_HPP_

#include "WinSdk.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace screen_colors {

/// The picture, `columns` across and `rows` down, as 0xRRGGBB
struct Grid
{
    unsigned columns = 0, rows = 0;
    std::vector<uint32_t> cells;
    /// The color across the whole picture (its vivid parts count most)
    uint32_t overall = 0;
    /// The color of the picture at `x` from its left edge (0) to its right (1): that column, top to bottom
    uint32_t At(float x) const;
    bool operator==(const Grid&) const = default;
};

/// Pure parts, for the tests: a grid of linear-light colors (0-1 each) made into the Grid the
/// lights show: the columns and the whole, the vivid parts weighed most, a little more saturated
struct Linear
{
    float r = 0, g = 0, b = 0;
};
Grid Summarize(unsigned columns, unsigned rows, const std::vector<Linear>& cells);
/// Which way the display is turned, clockwise (DXGI hands out the picture as the panel has it, so
/// that of a turned display lies on its side)
enum class Turn
{
    None,
    Quarter,
    Half,
    ThreeQuarters,
};
/// The cells as they are seen on a turned display; `columns` and `rows` become those of the result
void Upright(Turn turn, std::vector<Linear>& cells, unsigned& columns, unsigned& rows);
/// The picture in `area` of a device context, `columns` across, as linear light: how the desktop is
/// taken where it can't be duplicated. False when Windows refuses (the lock screen).
bool ShrinkFrom(HDC from, const RECT& area, unsigned columns, std::vector<Linear>& cells, unsigned& across, unsigned& down);
/// sRGB 0-255 to linear light, and back
float ToLinear(uint8_t v);
uint8_t ToSrgb(float linear);

class Sampler
{
public:
    Sampler() = default;
    ~Sampler();
    Sampler(const Sampler&) = delete;
    Sampler& operator=(const Sampler&) = delete;

    /// Copying runs while on (and starts from black)
    void Run(bool on);
    bool Running() const { return thread.joinable(); }
    /// Any thread: the copying ends soon, without waiting for it. For when the thread that runs this
    /// hangs elsewhere and won't come to Run(false).
    void Quit() { quit = true; }
    /// The latest grid, eased; nullptr until the first picture
    std::shared_ptr<const Grid> Latest() const;
    /// The display couldn't be copied since the last picture (or at all): without a grid, the
    /// lights show their look's own color. Until then a missing grid is only a moment's wait.
    bool Failed() const { return failed; }
    /// Changes every time a grid with other colors is there (for the caller to render again)
    uint64_t Generation() const { return generation; }

private:
    void Loop();
    std::thread thread;
    std::atomic<bool> quit { false };
    std::atomic<bool> failed { false };
    mutable std::mutex mutex;
    std::shared_ptr<const Grid> latest;
    std::atomic<uint64_t> generation { 0 };
};

} // namespace screen_colors

#endif // LIGHTING_SCREENCOLORS_HPP_
