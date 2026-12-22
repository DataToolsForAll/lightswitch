// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The Lian Li driver against a USB bus in memory (usb-sim.cpp): what goes to one receiver and one
 * screen, byte for byte, and who gets what when there are more. Its log and its files go to
 * %TEMP%\lightswitch-tests (emptied at each start, so the last run's log can be read). */
#include "lighting/LianLi.hpp"
#include "usb-sim.hpp"

#include "WinSdk.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <thread>

using namespace usbsim;
using lianli::Content;
using lianli::Manager;

static int failures = 0;

static void Expect(bool ok, const char* what, const std::string& detail = {})
{
    if (!ok) {
        failures++;
        std::printf("FAIL: Lian Li: %s%s%s\n", what, detail.empty() ? "" : ": ", detail.c_str());
    }
}

/// Before anything in this program logs: %LOCALAPPDATA% is a folder of the test's own, so the
/// user's log and the running copy's files are never touched
static const std::wstring own_folder = [] {
    wchar_t temp[MAX_PATH] = {};
    GetEnvironmentVariableW(L"TEMP", temp, MAX_PATH);
    std::wstring dir = std::wstring(temp) + L"\\lightswitch-tests";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    CreateDirectoryW(dir.c_str(), nullptr);
    SetEnvironmentVariableW(L"LOCALAPPDATA", dir.c_str());
    return dir;
}();

/// Looks (under the bus's lock) until `what` is so, a few seconds at most
static bool Until(const std::function<bool()>& what, unsigned ms = 6000)
{
    for (auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);;) {
        {
            std::lock_guard lock(TheBus().mutex);
            if (what())
                return true;
        }
        if (std::chrono::steady_clock::now() >= end)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

static Content Plain(unsigned leds, uint8_t r, uint8_t g, uint8_t b)
{
    Content c;
    c.frames.emplace_back();
    for (unsigned i = 0; i < leds; i++)
        c.frames[0].insert(c.frames[0].end(), { r, g, b });
    return c;
}

/// Colors that move along: 12 frames
static Content Moving(unsigned leds)
{
    Content c;
    c.frame_ms = 33;
    for (unsigned f = 0; f < 12; f++) {
        c.frames.emplace_back();
        for (unsigned i = 0; i < leds; i++)
            c.frames[f].insert(c.frames[f].end(), { uint8_t(f * 20), uint8_t(i), uint8_t(f * 3 + i / 4) });
    }
    return c;
}

static uint64_t Hash(const Bytes& bytes)
{
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint8_t b : bytes)
        h = (h ^ b) * 0x100000001b3ull;
    return h;
}

static void Append(Bytes& to, const Bytes& more)
{
    to.insert(to.end(), more.begin(), more.end());
}

static const Mac home { 0x02, 0x10, 0x20, 0x30, 0x40, 0x01 };
static const Mac cable24 { 0x02, 0xaa, 0x00, 0x00, 0x00, 0x24 }, cable_gpu { 0x02, 0xaa, 0x00, 0x00, 0x00, 0x33 };

static Radio Strimer(Mac mac, Mac master, uint8_t type, unsigned leds, uint8_t channel, uint8_t rx)
{
    Radio r;
    r.mac = mac;
    r.master = master;
    r.type = type;
    r.leds = leds;
    r.channel = channel;
    r.rx = rx;
    return r;
}

/* One receiver with two cables, one screen: everything that goes out, from the first command to
 * the switch-off. The numbers are those of the driver of 0.11.1 (recorded from its unchanged
 * source): a PC with one of each must not notice that there can be more. */
static void OneOfEach()
{
    TheBus().Clear();
    Air air;
    air.radios = { Strimer(cable24, home, 2, 132, 8, 1), Strimer(cable_gpu, home, 3, 174, 8, 2) };
    Receiver receiver(air, 1, { 4 }, home);
    Screen screen(1, { 6 });
    auto jpeg = std::make_shared<Bytes>(3000, uint8_t(0x5a));
    {
        Manager m(false);
        m.SetContent("02:aa:00:00:00:24", Plain(132, 10, 20, 30));
        m.SetContent("02:aa:00:00:00:33", Moving(174));
        m.SetContent("ring", Plain(60, 1, 2, 3));
        m.SetScreenBrightness(50);
        m.SetScreenPicture(jpeg);
        Expect(!Until([&] { return !receiver.sent.empty() || !receiver.asked.empty() || !screen.commands.empty(); }, 100),
               "nothing is opened or sent while everything is off");
        m.SetEnabled(true, true, true);
        Expect(Until([&] {
                   return air.radios[0].uploads == 1 && air.radios[1].uploads == 1 && screen.ring_packets.size() == 3
                       && !screen.commands.empty() && screen.commands.back().code == 0x65;
               }),
               "the cables, the ring and the LCD get what they should show");
        auto listed = [&] {
            auto d = m.GetDevices();
            return d.size() == 3 && std::all_of(d.begin(), d.end(), [](const auto& i) { return i.confirmed; });
        };
        Expect(Until(listed), "both cables and the ring are listed, and say they show it");
        Expect(m.GetStatus() == "Connected", "the receiver is connected", m.GetStatus());
        m.SetEnabled(false, false, false);
        Expect(Until([&] { return air.radios[0].uploads == 2 && air.radios[1].uploads == 2 && screen.brightness == 0; }),
               "switched off, each is made dark once");
        Expect(Until([&] { return TheBus().open_handles == 0; }), "and let go of");
    }
    std::lock_guard lock(TheBus().mutex);
    Bytes out = receiver.asked[0];
    Append(out, receiver.Uploads());
    size_t clocks = 0;
    for (const auto& f : receiver.sent)
        if (f.Opcode() == 0x14) {
            if (!clocks++)
                Append(out, Bytes(f.data.begin(), f.data.end()));
            Expect(f.channel == 8 && f.target == 0xFF, "the clock goes to all, on the cables' channel");
        }
    Expect(clocks > 0 && receiver.address_asked == 0, "one receiver gets its clock and is not asked for its address");
    Expect(screen.ring_packets.size() == 6, "the ring got its frame and the dark one");
    for (const auto& p : screen.ring_packets)
        Append(out, p);
    std::string codes;
    for (const auto& c : screen.commands) {
        char hex[4];
        snprintf(hex, sizeof(hex), "%02X ", c.code);
        codes += hex;
        out.push_back(c.code);
        Append(out, c.params);
        Append(out, c.payload);
    }
    Expect(codes == "0E 7B 0F 34 65 0E ", "the LCD's commands", codes);
    Expect(air.radios[0].refused == 0 && air.radios[1].refused == 0, "no upload was refused");
    char seen[64];
    snprintf(seen, sizeof(seen), "%zu bytes, %016llx", out.size(), static_cast<unsigned long long>(Hash(out)));
    Expect(std::string(seen) == "14148 bytes, d24f5ab8653dd182", "the bytes are those of 0.11.1", seen);
}

int LianLiTests()
{
    OneOfEach();
    TheBus().Clear();
    return failures;
}
