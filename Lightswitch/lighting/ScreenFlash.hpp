// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_SCREENFLASH_HPP_
#define LIGHTING_SCREENFLASH_HPP_

/**
 * Keeps the Screen effect from passing on a flashing picture. Lights that flash more than three
 * times a second can set off a seizure in photosensitive people (WCAG 2.2, "Three Flashes or Below
 * Threshold": a flash is a pair of opposing changes of a tenth of full light or more, over a
 * quarter of what is seen). The music effects have a guard for each light (MusicMath.hpp); here the
 * picture itself is looked at, so that a film's cuts and movement go through untouched:
 *
 * The picture's quarters, side by side, and its overall color are each watched on their own. What
 * counts is the light of a whole quarter: something that moves across makes one column lighter and
 * another darker, a flash lifts them together. Where a fourth rise begins within a second, that
 * part only drifts towards the picture, so slowly that a flashing one becomes its even middle. It
 * follows again, gliding, as soon as no more than two rises were made in the last second.
 */
#include "ScreenColors.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace screen_colors {

class FlashHold
{
public:
    /// What may be shown of `wanted` at `now` (in milliseconds; it may wrap)
    Grid Pass(const Grid& wanted, uint32_t now)
    {
        const size_t n = wanted.cells.size();
        const float dt = begun ? std::min(1.f, float(now - last) / 1000.f) : 0.f;
        if (!begun || shown.size() != n + 1)
            Begin(wanted, now);
        last = now;
        Grid out = wanted;
        for (size_t p = 0; p < parts.size(); p++) {
            const auto [from, to] = Cells(p, n);
            Part& part = parts[p];
            if (from == to)
                continue;
            Rgb mean {};
            for (size_t i = from; i < to; i++)
                for (size_t c = 0; c < 3; c++)
                    mean[c] += shown[i][c] / float(to - from);
            const State state = part.Look(Mean(wanted, from, to), mean, now);
            for (size_t i = from; i < to; i++) {
                const Rgb want = Split(i < n ? wanted.cells[i] : wanted.overall);
                Rgb& is = shown[i];
                if (state == State::Follows) {
                    is = want;
                    continue;
                }
                const float k = 1.f - std::exp(-dt / (state == State::Held ? held_seconds : glide_seconds));
                for (size_t c = 0; c < 3; c++)
                    is[c] += (want[c] - is[c]) * k;
                (i < n ? out.cells[i] : out.overall) = Join(is);
            }
        }
        return out;
    }
    /// Part of the picture is held back now (for the tests)
    bool Holding() const
    {
        return std::any_of(parts.begin(), parts.end(), [](const Part& p) { return p.state == State::Held; });
    }

private:
    static constexpr uint32_t second = 1100;    ///< and a little more: a rise is seen one picture sooner or later
    static constexpr float step = 0.06f;        ///< a rise this large counts, a little before it is a flash's
    /// So slow that the fourth rise, begun before it was held, can't be up by a tenth and down again within the second
    static constexpr float held_seconds = 3.f;
    static constexpr float glide_seconds = 0.1f;
    static constexpr uint32_t glide_ms = 600;   ///< by then it has arrived

    using Rgb = std::array<float, 3>; ///< 0-1 each, as the lights are given them
    enum class State
    {
        Follows,
        Held,
        Glides, ///< back to following
    };

    struct Part
    {
        /// Whether a color's light goes up or down, and from where
        struct Turn
        {
            float low = 0.f, high = 0.f;
            bool up = false;
            std::array<uint32_t, 3> rises {}; ///< when the last three began
            size_t next = 0;
            bool Rises(float v)
            {
                if (up) {
                    high = std::max(high, v);
                    if (v <= high - step) {
                        up = false;
                        low = v;
                    }
                    return false;
                }
                low = std::min(low, v);
                if (v < low + step)
                    return false;
                up = true;
                high = v;
                return true;
            }
            void Count(uint32_t now)
            {
                rises[next] = now;
                next = (next + 1) % rises.size();
            }
            /// (`rises[next]` is the oldest of the three, the one after it the second)
            bool ThreeWithin(uint32_t now) const { return now - rises[next] < second; }
        };
        std::array<Turn, 3> color;   ///< as the picture has it
        std::array<Turn, 3> showing; ///< as the lights show it, while that differs
        State state = State::Follows;
        uint32_t since = 0;

