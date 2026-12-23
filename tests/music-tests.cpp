// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The Beat and Spectrum effects: made-up sound goes in (sines, drum loops, noise, silence, in
 * every format Windows hands out), and what the lights would show is looked at. */

#include "lighting/MusicMath.hpp"
#include "lighting/MusicSampler.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <random>
#include <string>

namespace {

int failures = 0;

void Check(bool ok, const char* what, const std::string& detail = {})
{
    if (!ok) {
        failures++;
        std::printf("FAIL: music: %s%s%s\n", what, detail.empty() ? "" : ": ", detail.c_str());
    }
}

using namespace music;
constexpr int random_sounds = 6;
constexpr float two_pi = 6.2831853f;
using Signal = std::function<float(double)>; // time in seconds -> -1..1

/// Plays a signal to an analyzer; `each` is called 50 times a second with the time
void Play(Analyzer& a, unsigned rate, double from, double seconds, const Signal& signal, const std::function<void(double)>& each = {})
{
    const unsigned chunk = rate / 50;
    std::vector<float> pairs(chunk * 2);
    for (uint64_t at = uint64_t(from * rate), end = at + uint64_t(seconds * rate); at < end; at += chunk) {
        for (unsigned i = 0; i < chunk; i++)
            pairs[i * 2] = pairs[i * 2 + 1] = signal(double(at + i) / rate);
        a.Hear(pairs.data(), chunk);
        if (each)
            each(double(at + chunk) / rate);
    }
}

Signal Sine(float hz, float level = 0.5f)
{
    return [=](double t) { return level * float(std::sin(6.283185307179586 * std::fmod(hz * t, 1.0))); };
}

/// A drum loop: a kick on every beat, a snare on two and four, hats on the half beats, and
/// (`busy`) a bass line and a chord underneath
Signal Drums(float bpm, float level, bool busy)
{
    return [=, noise = std::make_shared<std::mt19937>(7)](double t) {
        const double beat = 60.0 / bpm, in = std::fmod(t, beat);
        const int number = int(t / beat);
        float v = 0.f, n = float((*noise)() >> 16) / 32768.f - 1.f, s = float(in);
        v += 0.8f * std::exp(-s / 0.09f) * std::sin(two_pi * (52.f * s + 2.2f * (1.f - std::exp(-s / 0.03f))));
        if (number % 2)
            v += 0.35f * std::exp(-s / 0.06f) * n;
        const float half = float(std::fmod(t, beat / 2));
        v += 0.1f * std::exp(-half / 0.02f) * n;
        if (busy) {
            const float notes[] = { 55.f, 55.f, 65.4f, 49.f };
            v += 0.16f * std::sin(two_pi * float(std::fmod(notes[(number / 2) % 4] * t, 1.0)));
            for (float hz : { 220.f, 277.2f, 329.6f, 880.f })
                v += 0.05f * std::sin(two_pi * float(std::fmod(hz * t, 1.0)));
        }
        return std::clamp(v * level, -1.f, 1.f);
    };
}

/// Flashes in the worst second: pairs of opposing changes of a tenth of full light or more
struct FlashCount
{
    float low = 0.f, high = 0.f;
    bool up = false, begun = false;
    std::vector<double> ups, downs;
    void See(double t, float v)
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
        for (double start : ups) {
            int u = 0, d = 0;
            for (double t : ups)
                u += t >= start && t < start + 1.0;
            for (double t : downs)
                d += t >= start && t < start + 1.0;
            worst = std::max(worst, std::min(u, d));
        }
        return worst;
    }
};

float Luminance(uint32_t rgb)
{
    return (0.2126f * float(rgb >> 16 & 255) + 0.7152f * float(rgb >> 8 & 255) + 0.0722f * float(rgb & 255)) / 255.f;
}
float Seen(const Light& l, uint32_t first, uint32_t second)
{
    return l.level * (Luminance(first) + (Luminance(second) - Luminance(first)) * l.mix);
}

int Loudest(const Analyzer& a)
{
    return int(std::max_element(a.Heights().begin(), a.Heights().end()) - a.Heights().begin());
}

void BandTests()
{
    for (unsigned rate : { 44100u, 48000u, 88200u, 96000u, 176400u, 192000u }) {
        const std::string at = std::to_string(rate) + " Hz";
        Analyzer probe(rate);
        Check(std::fabs(probe.StepSeconds() - 0.02f) < 0.0005f, "fifty steps a second", at);
        for (int b = 0; b < band_count; b++) {
            Analyzer a(rate);
            const float hz = probe.BandHz(b);
            Play(a, rate, 0, 0.6, Sine(hz));
            Check(Loudest(a) == b, "a note lands in its band",
                  at + ", " + std::to_string(int(hz)) + " Hz in " + std::to_string(Loudest(a)) + " not " + std::to_string(b));
            int far = 0;
            for (int i = 0; i < band_count; i++)
                far += std::abs(i - b) > 2 && a.Heights()[i] > 0.05f;
            Check(far == 0, "and only there", at + ", " + std::to_string(int(hz)) + " Hz");
        }
    }
    // A sweep moves along the zone from its start to its end
    Analyzer a(48000);
    int was = 0;
    bool back = false;
    double phase = 0;
    Play(a, 48000, 0, 8, [&](double t) {
        phase += 45.0 * std::pow(15000.0 / 45.0, t / 8.0) / 48000.0;
        return 0.5f * float(std::sin(6.283185307179586 * std::fmod(phase, 1.0)));
    }, [&](double t) {
        if (t < 0.3)
            return;
        int now = Loudest(a);
        back |= now < was;
        was = now;
    });
    Check(!back && was == band_count - 1, "a sweep goes from the low end to the high end");
    // Low sample rates (a headset in its telephone mode)
    for (unsigned rate : { 8000u, 11025u, 16000u, 22050u, 32000u }) {
        Analyzer low(rate);
        Play(low, rate, 0, 0.6, Sine(400));
        Check(std::fabs(std::log2(low.BandHz(Loudest(low)) / 400.f)) < 0.5f, "a low sample rate", std::to_string(rate));
    }
}

