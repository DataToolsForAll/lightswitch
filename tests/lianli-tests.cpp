// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The Lian Li driver against a USB bus in memory (usb-sim.cpp): what goes to one receiver and one
 * screen, byte for byte, and who gets what when there are more. Its log and its files go to
 * %TEMP%\lightswitch-tests-<number> (emptied at each start, so the last run's log can be read). */
#include "lighting/LianLi.hpp"
#include "lighting/LianLiRadio.hpp"
#include "usb-sim.hpp"

#include "WinSdk.h"
#include "ran-clock.hpp"

#include <ole2.h>
#include <wincodec.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <thread>

using usbsim::Air;
using usbsim::Bytes;
using usbsim::Mac;
using usbsim::Radio;
using usbsim::Receiver;
using usbsim::Screen;
using usbsim::TheBus;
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
    // (one for each build of this program: two may run at a time)
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring dir = std::wstring(temp) + L"\\lightswitch-tests-" + std::to_wstring(std::hash<std::wstring>()(self) % 100000);
    // (and one for each suite: they run side by side, and each empties its folder as it starts)
    if (const wchar_t* only = wcsstr(GetCommandLineW(), L" --only "))
        dir += std::wstring(L"-") + (only + 8);
    if (wcsstr(GetCommandLineW(), L" --stand-in ")) // (started by closing-tests.cpp, from a folder in there)
        return dir;
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    CreateDirectoryW(dir.c_str(), nullptr);
    SetEnvironmentVariableW(L"LOCALAPPDATA", dir.c_str());
    return dir;
}();