        void Begin(const Rgb& v, uint32_t now)
        {
            *this = {};
            for (size_t c = 0; c < 3; c++) {
                color[c].low = color[c].high = v[c];
                color[c].rises.fill(now - second);
            }
        }
        State Look(const Rgb& v, const Rgb& is, uint32_t now)
        {
            bool fourth = false;
            // What the lights did last: a rise while they drift is one too, and one while they glide
            // comes a moment after the picture's
            for (size_t c = 0; c < 3 && state != State::Follows; c++)
                if (showing[c].Rises(is[c])) {
                    if (state == State::Held)
                        color[c].Count(now);
                    else
                        color[c].rises[(color[c].next + 2) % 3] = now;
                }
            for (size_t c = 0; c < 3; c++)
                if (color[c].Rises(v[c])) {
                    fourth |= color[c].ThreeWithin(now);
                    color[c].Count(now);
                }
            if (fourth) {
                if (state == State::Follows)
                    for (size_t c = 0; c < 3; c++) {
                        showing[c].low = showing[c].high = is[c];
                        showing[c].up = false;
                    }
                state = State::Held;
            } else if (state == State::Held && std::none_of(color.begin(), color.end(), [now](const Turn& t) { return t.ThreeWithin(now); })) {
                state = State::Glides;
                since = now;
                for (Turn& t : color)
                    t.Count(now); // (the way back may be a rise itself)
            } else if (state == State::Glides && now - since >= glide_ms) {
                state = State::Follows;
            }
            return state;
        }
    };

    static Rgb Split(uint32_t c) { return { float(c >> 16 & 255) / 255.f, float(c >> 8 & 255) / 255.f, float(c & 255) / 255.f }; }
    static uint32_t Join(const Rgb& c)
    {
        auto byte = [](float v) { return uint32_t(std::lround(std::clamp(v, 0.f, 1.f) * 255.f)); };
        return byte(c[0]) << 16 | byte(c[1]) << 8 | byte(c[2]);
    }
    /// The colors of a part: a quarter of the columns, or (the last part) the overall color, which
    /// stands behind the columns
    static std::pair<size_t, size_t> Cells(size_t part, size_t columns)
    {
        if (part == quarters)
            return { columns, columns + 1 };
        return { columns * part / quarters, columns * (part + 1) / quarters };
    }
    static Rgb Mean(const Grid& g, size_t from, size_t to)
    {
        Rgb sum {};
        for (size_t i = from; i < to; i++) {
            const Rgb v = Split(i < g.cells.size() ? g.cells[i] : g.overall);
            for (size_t c = 0; c < 3; c++)
                sum[c] += v[c] / float(to - from);
        }
        return sum;
    }
    void Begin(const Grid& g, uint32_t now)
    {
        const size_t n = g.cells.size();
        shown.assign(n + 1, {});
        for (size_t p = 0; p < parts.size(); p++)
            if (const auto [from, to] = Cells(p, n); from != to)
                parts[p].Begin(Mean(g, from, to), now);
        for (size_t i = 0; i <= n; i++)
            shown[i] = Split(i < n ? g.cells[i] : g.overall);
        begun = true;
    }

    static constexpr size_t quarters = 4;
    std::array<Part, quarters + 1> parts;
    std::vector<Rgb> shown;
    uint32_t last = 0;
    bool begun = false;
};

} // namespace screen_colors

#endif // LIGHTING_SCREENFLASH_HPP_