void FormatTests()
{
    // One and the same stereo note in every format gives the same bands
    std::array<float, band_count> wanted {};
    for (Sample sample : { Sample::Float32, Sample::Int16, Sample::Int24, Sample::Int32 })
        for (unsigned channels : { 1u, 2u, 6u, 8u }) {
            Format f { 48000, channels, sample };
            Check(f.Valid(), "a format");
            std::vector<uint8_t> data;
            for (int i = 0; i < 48000; i++) {
                float v = Sine(1000, 0.5f)(i / 48000.0);
                for (unsigned c = 0; c < channels; c++) {
                    if (sample == Sample::Float32) {
                        const auto* p = reinterpret_cast<const uint8_t*>(&v);
                        data.insert(data.end(), p, p + 4);
                    } else {
                        const uint32_t n = uint32_t(int32_t(double(v) * 2147483647.0));
                        for (unsigned b = 4 - f.Bytes(); b < 4; b++)
                            data.push_back(uint8_t(n >> (b * 8)));
                    }
                }
            }
            std::vector<float> pairs;
            ToPairs(data.data(), 48000, f, pairs);
            Check(pairs.size() == 96000, "a pair for every frame");
            float peak = 0.f;
            for (float v : pairs)
                peak = std::max(peak, std::fabs(v));
            Check(std::fabs(peak - 0.5f) < 0.01f, "as loud in every format", std::to_string(channels) + " channels, " + std::to_string(peak));
            Analyzer a(48000);
            a.Hear(pairs.data(), 48000);
            if (sample == Sample::Float32 && channels == 1)
                wanted = a.Heights();
            float off = 0.f;
            for (int b = 0; b < band_count; b++)
                off = std::max(off, std::fabs(a.Heights()[b] - wanted[b]));
            Check(off < 0.05f, "the same in every format", std::to_string(channels) + " channels, format " + std::to_string(int(sample)));
        }
    Check(!Format { 0, 2, Sample::Float32 }.Valid() && !Format { 48000, 0, Sample::Float32 }.Valid()
              && !Format { 48000, 2, Sample::Unknown }.Valid() && !Format { 48000, 200, Sample::Int16 }.Valid(),
          "a format that makes no sense is refused");

    // Left and right the other way round from each other: still heard
    Analyzer wide(48000);
    std::vector<float> pairs;
    for (int i = 0; i < 48000; i++) {
        float v = Sine(1000)(i / 48000.0);
        pairs.push_back(v);
        pairs.push_back(-v);
    }
    wide.Hear(pairs.data(), 48000);
    Check(wide.Heights()[Loudest(wide)] > 0.9f, "sound that differs between the sides doesn't cancel out");

    // What is not a number, and what is far too loud
    std::vector<float> bad(9600, std::numeric_limits<float>::quiet_NaN());
    for (size_t i = 0; i < bad.size(); i += 3)
        bad[i] = std::numeric_limits<float>::infinity();
    pairs.clear();
    ToPairs(reinterpret_cast<const uint8_t*>(bad.data()), 4800, { 48000, 2, Sample::Float32 }, pairs);
    Analyzer a(48000);
    a.Hear(pairs.data(), 4800);
    Check(!a.Now().moving, "no numbers are silence");
    Play(a, 48000, 0, 1, [](double t) { return std::clamp(Sine(1000, 40.f)(t), -1.f, 1.f); }); // clipped to a square
    Check(a.Heights()[Loudest(a)] > 0.9f && std::fabs(std::log2(a.BandHz(Loudest(a)) / 1000.f)) < 0.3f, "clipped sound keeps its note");
    Play(a, 48000, 1, 1, Sine(1000, 60.f));
    for (const auto& s : a.Now().at)
        for (float h : s.height)
            Check(std::isfinite(h) && h >= glow - 0.001f && h <= 1.001f, "the lights stay in range");
}