/// Looks (under the bus's lock) until `what` is so, a few seconds at most
static bool Until(const std::function<bool()>& what, unsigned ms = 30000)
{
    for (const uint64_t end = ran_clock::Ms() + ms;;) {
        {
            std::lock_guard lock(TheBus().mutex);
            if (what())
                return true;
        }
        if (ran_clock::Ms() >= end)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

/* What a ring was made to show, one after another. A frame goes out in three packets, and the driver
 * sends one that stays the same again every five seconds: on a busy PC that happens in the middle
 * of a test. So a frame that comes again counts once, but only as often as the time allows. */
static std::vector<Bytes> RingShows(const Screen& s, uint64_t ms)
{
    std::vector<Bytes> shows;
    size_t again = 0;
    for (size_t i = 0; i + 3 <= s.ring_packets.size(); i += 3) {
        Bytes frame;
        for (size_t p = i; p < i + 3; p++)
            frame.insert(frame.end(), s.ring_packets[p].begin(), s.ring_packets[p].end());
        if (!shows.empty() && shows.back() == frame)
            again++;
        else
            shows.push_back(std::move(frame));
    }
    Expect(again <= ms / 5000, "a ring's frame goes out again only after five seconds", std::to_string(again) + " times in " + std::to_string(ms) + " ms");
    return shows;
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
    const uint64_t begun = GetTickCount64();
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
                   return air.radios[0].uploads == 1 && air.radios[1].uploads == 1 && screen.ring_packets.size() >= 3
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
    const auto ring = RingShows(screen, GetTickCount64() - begun);
    Expect(ring.size() == 2 && screen.ring_packets.size() % 3 == 0, "the ring got its frame and the dark one", std::to_string(ring.size()));
    for (const auto& frame : ring)
        Append(out, frame);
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

//---------------------------------------------------------------------------
// What is decided without a device

static lianli::Record Rec(Mac mac, Mac master, uint8_t type, uint8_t channel = 8, uint8_t fans = 0, std::array<uint8_t, 4> kinds = {})
{
    lianli::Record r;
    r.mac = mac;
    r.master_mac = master;
    r.device_type = type;
    r.channel = channel;
    r.fans = fans;
    r.fan_types = kinds;
    return r;
}

static const Mac second_home { 0x02, 0x10, 0x20, 0x30, 0x40, 0x02 }, neighbor { 0x02, 0x99, 0x99, 0x99, 0x99, 0x01 };
static const Mac cable_b { 0x02, 0xbb, 0x00, 0x00, 0x00, 0x33 }, cable_c { 0x02, 0xbb, 0x00, 0x00, 0x00, 0x24 };
static const Mac fans_a { 0x02, 0xcc, 0x00, 0x00, 0x00, 0x01 }, fans_b { 0x02, 0xcc, 0x00, 0x00, 0x00, 0x02 };

static void Decisions()
{
    using namespace lianli;
    uint8_t raw[RECORD_SIZE] = { 2, 0xcc, 0, 0, 0, 1, 2, 0x10, 0x20, 0x30, 0x40, 1, 12, 5 };
    raw[19] = 13;
    raw[20] = 0x80;
    raw[23] = 7;
    raw[24] = raw[25] = raw[26] = 36;
    raw[28] = 0x40;
    Expect(!ReadRecord(raw), "a record without its marker is none");
    raw[41] = RECORD_MARKER;
    auto r = ReadRecord(raw);
    Expect(r && r->mac == fans_a && r->master_mac == home && r->channel == 12 && r->rx_type == 5 && r->fans == 3 && r->reversed
               && r->follows_board && r->effect_index == 0x80000007,
           "a record is read");
    auto d = r ? DescribeWireless(*r) : std::nullopt;
    Expect(d && d->untested && d->LedCount() == 132 && d->lanes == 3 && d->fans_reversed && d->kind == DeviceKind::Cooling,
           "three SL-INF fans chained from the other end");
    raw[18] = 0xFF;
    Expect(!ReadRecord(raw), "the receiver's own record is no device");

    auto leds = [](uint8_t type, uint8_t fans, std::array<uint8_t, 4> kinds) {
        auto info = DescribeWireless(Rec(fans_a, home, type, 8, fans, kinds));
        return info ? info->LedCount() : 0;
    };
    Expect(leds(0, 4, { 20, 21, 22, 23 }) == 160 && leds(0, 2, { 28, 35, 0, 0 }) == 52 && leds(0, 1, { 63, 0, 0, 0 }) == 9,
           "fans of one kind");
    Expect(leds(0, 2, { 20, 28, 0, 0 }) == 0 && leds(0, 2, { 20, 0, 0, 0 }) == 0 && leds(0, 0, {}) == 0 && leds(0, 5, { 20, 20, 20, 20 }) == 0
               && leds(0, 1, { 99, 0, 0, 0 }) == 0 && leds(12, 1, { 20, 0, 0, 0 }) == 0 && leds(10, 9, {}) == 0,
           "fans of different or unknown kinds, and unknown devices, are left alone");
    auto cooler = DescribeWireless(Rec(fans_a, home, 11, 8, 0)), lit_case = DescribeWireless(Rec(fans_a, home, 65));
    Expect(cooler && cooler->cooler && cooler->LedCount() == 24 && lit_case && !lit_case->cooler, "a cooler without fans is a cooler, a case is not");
    Expect(leds(10, 3, {}) == 96 && leds(65, 0, {}) == 96 && leds(66, 0, {}) == 88 && leds(2, 0, {}) == 132 && leds(3, 0, {}) == 174
               && leds(1, 0, {}) == 116 && leds(4, 0, {}) == 88,
           "a cooler, the cases and the Strimers");
    for (unsigned type = 0; type < 256; type++)
        for (uint8_t fans = 0; fans < 20; fans++) {
            auto info = DescribeWireless(Rec(fans_a, home, uint8_t(type), 8, fans, { 43, 44, 45, 46 }));
            Expect(!info || (info->LedCount() > 0 && info->LedCount() <= 255), "no layout is bigger than an upload can be");
        }

    std::vector<uint8_t> two { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    Expect(FansReversed(two, 2) == std::vector<uint8_t> { 7, 8, 9, 10, 11, 12, 1, 2, 3, 4, 5, 6 } && FansReversed(two, 5) == two
               && FansReversed(two, 1) == two,
           "the fans' order is turned, each fan's own LEDs are not");

    UsbCount usb;
    for (const wchar_t* id : { L"USB\\VID_0416&PID_8040\\5&1", L"USB\\VID_0416&PID_8041\\5&2", L"USB\\VID_0416&PID_8050\\5&3",
                               L"USB\\VID_0416&PID_8050&MI_00\\6&1", L"USB\\VID_0416&PID_8050&MI_01\\6&2", L"USB\\VID_1CBE&PID_A088\\1" })
        usb.Add(id);
    Presence one = usb.Seen();
    Expect(one.dongle && one.ring && one.lcd && !one.vision && one.receivers == 1 && one.screens == 1, "one of each, whatever its parts");
    usb.Add(L"USB\\VID_1A86&PID_E304\\5&4");
    usb.Add(L"USB\\VID_1CBE&PID_A092\\1");
    Expect(usb.Seen().receivers == 2 && usb.Seen().vision, "a second receiver of the other revision, and a Vision");

    // Whose devices
    std::vector<Record> air { Rec(cable24, home, 2), Rec(cable_b, second_home, 3, 12), Rec(cable_c, second_home, 2, 12) };
    auto pick = [&](std::optional<Mac> own, bool several, std::vector<Mac> others, bool first) {
        auto p = PickMaster(air, own, several, others, first);
        return p ? p->master : Mac {};
    };
    Expect(pick({}, false, {}, true) == second_home, "one receiver: what most cables say, as always");
    Expect(pick(home, true, {}, true) == home && pick(home, false, {}, true) == home && pick(second_home, true, { home }, false) == second_home,
           "a receiver that says which it is drives its own");
    Expect(pick(neighbor, true, {}, true) == Mac {}, "and nothing when none is paired to it");
    Expect(pick({}, true, { home }, false) == second_home, "a silent one drives what is left when the others are known");
    Expect(pick({}, true, {}, false) == Mac {} && pick({}, true, {}, true) == second_home,
           "two silent ones: the first as always, the other nothing");
    Expect(OwnAddressNeeded(air) && !OwnAddressNeeded({ air[1], air[2] }) && !OwnAddressNeeded({}), "devices of two receivers in the air are noticed");
    air = { Rec(fans_a, neighbor, 0, 8, 1, { 20 }), Rec(fans_b, neighbor, 0, 8, 1, { 20 }), Rec(cable24, home, 2) };
    Expect(pick({}, false, {}, true) == home, "fans don't outvote a cable");
    air.pop_back();
    Expect(pick({}, false, {}, true) == neighbor && OwnAddressNeeded(air), "without a cable the fans say it, and the receiver is asked");
    air = { Rec(fans_a, Mac {}, 0, 8, 1, { 20 }), Rec(fans_b, Mac {}, 0, 8, 1, { 20 }), Rec(cable24, home, 2) };
    Expect(pick({}, false, {}, true) == home && !OwnAddressNeeded(air), "unpaired fans say nothing");

    // Which is the first
    Places p;
    p.Assign({ "1-4", "1-7" }, { false, false });
    Expect(p.At(0) == "1-4" && p.At(1) == "1-7" && p.At(2).empty(), "two get their numbers in the bus's order");
    p.Assign({ "1-7" }, { false, true });
    Expect(p.At(0).empty() && p.At(1) == "1-7", "one that is open keeps its number when the other goes");
    p.Assign({ "1-3", "1-7" }, { false, true });
    Expect(p.At(0) == "1-3" && p.At(1) == "1-7", "and the one that comes takes the free one");
    p.Assign({ "1-7" }, { false, false });
    Expect(p.At(0) == "1-7" && p.At(1).empty(), "the last one left is the first");
}

//---------------------------------------------------------------------------
// More than one receiver

static lianli::Presence There(unsigned receivers, unsigned screens = 0)
{
    lianli::Presence p;
    p.receivers = receivers;
    p.screens = screens;
    return p;
}

/// Every upload `receiver` sent went to a device paired to `master`, on that device's channel, and
/// its clock to no other's
static bool OnlyItsOwn(const Receiver& receiver, Air& air, const Mac& master)
{
    for (const auto& f : receiver.sent) {
        if (f.Master() != master)
            return false;
        if (f.Opcode() != 0x20)
            continue;
        const Radio* r = air.Find(f.To());
        if (!r || r->master != master || r->channel != f.channel || r->rx != f.target)
            return false;
    }
    return true;
}

static void TwoReceivers()
{
    TheBus().Clear();
    Air air;
    air.radios = { Strimer(cable24, home, 2, 132, 8, 1), Strimer(cable_b, second_home, 3, 174, 12, 1), Strimer(cable_c, second_home, 2, 132, 12, 2),
                   Strimer(cable_gpu, neighbor, 3, 174, 20, 1) };
    // (one of each revision; the second is found first, and speaks for more cables)
    Receiver b(air, 1, { 2 }, second_home, false), a(air, 1, { 7, 3 }, home);
    {
        Manager m(false);
        m.Expect(There(2));
        m.SetContent("02:aa:00:00:00:24", Plain(132, 1, 2, 3));
        m.SetContent("02:bb:00:00:00:33", Plain(174, 4, 5, 6));
        m.SetContent("02:bb:00:00:00:24", Plain(132, 7, 8, 9));
        m.SetContent("02:aa:00:00:00:33", Plain(174, 7, 7, 7));
        m.SetEnabled(true, false, false);
        Expect(Until([&] { return air.radios[0].uploads == 1 && air.radios[1].uploads == 1 && air.radios[2].uploads == 1; }),
               "with two receivers every cable gets its colors");
        Expect(Until([&] { return m.GetDevices().size() == 3 && m.GetStatus() == "Connected"; }), "each cable is listed once", m.GetStatus());
        Expect(Until([&] { return a.sent.size() > 5 && b.sent.size() > 5; }), "both keep their cables in step");

        b.Unplug();
        m.Expect(There(1));
        m.Check();
        Expect(Until([&] { return m.GetDevices().size() == 1 && m.GetStatus() == "Connected"; }), "one pulled out takes its own cables along",
               m.GetStatus());
        m.SetContent("02:aa:00:00:00:24", Plain(132, 9, 9, 9));
        Expect(Until([&] { return air.radios[0].uploads == 2; }), "the other goes on");

        // Back in, and new colors for its cable meanwhile
        m.SetContent("02:bb:00:00:00:33", Plain(174, 0, 0, 9));
        b.Plug();
        m.Expect(There(2));
        Expect(Until([&] { return m.GetDevices().size() == 3 && air.radios[1].uploads >= 2 && air.radios[1].shown[2] == 9; }),
               "plugged in again, it is driven again");

        a.Unplug();
        m.Expect(There(1));
        m.Check();
        Expect(Until([&] { return m.GetDevices().size() == 2 && m.GetStatus() == "Connected"; }), "and so when the other one goes",
               m.GetStatus());
        a.Plug();
        m.Expect(There(2));
        Expect(Until([&] { return m.GetDevices().size() == 3 && a.rx->claimed && b.rx->claimed; }), "and comes back");

        int before;
        {
            std::lock_guard lock(TheBus().mutex);
            before = a.tx->opened + b.tx->opened;
        }
        m.Reconnect();
        Expect(Until([&] { return a.tx->opened + b.tx->opened == before + 2 && m.GetDevices().size() == 3; }), "Reconnect opens both again");
        m.SetEnabled(false, false, false);
        Expect(Until([&] { return TheBus().open_handles == 0; }), "switched off, both are let go of");
    }
    std::lock_guard lock(TheBus().mutex);
    auto dark = [](const Radio& r) { return !r.shown.empty() && std::all_of(r.shown.begin(), r.shown.end(), [](uint8_t v) { return v == 0; }); };
    Expect(dark(air.radios[0]) && dark(air.radios[1]) && dark(air.radios[2]), "and all their cables dark");
    Expect(OnlyItsOwn(a, air, home) && OnlyItsOwn(b, air, second_home), "neither ever sent anything to the other's");
    Expect(air.radios[3].uploads + air.radios[3].refused == 0, "nor to a neighbor's");
    Expect(a.address_asked > 0 && b.address_asked > 0, "each was asked which it is");
}

/// The first one is gone for so long that it is looked for once a minute only, and then the
/// connection of the other breaks (as it does when the PC sleeps)
static void LastOneLeft()
{
    TheBus().Clear();
    Air air;
    air.radios = { Strimer(cable24, home, 2, 132, 8, 1), Strimer(cable_b, second_home, 3, 174, 12, 1) };
    Receiver a(air, 1, { 1 }, home), b(air, 1, { 2 }, second_home);
    Manager m(false);
    m.Expect(There(2));
    m.SetEnabled(true, false, false);
    Expect(Until([&] { return m.GetDevices().size() == 2; }), "both receivers are driven");
    a.Unplug();
    m.Expect(There(1));
    for (int i = 0; i < 40; i++) {
        m.Check();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    m.SetContent("02:bb:00:00:00:33", Plain(174, 4, 5, 6));
    Expect(Until([&] { return air.radios[1].uploads == 1; }), "the one left goes on");
    b.Unplug();
    b.Plug();
    m.SetContent("02:bb:00:00:00:33", Plain(174, 9, 5, 6));
    Expect(Until([&] { return b.tx->opened == 2 && air.radios[1].uploads == 2; }, 8000), "and is opened again soon when its connection breaks");
    a.Plug();
    m.Expect(There(2));
    Expect(Until([&] { return m.GetDevices().size() == 2; }), "the first is driven again when it is back");
}

/// One that takes a while to say which it is
static void SlowAnswer()
{
    TheBus().Clear();
    Air air;
    air.radios = { Strimer(cable24, home, 2, 132, 8, 1), Strimer(cable_b, neighbor, 3, 174, 12, 1), Strimer(cable_c, neighbor, 2, 132, 12, 2) };
    Receiver a(air, 1, { 1 }, home);
    a.thinks_ms = 300;
    Manager m(false);
    m.SetContent("02:aa:00:00:00:24", Plain(132, 1, 2, 3));
    m.SetEnabled(true, false, false);
    Expect(Until([&] { return air.radios[0].uploads == 1; }), "a receiver that takes a while to say which it is is waited for");
    std::lock_guard lock(TheBus().mutex);
    Expect(OnlyItsOwn(a, air, home) && a.address_asked == 1, "and asked once");
}

static void SilentReceiver()
{
    TheBus().Clear();
    Air air;
    air.radios = { Strimer(cable24, home, 2, 132, 8, 1), Strimer(cable_b, second_home, 3, 174, 12, 1) };
    Receiver a(air, 1, { 4 }, home), b(air, 1, { 4 }, second_home);
    a.tells_address = false;
    b.tx->ports = { 4, 3 }; // (their parts on one hub, without one of their own each)
    b.rx->ports = { 4, 4 };
    Manager m(false);
    m.Expect(There(2));
    m.SetContent("02:aa:00:00:00:24", Plain(132, 1, 2, 3));
    m.SetContent("02:bb:00:00:00:33", Plain(174, 4, 5, 6));
    m.SetEnabled(true, false, false);
    Expect(Until([&] { return air.radios[0].uploads == 1 && air.radios[1].uploads == 1; }, 12000),
           "one that doesn't say which it is gets the cables that are left");
    std::lock_guard lock(TheBus().mutex);
    Expect(OnlyItsOwn(a, air, home) && OnlyItsOwn(b, air, second_home), "and never another's");
}

/// L-Connect has one of two receivers open, and lets go of it later
static void OneHeld()
{
    TheBus().Clear();
    Air air;
    air.radios = { Strimer(cable24, home, 2, 132, 8, 1), Strimer(cable_b, second_home, 3, 174, 12, 1) };
    Receiver a(air, 1, { 1 }, home), b(air, 1, { 2 }, second_home);
    a.tx->held = true;
    Manager m(false);
    m.Expect(There(2));
    m.SetContent("02:aa:00:00:00:24", Plain(132, 1, 2, 3));
    m.SetContent("02:bb:00:00:00:33", Plain(174, 4, 5, 6));
    m.SetEnabled(true, false, false);
    Expect(Until([&] { return air.radios[1].uploads == 1; }), "one held by another program doesn't stop the other");
    Expect(m.GetStatus().find("busy") != std::string::npos, "and is said to be busy", m.GetStatus());
    {
        std::lock_guard lock(TheBus().mutex);
        a.tx->held = false;
    }
    m.Check();
    Expect(Until([&] { return air.radios[0].uploads == 1; }), "let go of, it is driven too");
    std::lock_guard lock(TheBus().mutex);
    Expect(OnlyItsOwn(a, air, home) && OnlyItsOwn(b, air, second_home), "each its own");
}

/// One receiver, and a neighbor's cables in the air (more of them than its own)
static void Neighbor()
{
    TheBus().Clear();
    Air air;
    air.radios = { Strimer(cable24, home, 2, 132, 8, 1), Strimer(cable_b, neighbor, 3, 174, 12, 1), Strimer(cable_c, neighbor, 2, 132, 12, 2) };
    Receiver a(air, 1, { 1 }, home);
    Manager m(false);
    for (const char* id : { "02:aa:00:00:00:24", "02:bb:00:00:00:24" })
        m.SetContent(id, Plain(132, 1, 2, 3));
    m.SetEnabled(true, false, false);
    Expect(Until([&] { return air.radios[0].uploads == 1 && m.GetDevices().size() == 1; }), "a neighbor's cables are not listed");
    // Opened again while its own cable is not heard yet
    int opened;
    {
        std::lock_guard lock(TheBus().mutex);
        Expect(OnlyItsOwn(a, air, home), "nor sent anything");
        std::swap(air.radios[0], air.radios[2]);
        air.radios.pop_back();
        opened = a.tx->opened;
    }
    m.Reconnect();
    // (its clock may go out once more before it is closed: what counts is what is sent once it is open again)
    Expect(Until([&] {
               if (a.tx->opened == opened)
                   return false;
               a.sent.clear();
               return true;
           }),
           "Reconnect opens it again");
    Expect(!Until([&] { return !a.sent.empty(); }, 2500) && m.GetDevices().empty(), "opened again, it does not believe the neighbor's cables alone");
}

static Radio FanGroup(Mac mac, Mac master, uint8_t fans, uint8_t kind, unsigned leds)
{
    Radio r = Strimer(mac, master, 0, leds, 8, 1);
    r.fans = fans;
    for (int i = 0; i < fans; i++)
        r.fan_types[size_t(i)] = kind;
    return r;
}

/// Fans in the air that are a neighbor's, or paired to nobody yet
static void ForeignFans(const Mac& paired_to)
{
    TheBus().Clear();
    Air air;
    air.radios = { FanGroup(fans_a, paired_to, 1, 20, 40) };
    Receiver a(air, 1, { 1 }, home);
    Manager m(false);
    m.SetContent("02:cc:00:00:00:01", Plain(40, 1, 2, 3));
    m.SetEnabled(true, false, false);
    Expect(!Until([&] { return !m.GetDevices().empty() || !a.sent.empty(); }, 2500), "a neighbor's fans, and unpaired ones, are not taken for one's own");
}

/// A chain that is listed with one fan first, and then with all three
static void FansArrive()
{
    TheBus().Clear();
    Air air;
    air.radios = { FanGroup(fans_a, home, 1, 20, 40) };
    Receiver a(air, 1, { 1 }, home);
    Manager m(false);
    m.SetContent("02:cc:00:00:00:01", Plain(40, 1, 2, 3));
    m.SetEnabled(true, false, false);
    Expect(Until([&] { auto d = m.GetDevices(); return d.size() == 1 && d[0].confirmed && d[0].verified; }), "one fan is lit");
    {
        std::lock_guard lock(TheBus().mutex);
        air.radios[0] = FanGroup(fans_a, home, 3, 20, 120);
        air.radios[0].deaf = true;
    }
    Expect(Until([&] { auto d = m.GetDevices(); return d.size() == 1 && d[0].fans == 3 && !d[0].verified && !d[0].confirmed; }),
           "with more fans, what was proved for one is not said of three");
    m.SetContent("02:cc:00:00:00:01", Plain(120, 1, 2, 3));
    {
        std::lock_guard lock(TheBus().mutex);
        air.radios[0].deaf = false;
    }
    Expect(Until([&] { return air.radios[0].uploads == 1 && air.radios[0].shown.size() == 360; }), "and all are lit");
}

//---------------------------------------------------------------------------
// Fans

static void Fans()
{
    TheBus().Clear();
    Air air;
    Radio left = Strimer(fans_a, home, 0, 132, 8, 1), board = Strimer(fans_b, home, 0, 80, 8, 2);
    left.fans = 13; // three, chained from the other end
    left.fan_types = { 36, 36, 36, 0 };
    board.fans = 2;
    board.fan_types = { 20, 20, 0, 0 };
    board.status = 0x40;
    air.radios = { left, board };
    Receiver a(air, 1, { 1 }, home);
    Manager m(false);
    m.SetEnabled(true, false, false);
    auto listed = [&](const char* id) -> std::optional<lianli::DeviceInfo> {
        for (const auto& d : m.GetDevices())
            if (d.id == id)
                return d;
        return std::nullopt;
    };
    Expect(Until([&] { return m.GetDevices().size() == 2; }), "wireless fans are listed");
    auto l = listed("02:cc:00:00:00:01"), f = listed("02:cc:00:00:00:02");
    Expect(l && l->untested && l->fans == 3 && f && f->follows_board && f->untested, "as untested, with what they follow");
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    {
        std::lock_guard lock(TheBus().mutex);
        Expect(a.sent.empty(), "and nothing goes on the air while none is lit from here");
    }
    Content three;
    three.frames.emplace_back();
    for (uint8_t fan = 1; fan <= 3; fan++)
        three.frames[0].insert(three.frames[0].end(), 44 * 3, fan);
    m.SetContent("02:cc:00:00:00:01", three);
    m.SetContent("02:cc:00:00:00:02", Plain(80, 5, 5, 5));
    Expect(Until([&] { return air.radios[0].uploads == 1; }), "lit, they get their colors");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    {
        std::lock_guard lock(TheBus().mutex);
        const auto& s = air.radios[0].shown;
        Expect(s.size() == 396 && s[0] == 3 && s[132] == 2 && s[264] == 1, "in the order of the fans");
        Expect(air.radios[1].uploads + air.radios[1].refused == 0, "fans that follow the mainboard are sent nothing");
        air.radios[1].status = 0;
    }
    Expect(Until([&] { return air.radios[1].uploads == 1; }), "until they stop following it");
    Expect(Until([&] { auto d = listed("02:cc:00:00:00:01"); return d && d->verified && d->confirmed; }), "an upload taken proves the layout");
}

//---------------------------------------------------------------------------
// Screens

/// A JPEG of that size, as the picture editor makes them
static std::shared_ptr<const Bytes> Jpeg(UINT w, UINT h)
{
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    auto out = std::make_shared<Bytes>();
    IWICImagingFactory* wic = nullptr;
    IStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    std::vector<BYTE> pixels(size_t(w) * h * 3);
    for (size_t i = 0; i < pixels.size(); i++)
        pixels[i] = BYTE(i / (w * 3) * 200 / h);
    GUID format = GUID_WICPixelFormat24bppBGR;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))
        && SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))
        && SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder))
        && SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr))
        && SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(w, h)) && SUCCEEDED(frame->SetPixelFormat(&format))
        && SUCCEEDED(frame->WritePixels(h, w * 3, UINT(pixels.size()), pixels.data())) && SUCCEEDED(frame->Commit())
        && SUCCEEDED(encoder->Commit())) {
        STATSTG stat {};
        stream->Stat(&stat, STATFLAG_NONAME);
        stream->Seek({}, STREAM_SEEK_SET, nullptr);
        out->resize(size_t(stat.cbSize.QuadPart));
        ULONG read = 0;
        stream->Read(out->data(), ULONG(out->size()), &read);
    }
    if (frame)
        frame->Release();
    if (encoder)
        encoder->Release();
    if (stream)
        stream->Release();
    if (wic)
        wic->Release();
    CoUninitialize();
    return out;
}

