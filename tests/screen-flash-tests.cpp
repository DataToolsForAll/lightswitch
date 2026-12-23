// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The Screen effect's guard against flashing pictures (Lightswitch/lighting/ScreenFlash.hpp), with
 * made-up pictures, 30 a second as the program takes them: what flashes is held to three flashes a
 * second, and cuts and movement come through exactly as they are. */

#include "lighting/ScreenFlash.hpp"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <vector>

namespace {

using screen_colors::FlashHold;
using screen_colors::Grid;

int failed = 0;

void Check(bool ok, const char* what, const std::string& detail = {})
{
    if (!ok) {
        failed++;
        std::printf("FAIL: screen flashes: %s%s%s\n", what, detail.empty() ? "" : ": ", detail.c_str());
    }
}

constexpr unsigned kColumns = 24;
constexpr uint32_t kFrame = 33;

uint32_t Grey(float v)
{
    return uint32_t(std::lround(std::clamp(v, 0.f, 1.f) * 255.f)) * 0x010101u;
}

/// A picture made of its columns; the overall color is their even mean here
Grid Picture(const std::function<uint32_t(unsigned)>& column)
{
    Grid g;
    g.columns = kColumns;
    g.rows = 1;
    unsigned sum[3] = {};
    for (unsigned i = 0; i < kColumns; i++) {
        const uint32_t c = column(i);
        g.cells.push_back(c);
        for (int k = 0; k < 3; k++)
            sum[k] += c >> (16 - 8 * k) & 255;
    }
    g.overall = (sum[0] / kColumns) << 16 | (sum[1] / kColumns) << 8 | sum[2] / kColumns;
    return g;
}

/// Flashes in the worst second of one color's light: pairs of opposing changes of a tenth or more
struct Count
{
    float low = 0.f, high = 0.f;
    bool up = false, begun = false;
    std::vector<uint32_t> ups, downs;
    void See(uint32_t t, float v)
    {
        if (!begun) {
            low = high = v;
            begun = true;
        }
        if (up) {
            high = std::max(high, v);
            if (v <= high - 0.1f) {
                up = false;
                low = v;
                downs.push_back(t);
            }
        } else {
            low = std::min(low, v);
            if (v >= low + 0.1f) {
                up = true;
                high = v;
                ups.push_back(t);
            }
        }
    }
    int Worst() const
    {
        int worst = 0;
        auto within = [](const std::vector<uint32_t>& all, uint32_t start) {
            return int(std::count_if(all.begin(), all.end(), [start](uint32_t t) { return t >= start && t < start + 1000; }));
        };
        for (const auto* starts : { &ups, &downs })
            for (uint32_t start : *starts)
                worst = std::max(worst, std::min(within(ups, start), within(downs, start)));
        return worst;
    }
};

struct Result
{
    int worst = 0;       ///< of every column and the overall color, in each of the three colors
    int differing = 0;   ///< pictures that came through changed
    float last_swing = 0.f; ///< how far the first column's light still moved in the last second
    bool held_at_end = false;
};

/// `seconds` of a film through the guard. `eased`: glided from one picture to the next as the program does
Result Play(float seconds, bool eased, const std::function<Grid(float)>& film, uint32_t start = 1000)
{
    FlashHold hold;
    Result r;
    std::vector<Count> counts((kColumns + 1) * 3);
    std::vector<float> state((kColumns + 1) * 3, -1.f);
    float low = 1.f, high = 0.f;
    const int frames = int(seconds * 1000.f / kFrame);
    for (int f = 0; f < frames; f++) {
        const uint32_t now = start + uint32_t(f) * kFrame;
        Grid want = film(float(f) * kFrame / 1000.f);
        if (eased)
            for (unsigned i = 0; i <= kColumns; i++) {
                uint32_t& c = i < kColumns ? want.cells[i] : want.overall;
                uint32_t out = 0;
                for (unsigned k = 0; k < 3; k++) {
                    float& s = state[i * 3 + k];
                    const float v = float(c >> (16 - 8 * k) & 255);
                    s = s < 0.f ? v : s + (v - s) * (1.f - std::exp(-float(kFrame) / 100.f));
                    out |= uint32_t(std::lround(s)) << (16 - 8 * k);
                }
                c = out;
            }
        const Grid shown = hold.Pass(want, now);
        r.differing += !(shown == want);
        for (unsigned i = 0; i <= kColumns; i++)
            for (unsigned k = 0; k < 3; k++)
                counts[i * 3 + k].See(uint32_t(f) * kFrame, float((i < kColumns ? shown.cells[i] : shown.overall) >> (16 - 8 * k) & 255) / 255.f);
        if (f >= frames - 30) {
            low = std::min(low, float(shown.cells[0] & 255) / 255.f);
            high = std::max(high, float(shown.cells[0] & 255) / 255.f);
        }
    }
    for (const Count& c : counts)
        r.worst = std::max(r.worst, c.Worst());
    r.last_swing = high - low;
    r.held_at_end = hold.Holding();
    return r;
}

} // namespace