void BeatTests()
{
    for (bool busy : { false, true })
        for (float level : { 0.8f, 0.05f })
            for (int bpm = 60; bpm <= 180; bpm += level < 0.1f ? 40 : 10) {
                Analyzer a(48000);
                Play(a, 48000, 0, 4, Drums(float(bpm), level, busy)); // (settles in)
                const unsigned before = a.Beats(), strong_before = a.StrongBeats();
                Play(a, 48000, 4, 20, Drums(float(bpm), level, busy));
                const float found = float(a.Beats() - before), wanted = float(bpm) / 3.f;
                const float strong = float(a.StrongBeats() - strong_before);
                Check(std::fabs(found - wanted) <= std::max(1.5f, wanted * 0.08f), "the beats of a drum loop",
                      std::to_string(bpm) + " a minute" + (busy ? " with a bass line" : "") + (level < 0.1f ? ", quiet: " : ": ")
                          + std::to_string(int(found)) + " of " + std::to_string(int(wanted)));
                Check(strong >= found * 0.15f && strong <= found * 0.6f, "some of them are strong ones",
                      std::to_string(bpm) + ": " + std::to_string(int(strong)) + " of " + std::to_string(int(found)));
            }
    // ... and shown, up to the three a second a light may flash
    for (float bpm : { 90.f, 128.f, 174.f, 180.f }) {
        Analyzer a(48000);
        int pulses = 0;
        float was = glow;
        Play(a, 48000, 0, 24, Drums(bpm, 0.8f, true), [&](double t) {
            const float now = a.Now().For(100).beat;
            pulses += t >= 4 && now > was + 0.3f;
            was = now;
        });
        Check(std::fabs(float(pulses) - bpm / 3.f) <= std::max(3.5f, bpm / 30.f), "a pulse for every beat",
              std::to_string(int(bpm)) + " a minute: " + std::to_string(pulses) + " of " + std::to_string(int(bpm / 3.f)));
    }
    // No beat in a held note
    Analyzer held(48000);
    Play(held, 48000, 0, 2, Sine(60));
    unsigned before = held.Beats();
    Play(held, 48000, 2, 10, Sine(60));
    Check(held.Beats() == before, "no beat in a held note");
    // Noise has a few by chance, not a drummer's
    Analyzer noise(48000);
    std::mt19937 random(3);
    Play(noise, 48000, 0, 20, [&](double) { return float(random() >> 16) / 65536.f - 0.5f; });
    Check(noise.Beats() <= 25, "few beats in noise", std::to_string(noise.Beats()));
}

void BeatLookTests()
{
    // The light goes up within a tenth of a second of a beat at the quick end, and shows the second color now and then
    Analyzer a(48000);
    float top = 0.f, bottom = 1.f, second = 0.f, first = 0.f;
    int late = 0, beats = 0;
    double beat_at = -1;
    Play(a, 48000, 0, 20, Drums(120, 0.7f, false), [&](double t) {
        const Shown& s = a.Now().For(100);
        if (t < 4)
            return;
        top = std::max(top, s.beat);
        bottom = std::min(bottom, s.beat);
        if (s.beat > 0.6f)
            (s.second > 0.5f ? second : first) += 1.f;
        if (std::fmod(t + 0.0001, 0.5) < 0.0199) {
            beat_at = t;
            beats++;
        }
        if (beat_at > 0 && t >= beat_at + 0.0999) {
            late += s.beat < 0.5f && s.beat < glow + 0.3f;
            beat_at = -1;
        }
    });
    Check(top > 0.85f && bottom < 0.25f, "a beat goes from the glow to full light", std::to_string(bottom) + " to " + std::to_string(top));
    Check(late <= beats / 10, "a beat shows at once", std::to_string(late) + " of " + std::to_string(beats) + " late");
    Check(second > 0.f && first > second, "the second color on the strong beats", std::to_string(first) + " and " + std::to_string(second));

    // Calm is calmer than quick
    auto moved = [&](int reaction) {
        Analyzer b(48000);
        float sum = 0.f, was = glow;
        Play(b, 48000, 0, 10, Drums(120, 0.7f, true), [&](double) {
            sum += std::fabs(b.Now().For(reaction).beat - was);
            was = b.Now().For(reaction).beat;
        });
        return sum;
    };
    const float calm = moved(1), middle = moved(50), quick = moved(100);
    Check(calm < middle && middle < quick, "Reaction from calm to fast",
          std::to_string(calm) + ", " + std::to_string(middle) + ", " + std::to_string(quick));
    Check(&a.Now().For(-5) == &a.Now().at[0] && &a.Now().For(1000) == &a.Now().at[reaction_count - 1], "any slider value has a setting");
}

void GainTests()
{
    // Twenty decibels up or down: after a few seconds the lights are as lively as before
    auto spread = [](Analyzer& a, double from, float level) {
        float top = 0.f;
        Play(a, 48000, from, 4, Drums(120, level, true), [&](double) {
            for (float h : a.Now().For(80).height)
                top = std::max(top, h);
        });
        return top;
    };
    Analyzer a(48000);
    spread(a, 0, 0.8f);
    Play(a, 48000, 4, 12, Drums(120, 0.08f, true));
    float quiet = spread(a, 16, 0.08f);
    Check(quiet > 0.7f, "quiet music moves the lights too", std::to_string(quiet));
    Play(a, 48000, 20, 1, Drums(120, 0.8f, true));
    int full = 0, steps = 0;
    Play(a, 48000, 21, 4, Drums(120, 0.8f, true), [&](double) {
        steps++;
        full += a.Now().For(80).loud > 0.98f;
    });
    Check(full < steps / 2, "louder music is not full light all the time", std::to_string(full) + " of " + std::to_string(steps));
}

