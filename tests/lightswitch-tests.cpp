// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Unit tests for the pure parts that guard what leaves the PC and what comes in from outside:
 * the self-test report's scrubber (Lightswitch/Scrub.cpp) and the memory sensor block's
 * validation (common/MemorySensors.h). Run out\lightswitch-tests.exe; it prints each failure and
 * exits with the number of failures. It touches nothing on the PC. */

#include "MemorySensors.h"
#include "Scrub.hpp"

#include <cstdio>
#include <string>

static int failures = 0;

static void Check(bool ok, const char* what, const std::string& detail = {})
{
    if (!ok) {
        failures++;
        std::printf("FAIL: %s%s%s\n", what, detail.empty() ? "" : ": ", detail.c_str());
    }
}

static void Expect(const scrub::Context& c, const std::string& in, const std::string& want)
{
    std::string got = scrub::Line(in, c);
    Check(got == want, in.c_str(), "got \"" + got + "\", want \"" + want + "\"");
}

static void Absent(const scrub::Context& c, const std::string& in, const std::string& must_not_contain)
{
    std::string got = scrub::Line(in, c);
    Check(got.find(must_not_contain) == std::string::npos, in.c_str(), "still has \"" + must_not_contain + "\": " + got);
}

static void ScrubTests()
{
    scrub::Context c;
    c.paths = { { "C:\\Users\\Al\\AppData\\Local", "<localappdata>" },
                { "C:\\Users\\AL~1\\AppData\\Local\\Temp", "<temp>" },
                { "C:\\Users\\Al\\AppData\\Roaming", "<appdata>" },
                { "C:\\Users\\Al", "<profile>" },
                { "C:\\Users\\AL~1", "<profile>" } };
    c.words = { { "DESKTOP-7Q2X", "<pc>" }, { "Al", "<user>" } };

    // Profile paths, any case, long and short; not inside a longer name
    Expect(c, "log at C:\\Users\\Al\\AppData\\Local\\Lightswitch\\Lightswitch.log", "log at <localappdata>\\Lightswitch\\Lightswitch.log");
    Expect(c, "c:\\users\\al\\Desktop\\x.png", "<profile>\\Desktop\\x.png");
    Expect(c, "temp C:\\Users\\AL~1\\AppData\\Local\\Temp\\Lightswitch", "temp <temp>\\Lightswitch");
    Expect(c, "C:\\Users\\Alice\\file", "C:\\Users\\<user>\\file");
    // Other accounts and 8.3 forms that weren't in the context
    Expect(c, "C:\\Users\\JOHNSM~1\\AppData", "C:\\Users\\<user>\\AppData");
    Expect(c, "\"C:\\Users\\Bob Smith\\Desktop\\Lightswitch.exe\"", "\"C:\\Users\\<user>\\Desktop\\Lightswitch.exe\"");
    // User names of any length, as words only
    Expect(c, "Start: user Al, session 1", "Start: user <user>, session 1");
    Expect(c, "Alienware AW3225QF found", "Alienware AW3225QF found");
    Expect(c, "computer DESKTOP-7Q2X here", "computer <pc> here");
    // SIDs, every form
    Expect(c, "Run entry of S-1-5-21-1111111111-2222222222-3333333333-1001 removed", "Run entry of <sid> removed");
    Expect(c, "task Lightswitch-S-1-5-21-1-2-3-500", "task Lightswitch-<sid>");
    Expect(c, "as S-1-5-18", "as <sid>");
    // USB instance ids keep bus and hardware id only
    Expect(c, "Lian Li: USB\\VID_1CBE&PID_A088\\8D7A2C41F00B is gone", "Lian Li: USB\\VID_1CBE&PID_A088\\<id> is gone");
    Expect(c, "(USB\\VID_0000&PID_0002\\9&10364D03&0&4)", "(USB\\VID_0000&PID_0002\\<id>)");
    Expect(c, "hub port 9&10364D03&0&4 used", "hub port <port> used");
    Expect(c, "USB\\VID_1532&PID_028D", "USB\\VID_1532&PID_028D");
    // HID and display device paths
    Expect(c, "can't open \\\\?\\hid#vid_187c&pid_1013&mi_02#8&2a1c3f0&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030} (error 5)",
           "can't open <device VID_187C&PID_1013> (error 5)");
    Expect(c, "    path=\\\\?\\DISPLAY#DELA1CE#5&2f3e4d1&0&UID4353#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}", "    path=<display DELA1CE>");
    Expect(c, "gdi=\\\\.\\DISPLAY1", "gdi=\\\\.\\DISPLAY1");
    Expect(c, "HID#VID_1532&PID_0083&MI_00#7&1aa&0&0000", "<device VID_1532&PID_0083>");
    // MACs, serials
    Absent(c, "dongle aa:bb:cc:dd:ee:ff paired", "aa:bb:cc:dd:ee:ff");
    Absent(c, "mac 00-1A-2B-3C-4D-5E", "00-1A-2B-3C-4D-5E");
    Expect(c, "(serial PM2245H01234; the dock's is #a1b2c3)", "(serial <serial>; the dock's is #a1b2c3)");
    Expect(c, "serial: XYZ123456", "serial: <serial>");
    Expect(c, "serial numbers are removed", "serial numbers are removed");
    Expect(c, "(serial #1f2e3d; the dock's is #a1b2c3)", "(serial #1f2e3d; the dock's is #a1b2c3)");
    // Control characters (a forged second line)
    Expect(c, std::string("name\r12:00:00.000 Start: user x"), "name?12:00:00.000 Start: user x");
    // Several lines
    Check(scrub::Text("a S-1-5-18\nb C:\\Users\\Al\\x\r\n", c) == "a <sid>\nb <profile>\\x\n", "Text keeps lines");
    // Non-ASCII user name, other case
    scrub::Context u;
    u.paths = { { "C:\\Users\\\xC3\x89lise", "<profile>" } };   // "Élise"
    u.words = { { "\xC3\x89lise", "<user>" } };
    Expect(u, "c:\\users\\\xC3\xA9LISE\\Documents", "<profile>\\Documents"); // "éLISE"
    Expect(u, "user \xC3\xA9lise here", "user <user> here");
}