int ScreenFlashTests()
{
    failed = 0;
    auto whole = [](uint32_t c) { return Picture([c](unsigned) { return c; }); };
    auto blink = [](float t, float hz) { return std::fmod(t * hz, 1.f) < 0.5f; };

    // A picture that flashes, in several paces and colors, taken as it is and eased
    for (float hz : { 4.f, 5.f, 7.f, 10.f, 15.f })
        for (bool eased : { false, true }) {
            const std::string at = std::to_string(int(hz)) + " a second" + (eased ? ", eased" : "");
            Result r = Play(8.f, eased, [&](float t) { return whole(blink(t, hz) ? 0xFFFFFF : 0); });
            Check(r.worst <= 3, "black and white: at most three flashes a second", at + ": " + std::to_string(r.worst));
            Check(r.last_swing < 0.1f, "... and then an even light", at + ": " + std::to_string(r.last_swing));
            r = Play(8.f, eased, [&](float t) { return whole(blink(t, hz) ? 0xFF0000 : 0x0000FF); });
            Check(r.worst <= 3, "red and blue: at most three flashes a second", at + ": " + std::to_string(r.worst));
        }
    // (the tests' own measure sees a flash where there is no guard)
    {
        Count count;
        for (int f = 0; f < 90; f++)
            count.See(uint32_t(f) * kFrame, blink(float(f) * kFrame / 1000.f, 10.f) ? 1.f : 0.f);
        Check(count.Worst() >= 9, "ten flashes a second are seen as such");
    }
    // The clock of the milliseconds runs over in the middle of it
    Check(Play(8.f, true, [&](float t) { return whole(blink(t, 10.f) ? 0xFFFFFF : 0); }, 0u - 3000u).worst <= 3, "while the clock wraps");

    // Films: they come through as they are, to the last color
    auto same = [](const char* what, float seconds, const std::function<Grid(float)>& film) {
        for (bool eased : { false, true }) {
            const Result r = Play(seconds, eased, film);
            Check(r.differing == 0, what, std::to_string(r.differing) + " pictures changed" + (eased ? ", eased" : ""));
        }
    };
    same("one cut, from dark to light", 6.f, [&](float t) { return whole(t < 3.f ? 0x101010 : 0xF0E0D0); });
    same("a cut every 0.4 s, dark and light in turn", 10.f, [&](float t) { return whole(int(t / 0.4f) % 2 ? 0xF0E0D0 : 0x101020); });
    same("two flashes a second", 10.f, [&](float t) { return whole(blink(t, 2.f) ? 0xFFFFFF : 0); });
    auto bar = [](float t, float crossings) {
        const float at = std::fmod(t * crossings, 1.f) * kColumns;
        return Picture([at](unsigned i) {
            float d = std::fabs(float(i) + 0.5f - at);
            d = std::min(d, float(kColumns) - d);
            return Grey(0.05f + 0.95f * std::clamp(3.f - d, 0.f, 1.f));
        });
    };
    same("a light bar that crosses the picture in four seconds", 10.f, [&](float t) { return bar(t, 0.25f); });
    same("... and five times in two seconds", 10.f, [&](float t) { return bar(t, 2.5f); });
    auto stripes = [](float t, float per_second) {
        return Picture([=](unsigned i) { return Grey(0.5f + 0.5f * std::sin(6.2831853f * (float(i) / 6.f - t * per_second))); });
    };
    same("stripes that move slowly", 10.f, [&](float t) { return stripes(t, 0.5f); });
    same("... and fast, each column light and dark eight times a second", 10.f, [&](float t) { return stripes(t, 8.f); });
    // A picture that shakes: the edge of a building before the sky, two columns to and fro
    same("a picture that shakes six times a second", 10.f, [&](float t) {
        const float edge = 12.f + std::sin(6.2831853f * 6.f * t);
        return Picture([edge](unsigned i) { return Grey(0.4f + 0.3f * std::clamp(float(i) + 1.f - edge, 0.f, 1.f)); });
    });

    // Only the part that flashes is held; when it stops, the lights follow again
    {
        FlashHold hold;
        bool others = true, held = false, after = true;
        for (int f = 0; f < 240; f++) {
            const float t = float(f) * kFrame / 1000.f;
            const Grid want = Picture([&](unsigned i) { return i < 6 ? (t < 4.f ? (blink(t, 10.f) ? 0xFFFFFFu : 0u) : 0x204060u) : 0x806040u; });
            const Grid shown = hold.Pass(want, uint32_t(f) * kFrame);
            for (unsigned i = 6; i < kColumns; i++)
                others &= shown.cells[i] == want.cells[i];
            held |= t < 4.f && hold.Holding();
            if (t > 6.f)
                after &= shown == want;
        }
        Check(held && others, "the quarter that flashes is held, the others aren't");
        Check(after, "two seconds after the flashing the lights follow exactly");
    }

    // Anything at all: jumps between random colors at random moments, on a clock that is not even
    std::mt19937 dice(12);
    int worst = 0;
    for (int run = 0; run < 400; run++) {
        const unsigned pace = 1 + dice() % 6;
        uint32_t color = 0;
        const Result r = Play(12.f, run % 2 != 0, [&](float) {
            if (dice() % pace == 0)
                color = dice() % 3 ? Grey(float(dice() % 5) / 4.f) : dice() & 0xFFFFFF;
            return whole(color);
        });
        worst = std::max(worst, r.worst);
    }
    Check(worst <= 3, "random jumps: never more than three flashes in any second", std::to_string(worst));

    // A picture with fewer columns than quarters, and one that changes its shape
    {
        FlashHold hold;
        Grid small;
        small.columns = 1;
        small.cells = { 0x123456 };
        small.overall = 0x654321;
        Check(hold.Pass(small, 0) == small && hold.Pass(Grid {}, 10) == Grid {} && hold.Pass(whole(0xFFFFFF), 20) == whole(0xFFFFFF),
              "one column, none, and another shape");
    }
    return failed;
}