void SilenceTests()
{
    Analyzer a(48000);
    Check(!a.Now().moving && a.Now().at[0].beat == glow, "a low glow before anything plays");
    std::vector<float> nothing(9600);
    a.Hear(nothing.data(), 4800);
    Check(!a.Now().moving, "silence moves nothing");
    Play(a, 48000, 0, 5, Drums(120, 0.8f, true));
    Check(a.Now().moving, "music moves the lights");
    // An app that plays silence, and no sound at all: the same rest after some seconds
    Analyzer b = a;
    double rested = 0;
    Play(a, 48000, 0, 15, [](double) { return 0.f; }, [&](double t) {
        if (a.Now().moving)
            rested = t;
    });
    Check(!a.Now().moving && rested < 14, "the lights come to rest in silence", std::to_string(rested));
    for (int i = 0; i < 150; i++)
        b.Rest(0.1f);
    Check(!b.Now().moving, "... and when nothing plays");
    for (const auto* l : { &a.Now(), &b.Now() })
        for (const auto& s : l->at) {
            bool glowing = s.beat == glow && s.second == 0.f && s.loud == glow && s.slow == glow && s.slow_tone == 0.f && s.tone == 0.f;
            for (float h : s.height)
                glowing &= h == glow;
            Check(glowing, "at rest every light has the low glow");
        }
    // It moves again with the first sound, within two steps
    Play(a, 48000, 0, 0.04, Sine(440, 0.1f));
    Check(a.Now().moving, "and wake at once");
    // Noise below what anybody hears is silence
    Analyzer hiss(48000);
    std::mt19937 random(5);
    Play(hiss, 48000, 0, 1, [&](double) { return (float(random() >> 16) / 65536.f - 0.5f) * 0.0004f; });
    Check(!hiss.Now().moving, "a silent input's noise is silence");
}

void FlashTests()
{
    // The guard by itself, against anything at all
    std::mt19937 random(11);
    for (int kind = 0; kind < 6; kind++) {
        FlashGuard guard(50, 0.f);
        FlashCount seen;
        float walk = 0.5f;
        for (uint32_t n = 0; n < 5000; n++) {
            float noise = float(random() >> 16) / 65536.f;
            walk = std::clamp(walk + (noise - 0.5f) * 0.5f, 0.f, 1.f);
            float want = kind == 0 ? float(n & 1) : kind == 1 ? float(n / 3 & 1) : kind == 2 ? noise : kind == 3 ? walk
                : kind == 4 ? float(n / 8 & 1) * noise : 0.5f + 0.5f * std::sin(float(n) * 0.7f);
            uint32_t now = n - 2500; // (over the counter's end too)
            float shown = guard.Allowed(want, now);
            Check(shown <= want + 0.0001f, "the guard never adds light");
            guard.Show(shown, now);
            seen.See(n * 0.02, shown);
        }
        Check(seen.Worst() <= 3, "the guard holds", std::to_string(kind) + ": " + std::to_string(seen.Worst()));
    }

    // Everything the effects show, with sounds made to flash, at every setting, in the worst colors,
    // as it is worked out and as the lights get it (25 times a second)
    const Signal signals[] = {
        Drums(180, 0.8f, true),
        Drums(500, 0.8f, true),
        [](double t) { return std::fmod(t, 0.1) < 0.05 ? Sine(70, 0.9f)(t) : 0.f; },                     // ten bass hits a second
        [](double t) { return std::fmod(t, 0.2) < 0.1 ? Sine(60, 0.9f)(t) : Sine(6000, 0.5f)(t); },      // low and high in turn
        [](double t) { return std::fmod(t, 0.3) < 0.15 ? Sine(60, 0.9f)(t) + Sine(5000, 0.5f)(t) : 0.f; },
        [&random](double t) { return std::fmod(t, 0.12) < 0.06 ? float(random() >> 16) / 32768.f - 1.f : 0.f; }, // bursts of noise
        [](double t) { return std::fmod(t, 0.25) < 0.04 ? Sine(100.f * float(1 << (int(t * 4) % 7)), 0.9f)(t) : 0.f; },
    };
    const uint32_t colors[][2] = { { 0xFFFFFF, 0xFF0000 }, { 0x0000FF, 0xFFFFFF }, { 0xFFFFFF, 0x000000 }, { 0x00FF00, 0xFF00FF } };
    std::vector<Signal> sounds(std::begin(signals), std::end(signals));
    // ... and made up at random: notes and noise switched on and off at any pace
    for (int i = 0; i < random_sounds; i++) {
        std::mt19937 dice(unsigned(100 + i));
        auto pick = [&dice](float a, float b) { return a + (b - a) * float(dice() % 1000) / 1000.f; };
        struct Part { float hz, level, period, on, from; };
        std::vector<Part> parts;
        for (int n = 2 + int(dice() % 4); n > 0; n--) {
            float period = pick(0.06f, 0.6f);
            parts.push_back({ 45.f * std::pow(2.f, pick(0.f, 8.f)), pick(0.05f, 0.9f), period, period * pick(0.1f, 0.9f), pick(0.f, 1.f) });
        }
        sounds.push_back([parts](double t) {
            float v = 0.f;
            for (const auto& p : parts)
                if (std::fmod(t + p.from, p.period) < p.on)
                    v += Sine(p.hz, p.level)(t);
            return v;
        });
    }
    int which = 0;
    for (const auto& signal : sounds) {
        Analyzer a(48000);
        constexpr int looks = 7;
        std::vector<FlashCount> seen(reaction_count * looks * 2 * std::size(colors));
        int n = 0;
        auto look = [&](double t) {
            size_t place = 0;
            for (const auto& pair : colors)
                for (int r = 0; r < reaction_count; r++) {
                    const Shown& s = a.Now().at[size_t(r)];
                    float all = 0.f;
                    for (float h : s.height)
                        all += h / position_count;
                    const float v[looks] = { Seen(BeatLight(s, false), pair[0], pair[1]), Seen(BeatLight(s, true), pair[0], pair[1]),
                                             Seen(SpectrumLight(s, 0, true, false), pair[0], pair[1]),
                                             Seen(SpectrumLight(s, 0.05f, false, false), 0xFFFFFF, 0xFFFFFF),
                                             Seen(SpectrumLight(s, 0.7f, false, false), 0xFFFFFF, 0xFFFFFF),
                                             Seen(SpectrumLight(s, 0.3f, false, true), 0xFFFFFF, 0xFFFFFF), all };
                    for (float light : v) {
                        seen[place++].See(t, light);
                        if (n % 2 == 0)
                            seen[place].See(t, light);
                        place++;
                    }
                }
            n++;
        };
        look(0); // (the glow before the first sound)
        Play(a, 48000, 0, 12, signal, look);
        for (size_t i = 0; i < seen.size(); i++)
            Check(seen[i].Worst() <= 3, "at most three flashes a second",
                  "sound " + std::to_string(which) + ", setting " + std::to_string(i / 2 / looks % reaction_count) + ", look "
                      + std::to_string(i / 2 % looks) + ": " + std::to_string(seen[i].Worst()));
        which++;
    }
}

