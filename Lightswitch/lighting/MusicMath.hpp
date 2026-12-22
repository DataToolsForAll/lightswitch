// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* What the Beat and Spectrum effects make of sound: pure, the sound comes in as numbers and the
 * time with it, so the unit tests can play anything to it.
 *
 * Fifty times a second the last 20-45 ms go through a Fourier transform (left and right as one
 * complex signal, so sound that differs between the ears doesn't cancel out) and become 16 bands
 * from low to high notes, evenly spaced as the ear hears them. A gain follows how loud the sound
 * is, so quiet and loud music move the lights alike. A sudden rise of the bass is a beat.
 *
 * What the lights show is worked out for ten settings of the Reaction slider at once (a look has
 * its own), and goes through a guard that lets no light flash more than three times in a second
 * (WCAG 2.2, success criterion 2.3.1), whatever plays and whatever the slider says. */

#ifndef LIGHTING_MUSICMATH_HPP_
#define LIGHTING_MUSICMATH_HPP_

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace music {

constexpr int band_count = 16;     ///< what is heard, low to high
constexpr int position_count = 32; ///< places along a zone, blended from the bands
constexpr int reaction_count = 10; ///< the Reaction slider's steps
/// The part of the look's light that stays on when nothing plays, and under everything that does
constexpr float glow = 0.1f;

/// What the lights show at one Reaction setting. The heights are light: `glow` to 1.
struct Shown
{
    std::array<float, position_count> height {}; ///< Spectrum
    float beat = glow;       ///< Beat
    float second = 0.f;      ///< ... and how much of the second color it has
    float loud = glow;       ///< the overall loudness (Spectrum where there is only one LED)
    float tone = 0.f;        ///< how loud the last seconds were, 0-1 (from the first color to the second)
    float slow = glow;       ///< the overall loudness for slow devices: smoothed, in steps, four a second at most
    float slow_tone = 0.f;
    Shown() { height.fill(glow); }
};

struct Levels
{
    std::array<Shown, reaction_count> at;
    bool moving = false;     ///< false: nothing plays and the lights have come to rest
    uint32_t slow_changes = 0; ///< moves with every change of `slow` or `slow_tone`
    const Shown& For(int reaction) const { return at[size_t(std::clamp((reaction - 1) * reaction_count / 100, 0, reaction_count - 1))]; }
};

/// How much light, and how far from the first color to the second
struct Light
{
    float level = glow, mix = 0.f;
};
/// `slow`: for a device that takes only a few colors a second
inline Light BeatLight(const Shown& s, bool slow)
{
    return slow ? Light { s.slow, s.slow_tone } : Light { s.beat, s.second };
}
/// `x` along the zone; `single`: the zone has one LED
inline Light SpectrumLight(const Shown& s, float x, bool single, bool slow)
{
    if (single)
        return slow ? Light { s.slow, s.slow_tone } : Light { s.loud, s.tone };
    x = std::clamp(x, 0.f, 1.f);
    return { slow ? s.slow : s.height[size_t(std::min(position_count - 1, int(x * position_count)))], x };
}

//---------------------------------------------------------------------------
// The sound's format

enum class Sample
{
    Unknown,
    Float32,
    Int16,
    Int24,  ///< three bytes
    Int32,  ///< (and 24 bits in four bytes: they sit at the top)
};

struct Format
{
    unsigned rate = 0, channels = 0;
    Sample sample = Sample::Unknown;
    unsigned Bytes() const { return sample == Sample::Int16 ? 2u : sample == Sample::Int24 ? 3u : 4u; }
    bool Valid() const { return rate >= 4000 && rate <= 768000 && channels >= 1 && channels <= 32 && sample != Sample::Unknown; }
    bool operator==(const Format&) const = default;
};

/// Frames as Windows hands them out, made into left/right pairs (appended to `out`): of more than
/// two channels every other one goes to each side. Not a number, or far outside, counts as 0.
inline void ToPairs(const uint8_t* data, size_t frames, const Format& f, std::vector<float>& out)
{
    const unsigned bytes = f.Bytes();
    const float scale = f.channels <= 2 ? 1.f : 2.f / float(f.channels);
    out.reserve(out.size() + frames * 2);
    for (size_t i = 0; i < frames; i++) {
        float side[2] = {};
        for (unsigned c = 0; c < f.channels; c++, data += bytes) {
            float v = 0.f;
            switch (f.sample) {
            case Sample::Float32:
                std::memcpy(&v, data, 4);
                if (!(std::fabs(v) <= 64.f))
                    v = 0.f;
                break;
            case Sample::Int16:
                v = float(int16_t(uint16_t(data[0] | data[1] << 8))) / 32768.f;
                break;
            case Sample::Int24:
                v = float(int32_t(uint32_t(data[0]) << 8 | uint32_t(data[1]) << 16 | uint32_t(data[2]) << 24)) / 2147483648.f;
                break;
            case Sample::Int32:
                {
                    int32_t n;
                    std::memcpy(&n, data, 4);
                    v = float(n) / 2147483648.f;
                }
                break;
            default:
                break;
            }
            side[c & 1] += v;
        }
        out.push_back(side[0] * scale);
        out.push_back(f.channels == 1 ? side[0] : side[1] * scale);
    }
}

//---------------------------------------------------------------------------

/// A complex Fourier transform in place; the size is a power of two
class Fourier
{
public:
    explicit Fourier(unsigned size) : n(size), swaps(size), cosine(size), sine(size)
    {
        for (unsigned i = 1, j = 0; i < n; i++) {
            unsigned bit = n >> 1;
            for (; j & bit; bit >>= 1)
                j ^= bit;
            j ^= bit;
            swaps[i] = j;
        }
        // The factors of every stage one after the other: those of the stage of `half` start at `half`
        for (unsigned half = 1; half < n; half *= 2)
            for (unsigned k = 0; k < half; k++) {
                double a = -3.14159265358979323846 * k / half;
                cosine[half + k] = float(std::cos(a));
                sine[half + k] = float(std::sin(a));
            }
    }
    void Run(float* re, float* im) const
    {
        for (unsigned i = 1; i < n; i++)
            if (swaps[i] > i) {
                std::swap(re[i], re[swaps[i]]);
                std::swap(im[i], im[swaps[i]]);
            }
        for (unsigned half = 1; half < n; half *= 2) {
            const float *c = &cosine[half], *s = &sine[half];
            for (unsigned at = 0; at < n; at += half * 2) {
                float *ar = re + at, *ai = im + at, *br = ar + half, *bi = ai + half;
                for (unsigned k = 0; k < half; k++) {
                    float tr = br[k] * c[k] - bi[k] * s[k], ti = br[k] * s[k] + bi[k] * c[k];
                    br[k] = ar[k] - tr;
                    bi[k] = ai[k] - ti;
                    ar[k] += tr;
                    ai[k] += ti;
                }
            }
        }
    }

private:
    unsigned n;
    std::vector<unsigned> swaps;
    std::vector<float> cosine, sine;
};

/**
 * Lets a light (0-1) through, but no more than three flashes in a second. A flash is a rise and a
 * fall of a tenth of full light or more; every rise of half that much is counted here, which also
 * covers devices whose light isn't even over their range. Once three have begun within a second,
 * the light stays low until the first of them is a second ago. It never shows more than asked for.
 */
class FlashGuard
{
public:
    static constexpr float step = 0.05f;
    static constexpr int most = 3;

    explicit FlashGuard(uint32_t window = 50, float start = glow) : low(start), high(start), window(window) { rises.fill(0u - window); }

    /// What may be shown of `v` now
    float Allowed(float v, uint32_t now) const
    {
        return rising || v <= low + step || now - rises[next] >= window ? v : low + step;
    }
    /// `v` is shown (at most what was allowed). True when a counted rise begins with it.
    bool Show(float v, uint32_t now)
    {
        if (rising) {
            // (a slow rise counts from where it has become a fifth, and a quick one from its last big step:
            // by then it is seen, in any color)
            if (v > high && (high <= low + 4 * step || v > high + step))
                rises[(next + most - 1) % most] = now;
            high = std::max(high, v);
            if (v < high - step) {
                rising = false;
                low = v;
            }
            return false;
        }
        low = std::min(low, v);
        if (v <= low + step)
            return false;
        rising = true;
        high = v;
        rises[next] = now;
        next = (next + 1) % most;
        return true;
    }

private:
    float low, high;
    bool rising = false;
    std::array<uint32_t, most> rises;
    unsigned next = 0;
    uint32_t window;
};

/// How loud the loud parts are at the moment, in decibels: up to a louder sound within a beat or
/// two, down to a quieter one over some seconds, and never down to the noise of a silent input
class Gain
{
public:
    static constexpr float floor_db = -55.f;

    void Hear(float db, float dt)
    {
        top += (std::max(db, floor_db) - top) * (1.f - std::exp(-dt / (db > top ? 0.15f : 6.f)));
    }
    /// 0-1: from `range` below that to it
    float Height(float db, float range) const { return std::clamp((db - top + range) / range, 0.f, 1.f); }

private:
    float top = -20.f;
};

/// A beat: the bass jumps up by much more than it usually moves
class BeatFinder
{
public:
    struct Found
    {
        bool beat = false, strong = false;
    };
    static constexpr float min_gap = 0.24f; ///< seconds (250 beats a minute)

    Found Hear(float bass_db, bool audible, float dt)
    {
        const float rise = bass_db - std::min({ before[0], before[1], before[2] });
        const float sudden = std::clamp(bass_db - before[1], 0.f, 24.f); // (against two steps ago)
        before = { bass_db, before[0], before[1] };
        since += dt;
        Found f;
        if (audible && !above && since >= min_gap && rise >= 4.f && sudden > 4.f + 2.6f * usual) {
            f.beat = true;
            weak++;
            // Stronger than the last ones, or one in four of beats that are all alike
            f.strong = weak >= 4 || (weak >= 2 && sudden > strength * 1.5f);
            if (f.strong)
                weak = 0;
            strength += (sudden - strength) * 0.3f;
            since = 0.f;
            above = true;
        } else if (sudden < 2.f) {
            above = false; // (one rise is one beat, however long it takes)
        }
        usual += (std::min(sudden, 8.f) - usual) * (1.f - std::exp(-dt / 1.5f));
        return f;
    }

private:
    std::array<float, 3> before { -90.f, -90.f, -90.f };
    float usual = 1.f, strength = 12.f, since = 1.f;
    int weak = 3; // (the first beat is a strong one)
    bool above = false;
};

/// Sound in, light out
class Analyzer
{
public:
    explicit Analyzer(unsigned sample_rate)
        : sound_rate(sample_rate), skip(std::max(1u, (sample_rate + 24000) / 48000)), rate(float(sample_rate) / float(skip)),
          size(rate >= 30000 ? 2048u : rate >= 15000 ? 1024u : 512u), hop(std::max(1u, unsigned(rate * 0.02f + 0.5f))),
          dt(float(hop) / rate), fourier(size), window(size), ring(size * 2), re(size), im(size),
          reactions(reaction_count, Reaction(uint32_t(std::ceil(1.f / dt - 0.01f)) + 1)) // (a step more: the lights are sent 25 times a second)
    {
        for (unsigned i = 0; i < size; i++)
            window[i] = 0.5f - 0.5f * std::cos(6.2831853f * float(i) / float(size));
        // The bands' edges, in bins of the transform: 40 Hz to 16 kHz, or as far as the sound goes
        const float top = std::min(16000.f, rate * 0.45f);
        for (int b = 0; b <= band_count; b++)
            edges[b] = Edge(b, top) * float(size) / rate;
        for (int b = 0; b < band_count; b++) // (music has less in its high notes: evened out a little)
            tilt[b] = 1.5f * std::log2(std::sqrt(Edge(b, top) * Edge(b + 1, top)) / 1000.f);
        for (int r = 0; r < reaction_count; r++)
            reactions[r].Set(float(r) / float(reaction_count - 1), dt);
    }

    /// Left/right pairs, as they come
    void Hear(const float* pairs, size_t frames)
    {
        for (size_t i = 0; i < frames; i++) {
            sum[0] += pairs[i * 2];
            sum[1] += pairs[i * 2 + 1];
            if (++summed < skip)
                continue;
            float l = std::clamp(sum[0] / float(skip), -4.f, 4.f), r = std::clamp(sum[1] / float(skip), -4.f, 4.f);
            sum[0] = sum[1] = 0.f;
            summed = 0;
            ring[at * 2] = l;
            ring[at * 2 + 1] = r;
            at = (at + 1) % size;
            if (std::max(std::fabs(l), std::fabs(r)) >= audible)
                heard = size; // (something is in the window until it has moved out of it)
            else if (heard)
                heard--;
            if (++fresh >= hop) {
                fresh = 0;
                if (heard || shown.moving) // (an app that plays silence costs next to nothing)
                    Step();
            }
        }
    }

    /// Time passes and no sound comes at all
    void Rest(float seconds)
    {
        if (heard) {
            std::fill(ring.begin(), ring.end(), 0.f);
            heard = 0;
        }
        fresh = 0;
        for (int i = std::clamp(int(seconds / dt + 0.5f), 1, 500); i > 0 && shown.moving; i--)
            Step();
    }

    /// The sound goes on with another sample rate: the lights go on from where they are, and what has
    /// flashed within the last second still counts
    void GoOnFrom(const Analyzer& was)
    {
        reactions = was.reactions;
        for (int r = 0; r < reaction_count; r++)
            reactions[size_t(r)].Set(float(r) / float(reaction_count - 1), dt);
        shown = was.shown;
        tone = was.tone;
        now = was.now;
        slow_at = was.slow_at;
    }

    unsigned Rate() const { return sound_rate; }
    const Levels& Now() const { return shown; }
    float StepSeconds() const { return dt; }

    // For the tests
    const std::array<float, band_count>& Heights() const { return heights; }
    unsigned Beats() const { return beats; }
    unsigned StrongBeats() const { return strong_beats; }
    float BandHz(int b) const { return std::sqrt(edges[b] * edges[b + 1]) * rate / float(size); }

private:
    static constexpr float audible = 0.0003f; ///< -70 dB: quieter than that is silence

    static float Edge(int b, float top) { return 40.f * std::pow(top / 40.f, float(b) / float(band_count)); }

    /// One setting of the slider
    struct Reaction
    {
        explicit Reaction(uint32_t w) : lights(position_count, FlashGuard(w)), all(w), beat_guard(w), loud_guard(w), slow_guard(w), second(w) { }
        void Set(float quick, float dt)
        {
            auto part = [dt](float seconds) { return 1.f - std::exp(-dt / seconds); };
            attack = part(0.25f * std::pow(0.03f, quick));
            release = part(0.9f * std::pow(0.08f, quick));
            slow_attack = part(1.2f - 0.8f * quick);
            slow_release = part(3.f - 2.f * quick);
        }
        std::vector<FlashGuard> lights;
        FlashGuard all, beat_guard, loud_guard, slow_guard;
        std::array<float, position_count> height {};
        float attack = 1.f, release = 1.f, slow_attack = 1.f, slow_release = 1.f;
        float pulse = 0.f, beat = 0.f, loud = 0.f, slow = 0.f;
        float second_next = 0.f; ///< the next pulse's color
        int patience = 0;        ///< how many steps a pulse may still wait for the guard
        int skip = 0;            ///< ... and how long nothing rises after one that was left out
        uint32_t rose = 0;       ///< when the last pulse began, and the last rise of the loudness
        uint32_t loud_rose = 0;
        uint32_t second = 50;    ///< in steps
    };

    static float Lit(float h) { return glow + (1.f - glow) * std::clamp(h, 0.f, 1.f); }

    /// The bands' loudness in decibels, from what is in the ring
    void Transform(std::array<float, band_count>& db)
    {
        for (unsigned i = 0, from = at; i < size; i++, from = from + 1 == size ? 0 : from + 1) {
            re[i] = ring[from * 2] * window[i];
            im[i] = ring[from * 2 + 1] * window[i];
        }
        fourier.Run(re.data(), im.data());
        // (both sides' power is in a bin and its mirror image together; a full sine is about 0 dB)
        const float full = 5.3f / (float(size) * float(size));
        for (int b = 0; b < band_count; b++) {
            float power = 0.f;
            for (unsigned k = unsigned(edges[b] + 0.5f); k < size / 2 && float(k) - 0.5f < edges[b + 1]; k++) {
                float share = std::min(float(k) + 0.5f, edges[b + 1]) - std::max(float(k) - 0.5f, edges[b]);
                if (k && share > 0.f)
                    power += share * (re[k] * re[k] + im[k] * im[k] + re[size - k] * re[size - k] + im[size - k] * im[size - k]);
            }
            db[b] = 10.f * std::log10(power * full + 1e-10f);
        }
    }

    void Step()
    {
        now++;
        const bool sound = heard != 0;
        BeatFinder::Found found;
        float bass = 0.f, loudness = 0.f;
        if (sound) {
            std::array<float, band_count> db;
            Transform(db);
            float all = 0.f, low = 0.f, loudest = -100.f;
            for (int b = 0; b < band_count; b++) {
                float power = std::pow(10.f, (db[b] + tilt[b]) / 10.f);
                all += power;
                if (b < 3) // (40-120 Hz: where a kick drum is)
                    low += power;
                loudest = std::max(loudest, db[b] + tilt[b]);
            }
            const float all_db = 10.f * std::log10(all + 1e-10f), low_db = 10.f * std::log10(low + 1e-10f);
            bands_gain.Hear(loudest, dt);
            loud_gain.Hear(all_db, dt);
            bass_gain.Hear(low_db, dt);
            for (int b = 0; b < band_count; b++)
                heights[b] = bands_gain.Height(db[b] + tilt[b], 27.f);
            loudness = loud_gain.Height(all_db, 20.f);
            bass = bass_gain.Height(low_db, 16.f);
            found = beat_finder.Hear(low_db, bass > 0.35f, dt);
        } else {
            heights.fill(0.f);
            found = beat_finder.Hear(-90.f, false, dt);
        }
        beats += found.beat;
        strong_beats += found.strong;

        std::array<float, position_count> target;
        for (int p = 0; p < position_count; p++) {
            float x = std::clamp((float(p) + 0.5f) * band_count / position_count - 0.5f, 0.f, float(band_count - 1));
            int b = std::min(int(x), band_count - 2);
            float h = heights[b] + (heights[b + 1] - heights[b]) * (x - float(b));
            target[p] = h * h; // (light, as the eye takes it)
        }
        const bool slow_turn = now - slow_at >= uint32_t(0.25f / dt + 0.5f);
        if (slow_turn)
            slow_at = now;
        tone += (loudness * loudness - tone) * (1.f - std::exp(-dt / 2.f));
        bool still = !sound;
        for (int r = 0; r < reaction_count; r++)
            still &= Show(reactions[r], shown.at[r], target, found, bass, loudness * loudness, slow_turn);
        if (still && tone < 0.02f) {
            tone = 0.f;
            for (auto& s : shown.at)
                s.tone = 0.f;
        } else {
            still = false;
        }
        shown.moving = !still;
    }

    /// The lights of one setting, a step on. True once they rest.
    bool Show(Reaction& r, Shown& s, const std::array<float, position_count>& target, BeatFinder::Found found, float bass,
              float loudness, bool slow_turn)
    {
        float highest = 0.f;
        auto follow = [&](float& v, float to) {
            v += (to - v) * (to > v ? r.attack : r.release);
            if (to <= 0.f && v < 0.004f)
                v = 0.f;
            highest = std::max(highest, v);
        };
        // Spectrum: every light by itself, and then all of them together, as one lamp would look
        std::array<float, position_count> may, least;
        float sum_may = 0.f, sum_least = 0.f;
        for (int p = 0; p < position_count; p++) {
            follow(r.height[p], target[p]);
            may[p] = r.lights[p].Allowed(Lit(r.height[p]), now);
            least[p] = std::min(may[p], s.height[p]);
            sum_may += may[p];
            sum_least += least[p];
        }
        const float all = r.all.Allowed(sum_may / position_count, now) * position_count;
        const float part = all < sum_may && sum_may > sum_least ? std::clamp((all - sum_least) / (sum_may - sum_least), 0.f, 1.f) : 1.f;
        float sum = 0.f;
        for (int p = 0; p < position_count; p++) {
            s.height[p] = part < 1.f ? least[p] + (may[p] - least[p]) * part : may[p];
            r.lights[p].Show(s.height[p], now);
            sum += s.height[p];
        }
        r.all.Show(sum / position_count, now);

        // Beat: up with a beat and down again, and under it a little with the bass
        if (found.beat) {
            r.pulse = 1.f;
            r.second_next = found.strong ? 1.f : 0.f;
            r.patience = 3;
            r.skip = 0;
        } else if (r.patience > 0 && r.beat_guard.Allowed(1.f, now) < 1.f) {
            /* The guard holds it back (above 176 beats a minute): it comes a moment late rather than
             * faded. Later than that it is left out, so that the next one is in time again. */
            r.pulse = 1.f;
            if (--r.patience == 0) {
                r.pulse = 0.f;
                r.beat = std::min(r.beat, (s.beat - glow) / (1.f - glow));
                r.skip = 15;
            }
        } else {
            r.patience = 0;
        }
        r.skip = std::max(0, r.skip - 1);
        follow(r.beat, r.skip ? 0.f : std::max(r.pulse, 0.4f * bass * bass));
        r.pulse -= r.pulse * r.release;
        if (r.pulse < 0.05f)
            r.pulse = 0.f;
        s.beat = r.beat_guard.Allowed(Lit(r.beat), now);
        /* The color changes only as a pulse begins, and back while there is next to no light, so a
         * change of color is no flash of its own */
        if (r.beat_guard.Show(s.beat, now)) {
            s.second = r.second_next;
            r.second_next = 0.f;
            r.rose = now;
        } else if (found.strong && now - r.rose <= 3) {
            s.second = 1.f; // (the bass had just begun to light it, a moment before it was a beat)
            r.second_next = 0.f;
        } else if (s.beat < glow + 0.05f) {
            s.second = s.second < 0.02f ? 0.f : s.second * 0.9f;
        }

        follow(r.loud, loudness);
        s.loud = r.loud_guard.Allowed(Lit(r.loud), now);
        // (its color moves as the light goes up, for the same reason, and slowly while that is steady)
        if (r.loud_guard.Show(s.loud, now)) {
            s.tone = tone;
            r.loud_rose = now;
        } else if (now - r.loud_rose >= r.second) {
            s.tone += std::clamp(tone - s.tone, -0.01f, 0.01f);
        }

        // Slow devices: 16 steps of light and 8 of color, and a new one only when it is nearer
        r.slow += (loudness - r.slow) * (loudness > r.slow ? r.slow_attack : r.slow_release);
        if (loudness <= 0.f && r.slow < 0.02f)
            r.slow = 0.f;
        highest = std::max(highest, r.slow);
        if (slow_turn) {
            auto stepped = [](float was, float v, float steps) {
                return std::fabs(v - was) * steps < 0.6f && v > 0.f ? was : std::round(v * steps) / steps;
            };
            const float want = Lit(stepped((s.slow - glow) / (1.f - glow), r.slow, 16.f));
            const float level = r.slow_guard.Allowed(want, now), mix = stepped(s.slow_tone, tone < 0.02f ? 0.f : tone, 8.f);
            if (std::fabs(level - s.slow) > 0.001f || mix != s.slow_tone) {
                s.slow = level;
                s.slow_tone = mix;
                shown.slow_changes++;
            }
        }
        r.slow_guard.Show(s.slow, now);
        if (highest > 0.f || s.second > 0.f || s.slow > glow + 0.001f || s.slow_tone > 0.f)
            return false;
        // At rest: the glow exactly
        s.height.fill(glow);
        s.beat = s.loud = s.slow = glow;
        return true;
    }

    unsigned sound_rate;
    unsigned skip;      ///< of a high sample rate, so many samples become one
    float rate;
    unsigned size, hop; ///< the transform's length, and how many new samples there are for each
    float dt;           ///< ... in seconds
    Fourier fourier;
    std::vector<float> window, ring, re, im;
    float edges[band_count + 1] = {}, tilt[band_count] = {};
    float sum[2] = {};
    unsigned summed = 0, at = 0, fresh = 0, heard = 0;
    Gain bands_gain, loud_gain, bass_gain;
    BeatFinder beat_finder;
    std::vector<Reaction> reactions;
    std::array<float, band_count> heights {};
    float tone = 0.f;
    uint32_t now = 0, slow_at = 0;
    unsigned beats = 0, strong_beats = 0;
    Levels shown;
};

} // namespace music

#endif // LIGHTING_MUSICMATH_HPP_