/// "464x1920" of a baseline JPEG
static std::string JpegSize(const Bytes& j)
{
    for (size_t i = 2; i + 9 < j.size() && j[i] == 0xFF; i += 2u + (size_t(j[i + 2]) << 8 | j[i + 3]))
        if (j[i + 1] == 0xC0)
            return std::to_string(j[i + 7] << 8 | j[i + 8]) + "x" + std::to_string(j[i + 5] << 8 | j[i + 6]);
    return "no baseline JPEG";
}

static bool Shows(const Screen& s, const Bytes& picture)
{
    return !s.commands.empty() && std::any_of(s.commands.begin(), s.commands.end(), [&](const auto& c) { return c.code == 0x65 && c.payload == picture; });
}

static void TwoScreens()
{
    TheBus().Clear();
    Screen one(1, { 6 }), two(1, { 9 });
    auto jpeg = std::make_shared<Bytes>(3000, uint8_t(0x5a)), next = std::make_shared<Bytes>(2000, uint8_t(0x5b));
    lianli::Parts all;
    all.ring = { true, true };
    all.lcd = { true, true, false };
    Manager m(false);
    m.Expect(There(0, 2));
    m.SetContent("ring", Plain(60, 1, 2, 3));
    m.SetContent("ring2", Plain(60, 4, 5, 6));
    m.SetScreenBrightness(100, 0);
    m.SetScreenBrightness(25, 1);
    m.SetScreenPicture(jpeg);
    m.SetEnabled(all);
    Expect(Until([&] { return Shows(one, *jpeg) && Shows(two, *jpeg) && one.ring_packets.size() >= 3 && two.ring_packets.size() >= 3; }),
           "both screens get the picture, and both rings their colors");
    auto ring = [](const Screen& s) { return s.ring_packets.empty() ? 0 : s.ring_packets[0][4]; };
    Expect(ring(one) + ring(two) == 5, "each ring its own");
    // (which is the first is the bus's order; the two parts of one screen have to agree)
    Expect(ring(one) == 1 ? one.brightness == 100 && two.brightness == 10 : one.brightness == 10 && two.brightness == 100,
           "a screen's LCD and its ring are of one number");
    Expect(m.GetDevices().size() == 2 && m.HasScreen(), "both rings are listed");
    Screen& second = ring(one) == 1 ? two : one;
    Screen& first = ring(one) == 1 ? one : two;
    second.Unplug();
    m.Expect(There(0, 1));
    all.ring[1] = all.lcd[1] = false;
    m.SetEnabled(all);
    m.SetScreenPicture(next);
    Expect(Until([&] { return Shows(first, *next); }), "one pulled out leaves the other going");
    size_t inits = 0;
    {
        std::lock_guard lock(TheBus().mutex);
        inits = size_t(std::count_if(first.commands.begin(), first.commands.end(), [](const auto& c) { return c.code == 0x7B; }));
        Expect(!Shows(second, *next), "and gets nothing");
    }
    Expect(inits == 1, "the one that stays is not set up again");
    second.Plug();
    m.Expect(There(0, 2));
    all.ring[1] = all.lcd[1] = true;
    m.SetEnabled(all);
    Expect(Until([&] { return Shows(second, *next); }), "plugged in again, it shows the picture too");
    m.SetEnabled(false, false, false);
    Expect(Until([&] { return TheBus().open_handles == 0 && one.brightness == 0 && two.brightness == 0; }), "switched off, both go dark");
}