/// The default format changes in the middle of music made to flash, again and again
void OtherRateTests()
{
    const Signal hits = [](double t) { return std::fmod(t, 0.1) < 0.05 ? Sine(70, 0.9f)(t) : 0.f; };
    for (int every : { 7, 13, 25, 40 }) { // (in fiftieths of a second)
        Analyzer a(48000);
        std::vector<FlashCount> seen(reaction_count * 2);
        float jump = 0.f;
        unsigned rate = 48000;
        double at = 0;
        for (int change = 0; change < 40; change++) {
            Play(a, rate, at, every * 0.02, hits, [&](double t) {
                for (size_t r = 0; r < reaction_count; r++) {
                    seen[r * 2].See(t, a.Now().at[r].beat);
                    seen[r * 2 + 1].See(t, a.Now().at[r].loud);
                }
            });
            at += every * 0.02;
            rate = rate == 48000 ? 44100 : 48000;
            Analyzer next(rate);
            next.GoOnFrom(a);
            for (size_t r = 0; r < reaction_count; r++)
                jump = std::max(jump, std::fabs(next.Now().at[r].beat - a.Now().at[r].beat));
            a = std::move(next);
        }
        int worst = 0;
        for (const auto& s : seen)
            worst = std::max(worst, s.Worst());
        Check(worst <= 3 && jump == 0.f, "another sample rate starts no new count of flashes", std::to_string(every) + ": " + std::to_string(worst));
        for (int i = 0; i < 150; i++)
            a.Rest(0.1f);
        Check(!a.Now().moving && a.Now().at[9].beat == glow, "and the lights still come to rest");
    }
}

void SlowTests()
{
    // Slow devices: at most four new colors a second, and none while nothing changes
    Analyzer a(48000);
    uint32_t changes = 0;
    float was = glow;
    double last = -1;
    bool flood = false;
    float top = 0.f;
    Play(a, 48000, 0, 20, Drums(130, 0.8f, true), [&](double t) {
        const Shown& s = a.Now().For(50);
        top = std::max(top, s.slow);
        if (s.slow != was) {
            flood |= last >= 0 && t - last < 0.24;
            last = t;
            was = s.slow;
            changes++;
        }
    });
    Check(!flood && changes < 60, "slow devices get few colors", std::to_string(changes));
    Check(top > 0.3f, "and still follow the loudness", std::to_string(top));
    uint32_t version = a.Now().slow_changes;
    Play(a, 48000, 0, 20, [](double) { return 0.f; });
    Check(a.Now().slow_changes != version, "a change of the slow colors is counted");
    version = a.Now().slow_changes;
    Play(a, 48000, 0, 5, [](double) { return 0.f; });
    Check(a.Now().slow_changes == version, "no new colors in silence");
    Check(SpectrumLight(a.Now().at[0], -1.f, false, false).level == glow && SpectrumLight(a.Now().at[0], 2.f, false, false).mix == 1.f,
          "places off the zone's ends");
}