static memsensors::Block Good(uint64_t now)
{
    memsensors::Block b {};
    b.magic = memsensors::magic;
    b.version = memsensors::version;
    b.size = sizeof(b);
    b.sequence = 42;
    b.count = 2;
    b.tick = now - 1000;
    for (auto& t : b.tenths)
        t = memsensors::no_reading;
    b.tenths[0] = 412;
    b.tenths[1] = 455;
    b.address[0] = 0x51;
    b.address[1] = 0x53;
    b.status = 0;
    return b;
}

static void SensorTests()
{
    const uint64_t now = 1000000;
    memsensors::Block b = Good(now);
    memsensors::Reading r = memsensors::Validate(b, now);
    Check(r.valid && r.count == 2 && r.HottestDegrees() == 46, "a good block is read (45.5 -> 46)");

    auto bad = [&](const char* what, auto change) {
        memsensors::Block x = Good(now);
        change(x);
        Check(!memsensors::Validate(x, now).valid, what);
    };
    bad("wrong magic", [](memsensors::Block& x) { x.magic = 0; });
    bad("wrong version", [](memsensors::Block& x) { x.version = 2; });
    bad("wrong size", [](memsensors::Block& x) { x.size = 63; });
    bad("odd sequence (mid-write)", [](memsensors::Block& x) { x.sequence = 43; });
    bad("count over 8", [](memsensors::Block& x) { x.count = 9; });
    bad("tick in the future", [&](memsensors::Block& x) { x.tick = now + 1; });
    bad("stale", [&](memsensors::Block& x) { x.tick = now - memsensors::stale_ms - 1; });
    bad("too hot", [](memsensors::Block& x) { x.tenths[0] = 1501; });
    bad("too cold", [](memsensors::Block& x) { x.tenths[1] = -401; });
    bad("reading beyond the count", [](memsensors::Block& x) { x.tenths[5] = 300; });
    bad("unknown status", [](memsensors::Block& x) { x.status = 99; });

    memsensors::Block none = Good(now);
    none.count = 0;
    for (auto& t : none.tenths)
        t = memsensors::no_reading;
    none.status = uint32_t(memsensors::Status::NoPawnIO);
    r = memsensors::Validate(none, now);
    Check(r.valid && r.HottestDegrees() == -1, "a block with no modules says nothing");

    memsensors::Block neg = Good(now);
    neg.tenths[0] = -55;
    neg.tenths[1] = -126;
    Check(memsensors::Validate(neg, now).HottestDegrees() == -6, "negative readings round half away from zero");
}

int main()
{
    ScrubTests();
    SensorTests();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "all passed", failures, failures == 1 ? "" : "s");
    return failures;
}