static void Vision()
{
    TheBus().Clear();
    Screen vision(1, { 3 }, 0xA092, false);
    auto jpeg = Jpeg(480, 1920);
    Expect(JpegSize(*jpeg) == "480x1920", "the test's own picture", JpegSize(*jpeg));
    lianli::Parts parts;
    parts.lcd[lianli::lcd_vision] = true;
    Manager m(false);
    m.SetScreenBrightness(100, lianli::lcd_vision);
    m.SetScreenPicture(jpeg);
    m.SetEnabled(parts);
    Expect(Until([&] { return !vision.commands.empty() && vision.commands.back().code == 0x65; }), "a Vision 9.2 gets the picture");
    {
        std::lock_guard lock(TheBus().mutex);
        const auto& c = vision.commands.back();
        Expect(JpegSize(c.payload) == "464x1920", "made to fit it", JpegSize(c.payload));
        uint32_t said = uint32_t(c.params[0]) << 24 | uint32_t(c.params[1]) << 16 | uint32_t(c.params[2]) << 8 | c.params[3];
        Expect(said == c.payload.size(), "and its true size said");
    }
    // Something that is no picture is left out, and the panel goes on
    m.SetScreenPicture(std::make_shared<Bytes>(500, uint8_t(1)));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    auto again = Jpeg(480, 1919);
    m.SetScreenPicture(again);
    Expect(Until([&] { return JpegSize(vision.commands.back().payload) == "464x1919"; }), "a broken picture is left out");
    Expect(vision.lcd->opened == 1, "without opening the panel again");
}

int LianLiTests()
{
    Decisions();
    OneOfEach();
    TwoReceivers();
    LastOneLeft();
    SilentReceiver();
    OneHeld();
    SlowAnswer();
    Neighbor();
    ForeignFans(neighbor);
    ForeignFans(Mac {});
    Fans();
    FansArrive();
    TwoScreens();
    Vision();
    TheBus().Clear();
    return failures;
}