void CostTest()
{
    using Clock = std::chrono::steady_clock;
    for (unsigned rate : { 48000u, 192000u }) {
        std::vector<uint8_t> data;
        const unsigned channels = rate == 48000 ? 2 : 8;
        std::vector<float> samples(size_t(rate) * channels);
        const Signal drums = Drums(120, 0.8f, true);
        for (unsigned i = 0; i < rate; i++)
            for (unsigned c = 0; c < channels; c++)
                samples[size_t(i) * channels + c] = drums(double(i) / rate);
        Analyzer a(rate);
        std::vector<float> pairs;
        const Format f { rate, channels, Sample::Float32 };
        double ms = 1000; // (the best second: this PC may be busy with other things)
        for (int second = 0; second < 10; second++) {
            const auto start = Clock::now();
            for (unsigned at = 0; at < rate; at += rate / 50) {
                pairs.clear();
                ToPairs(reinterpret_cast<const uint8_t*>(&samples[size_t(at) * channels]), rate / 50, f, pairs);
                a.Hear(pairs.data(), pairs.size() / 2);
            }
            ms = std::min(ms, std::chrono::duration<double, std::milli>(Clock::now() - start).count());
        }
        std::printf("music: %.2f ms of processor time for a second of sound (%u Hz, %u channels), %zu KB\n", ms, rate, channels,
                    (sizeof(Analyzer) + sizeof(float) * 2048 * 8) / 1024);
        Check(ms < 30, "the sound is worked out in far less time than it takes", std::to_string(ms));
    }
}

//---------------------------------------------------------------------------
// The thread that listens, with a made-up Windows

struct FakePc
{
    std::mutex mutex;
    std::condition_variable cond;
    // What the PC is like
    bool has_output = true, in_use = false, broken = false, app_open = false;
    bool sound = false; ///< ... and the app's stream has something in it
    bool reads_fail = false;  ///< every stream opens and then gives nothing but errors
    int breaks_after = -1;    ///< every stream breaks after so many reads, and Windows says so
    int refusals = 0;         ///< so many times more it is refused
    int read_since = 0;
    Format format { 48000, 2, Sample::Float32 };
    // What happens
    bool device_event = false, players_event = false, quit = false;
    // What the thread does
    int opens = 0, closes = 0, holds = 0, goes = 0, reads = 0, waits = 0;
    bool open = false, listening = false, hang = false;
    uint64_t phase = 0;
    std::vector<std::string> log;
    const Signal song = Drums(120, 0.8f, true);
    std::chrono::steady_clock::time_point last {};

    void Do(const std::function<void()>& change)
    {
        {
            std::lock_guard lock(mutex);
            change();
        }
        cond.notify_all();
    }
    template <class T> T Get(T FakePc::*what)
    {
        std::lock_guard lock(mutex);
        return this->*what;
    }
};

class FakeSource final : public Source
{
public:
    explicit FakeSource(std::shared_ptr<FakePc> p) : pc(std::move(p)) { }
    Opened Open(Format& format) override
    {
        std::lock_guard lock(pc->mutex);
        pc->opens++;
        if (!pc->has_output)
            return Opened::None;
        if (pc->in_use)
            return Opened::Refused;
        if (pc->refusals > 0) {
            pc->refusals--;
            return Opened::None;
        }
        pc->broken = false;
        pc->read_since = 0;
        pc->open = pc->listening = true;
        pc->last = std::chrono::steady_clock::now();
        format = pc->format;
        return Opened::Yes;
    }
    void Close() override
    {
        std::lock_guard lock(pc->mutex);
        pc->closes++;
        pc->open = pc->listening = false;
    }
    bool Good() override
    {
        std::lock_guard lock(pc->mutex);
        return pc->open && !pc->broken && pc->has_output && !pc->in_use;
    }
    Woke Wait(unsigned ms, bool sound) override
    {
        std::unique_lock lock(pc->mutex);
        pc->waits++;
        if (pc->hang) {
            pc->cond.wait_for(lock, std::chrono::milliseconds(1500), [&] { return !pc->hang; });
            return Woke::Time;
        }
        auto woke = [&] {
            return pc->quit ? Woke::Quit : std::exchange(pc->device_event, false) ? Woke::Device
                : std::exchange(pc->players_event, false) ? Woke::Players : Woke::Time;
        };
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        for (;;) {
            if (Woke w = woke(); w != Woke::Time)
                return w;
            const auto now = std::chrono::steady_clock::now();
            const bool packet = pc->listening && pc->app_open && !pc->broken && now - pc->last >= std::chrono::milliseconds(10);
            if (sound && packet)
                return Woke::Sound;
            if (now >= until)
                return Woke::Time;
            pc->cond.wait_until(lock, sound && pc->listening && pc->app_open ? std::min(until, now + std::chrono::milliseconds(5)) : until);
        }
    }
    bool Read(std::vector<float>& pairs) override
    {
        std::lock_guard lock(pc->mutex);
        pc->reads++;
        const auto now = std::chrono::steady_clock::now();
        const double passed = std::min(0.3, std::chrono::duration<double>(now - pc->last).count());
        pc->last = now;
        if (pc->breaks_after >= 0 && ++pc->read_since > pc->breaks_after)
            pc->broken = pc->device_event = true;
        if (!pc->open || pc->broken || pc->reads_fail)
            return false;
        if (pc->app_open && pc->listening)
            for (unsigned n = unsigned(passed * pc->format.rate); n > 0; n--, pc->phase++) {
                const float v = pc->sound ? pc->song(double(pc->phase) / pc->format.rate) : 0.f;
                pairs.push_back(v);
                pairs.push_back(v);
            }
        return true;
    }
    bool Playing() override
    {
        std::lock_guard lock(pc->mutex);
        return pc->app_open;
    }
    void Hold() override
    {
        std::lock_guard lock(pc->mutex);
        pc->holds++;
        pc->listening = false;
    }
    bool Go() override
    {
        std::lock_guard lock(pc->mutex);
        pc->goes++;
        pc->listening = true;
        pc->last = std::chrono::steady_clock::now();
        return pc->open;
    }
    void Quit() override
    {
        pc->Do([&] { pc->quit = true; });
    }
    void Log(const std::string& line) override
    {
        pc->Do([&] { pc->log.push_back(line); });
    }

private:
    std::shared_ptr<FakePc> pc;
};

bool Until(const std::function<bool()>& what, int ms)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        if (what())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return what();
}

void ListeningTests()
{
    auto pc = std::make_shared<FakePc>();
    std::atomic<int> changes { 0 };
    std::mutex engine; // (the engine's lock: `changed` takes it, and Latest is asked for under it)
    auto make = [&](unsigned give_up) {
        return std::make_unique<Sampler>([&] { std::lock_guard lock(engine); changes++; },
                                         [&]() -> std::unique_ptr<Source> {
                                             pc->Do([&] { pc->quit = false; });
                                             return std::make_unique<FakeSource>(pc);
                                         },
                                         give_up);
    };
    auto sampler = make(600);
    Check(!sampler->Running() && !sampler->Latest() && !sampler->Failed() && pc->Get(&FakePc::opens) == 0, "nothing is opened while it isn't used");
    auto moving = [&] {
        std::lock_guard lock(engine);
        auto l = sampler->Latest();
        return l && l->moving;
    };

    // No app plays: it stops listening and sleeps
    sampler->Run(true);
    sampler->Run(true);
    Check(sampler->Latest() && sampler->Latest()->at[0].beat == glow, "the glow from the start");
    Check(Until([&] { return pc->Get(&FakePc::holds) == 1; }, 3000), "while no app plays the listening stops");
    int waits = pc->Get(&FakePc::waits);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    Check(pc->Get(&FakePc::waits) == waits, "... and the thread sleeps", std::to_string(pc->Get(&FakePc::waits) - waits));
    Check(changes == 0 && !sampler->Failed(), "silence is no failure");

    // An app begins to play, with silence first, then sound
    pc->Do([&] { pc->app_open = pc->players_event = true; });
    Check(Until([&] { return pc->Get(&FakePc::goes) == 1 && pc->Get(&FakePc::reads) > 0; }, 2000), "an app's stream wakes it");
    waits = pc->Get(&FakePc::waits);
    const auto silent = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    const int waited = pc->Get(&FakePc::waits) - waits;
    // (two for each tenth of a second that has really passed: a busy PC sleeps longer)
    const double passed = std::chrono::duration<double>(std::chrono::steady_clock::now() - silent).count();
    Check(waited <= 24 * passed + 4 && !moving(), "an app that plays silence costs little", std::to_string(waited));
    pc->Do([&] { pc->sound = true; });
    Check(Until(moving, 1000) && changes == 1, "sound moves the lights, and the engine is told once");

    // Another default device with another format, in the middle of it
    int opens = pc->Get(&FakePc::opens);
    pc->Do([&] {
        pc->format = { 44100, 2, Sample::Float32 };
        pc->broken = pc->device_event = true;
    });
    Check(Until([&] { return pc->Get(&FakePc::opens) == opens + 1; }, 1000) && Until(moving, 1000) && !sampler->Failed(), "another output is followed at once");
    // The stream breaks without a word
    pc->Do([&] { pc->broken = true; });
    Check(Until([&] { return pc->Get(&FakePc::opens) == opens + 2; }, 1000), "a broken stream is opened again");
    // The same device said again: nothing to open
    pc->Do([&] { pc->device_event = true; });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    Check(pc->Get(&FakePc::opens) == opens + 2, "no change is no reason to open it again");

    // A program takes the output for itself, for a moment, and for longer
    pc->Do([&] { pc->in_use = pc->broken = pc->device_event = true; });
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    Check(!sampler->Failed(), "a moment without sound is no failure");
    Check(Until([&] { return sampler->Failed(); }, 2000), "no sound to follow is said");
    pc->Do([&] { pc->in_use = false; });
    Check(Until([&] { return !sampler->Failed() && moving(); }, 3000), "and followed again when there is");

    // No output at all, then one is plugged in: Windows' word is enough
    pc->Do([&] {
        pc->has_output = false;
        pc->broken = pc->device_event = true;
    });
    Check(Until([&] { return sampler->Failed(); }, 2000), "no output device");
    pc->Do([&] { pc->has_output = pc->device_event = true; });
    Check(Until([&] { return !sampler->Failed() && moving(); }, 1000), "one that is plugged in is followed at once");

    // One that takes its time: Windows says it is there, and it opens a moment later
    int tried = pc->Get(&FakePc::opens);
    pc->Do([&] {
        pc->has_output = false;
        pc->broken = pc->device_event = true;
    });
    Check(Until([&] { return pc->Get(&FakePc::opens) >= tried + 7; }, 8000) && sampler->Failed(), "tried for some seconds");
    pc->Do([&] {
        pc->has_output = pc->device_event = true;
        pc->refusals = 1;
    });
    Check(Until([&] { return !sampler->Failed() && moving(); }, 3000), "a device that takes a moment to be ready is not left for a minute");
    pc->Do([&] { pc->device_event = true; });
    Check(Until([&] { return !sampler->Failed() && moving(); }, 3000), "following again");

    // A device that opens and then only fails: tried now and then, said, and not written down each time
    for (int breaks : { -1, 2 }) {
        pc->Do([&] {
            pc->reads_fail = breaks < 0;
            pc->breaks_after = breaks;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        tried = pc->Get(&FakePc::opens);
        size_t lines = pc->Get(&FakePc::log).size();
        std::this_thread::sleep_for(std::chrono::milliseconds(2000));
        const std::string how = breaks < 0 ? "at once" : "after a moment";
        Check(pc->Get(&FakePc::opens) - tried <= 6, "a device that only fails is not opened over and over", how + ": " + std::to_string(pc->Get(&FakePc::opens) - tried));
        Check(pc->Get(&FakePc::log).size() - lines <= 1, "... nor is the log filled with it", how + ": " + std::to_string(pc->Get(&FakePc::log).size() - lines));
        Check(sampler->Failed(), "... and that there is nothing to follow is said", how);
        pc->Do([&] {
            pc->reads_fail = false;
            pc->breaks_after = -1;
        });
        Check(Until([&] { return !sampler->Failed() && moving(); }, 4000), "it is followed once it works", how);
    }

    // Off in the middle of it: at once, and quiet afterwards
    auto start = std::chrono::steady_clock::now();
    sampler->Run(false);
    Check(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(500), "it ends at once");
    Check(!sampler->Running() && !sampler->Latest() && !pc->Get(&FakePc::open), "and lets go of the device");
    int told = changes;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    Check(changes == told, "nothing is told afterwards");
    for (int i = 0; i < 20; i++) { // on and off in a row
        sampler->Run(true);
        if (i % 3 == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(i));
        sampler->Run(false);
    }
    Check(!pc->Get(&FakePc::open), "on and off in a row");
    for (const auto& line : pc->Get(&FakePc::log))
        Check(line.find("left behind") == std::string::npos, "no thread is left behind for nothing", line);

    // A format that makes no sense
    pc->Do([&] { pc->format = { 48000, 0, Sample::Float32 }; });
    sampler->Run(true);
    Check(Until([&] { return sampler->Failed(); }, 2000) && !moving(), "a format that makes no sense is no sound");
    sampler->Run(false);
    pc->Do([&] { pc->format = { 48000, 2, Sample::Float32 }; });

    // The thread that runs it hangs somewhere else: told to end from another one, it does
    sampler->Run(true);
    Check(Until(moving, 2000), "running once more");
    sampler->Quit();
    told = changes;
    Check(Until([&] { return !pc->Get(&FakePc::open); }, 5000) && sampler->Running(), "told to end without being waited for, it lets go of the device");
    Check(changes == told, "... and tells nothing any more");
    sampler->Run(false);
    Check(!sampler->Running(), "... and that thread, back again, finds it over");

    // An audio service that hangs doesn't hold up the lights
    sampler->Run(true);
    Check(Until(moving, 2000), "running again");
    pc->Do([&] { pc->hang = true; });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    start = std::chrono::steady_clock::now();
    sampler->Run(false);
    Check(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(1400), "a hanging audio service is left behind");
    pc->Do([&] { pc->hang = false; });
    Check(Until([&] { return !pc->Get(&FakePc::open); }, 2000), "and ends by itself later");
    sampler.reset();
    Check(!pc->Get(&FakePc::log).empty() && pc->Get(&FakePc::log)[0] == "following the sound that is played (48000 Hz, 2 channels)", "what the log says");
}

} // namespace

int MusicTests()
{
    BandTests();
    FormatTests();
    BeatTests();
    BeatLookTests();
    GainTests();
    SilenceTests();
    FlashTests();
    OtherRateTests();
    SlowTests();
    ListeningTests();
    CostTest();
    return failures;
}
