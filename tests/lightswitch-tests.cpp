// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Unit tests for the pure parts that guard what leaves the PC and what comes in from outside:
 * the self-test report's scrubber (Lightswitch/Scrub.cpp), the memory sensor block's
 * validation (common/MemorySensors.h), and the vendor program table with the command lines that
 * "Close them" and Restart OpenRGB run with administrator rights (Lightswitch/lighting/VendorPrograms.cpp), and
 * when an SDR content brightness change is told to Chromium-based programs (Lightswitch/SdrNotice.hpp,
 * which sends nothing itself), and the test that keeps the sensor helper from resetting a port that
 * is no longer the Universal Screen's (common/ScreenPortMemory.h). Run
 * out\lightswitch-tests.exe; it prints each failure and exits with the number of failures. It
 * touches nothing on the PC. */

#include "lighting/Lighting.hpp"
#include "AudioChoices.hpp"
#include "AwayRules.hpp"
#include "Brightness.hpp"
#include "FirstRun.hpp"
#include "FlyoutKeys.hpp"
#include "lighting/SwitchOn.hpp"
#include "Access.hpp"

#include <oleauto.h>
#include <uiautomationclient.h>
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>

#include "HdrProgramsCore.hpp"
#include "Lang.hpp"
#include "Hotkeys.hpp"
#include "MicMute.hpp"
#include "NovaLiteProtocol.hpp"
#include "lighting/BrightnessKeys.hpp"
#include "lighting/GpuCounters.hpp"
#include "lighting/LookAdoption.hpp"
#include "lighting/SceneKeys.hpp"
#include "lighting/ScreenColors.hpp"
#include "lighting/SlowBus.hpp"
#include "lighting/OpenRGBBacklog.hpp"
#include "MemorySensors.h"
#include "Processes.hpp"
#include "SceneTimes.hpp"
#include "ScreenPortMemory.h"
#include "Scrub.hpp"
#include "SdrNotice.hpp"
#include "TrayTip.hpp"
#include "WindowParts.hpp"
#include "lighting/VendorPrograms.hpp"

#include <commctrl.h>
#include <cstdio>
#include <cmath>
#include <limits>
#include <set>
#include <string>

int LimitedStartTests(); // limited-start-tests.cpp
int PipeWatchTests(); // pipe-watch-tests.cpp
int SessionTests();   // session-tests.cpp
int LianLiTests();
int ClosingTests();
int StandIn(const wchar_t* kind); // lianli-tests.cpp
int MusicTests(); // music-tests.cpp
int EngineTests(); // engine-tests.cpp
int ScreenFlashTests(); // screen-flash-tests.cpp
int ScreenPortWatchTests(); // screen-port-tests.cpp
int SceneHotkeysTests(); // scene-hotkeys-tests.cpp
int ReadyScenesTests();  // ready-scenes-tests.cpp
int AvailabilityTests(); // availability-tests.cpp
int DarkWindowTests(); // dark-window-tests.cpp
int MenusTests();        // menus-tests.cpp
int RemoteTests();       // remote-tests.cpp
int MonitorSwitchTests(); // monitor-switch-tests.cpp

static int failures = 0;
int RazerLevelTests();
int RazerDriverTests();

int SmartTests(); // smart-tests.cpp
int UpdateTests(); // update-tests.cpp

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

int KeyColorTests(); // key-colors-tests.cpp
int KeyColorViewTests(); // key-colors-view-tests.cpp

static void LangTests()
{
    Check(lang::Fill(L"%1 of %2 on", { L"3", L"16" }) == L"3 of 16 on", "Fill puts the parts in");
    Check(lang::Fill(L"%2: %1 (%%) %3 %", { L"%2", L"b" }) == L"b: %2 (%) %3 %", "Fill: order, percent signs, a part that looks like a place");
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
    // What tells about a home network: addresses, names and ids of the lights on it
    Expect(c, "asked 192.168.1.20:80, 10.0.0.7 and 172.20.3.4.", "asked <address>:80, <address> and <address>.");
    Expect(c, "from fe80::1c2d:3e4f%12 and fd12:3456::1", "from <address> and <address>");
    Expect(c, "Windows 10.0.22631.4602, version 10.1.2.3, 0.11.1, 172.15.1.1, 8.8.8.8", "Windows 10.0.22631.4602, version 10.1.2.3, 0.11.1, 172.15.1.1, 8.8.8.8");
    Expect(c, "wled-a1b2c3.local found", "<name>.local found");
    Expect(c, "id a0b1c2d3e4f5, bridge 001788fffe0a0b0c", "id <id>, bridge <id>");
    Expect(c, "wled-a0b1c2d3e4f5 and mac:a0b1c2d3e4f5", "wled-<id> and mac:<id>");
    Expect(c, "govee 1F:80:C5:32:32:36:72:4E", "govee <id>");
    Expect(c, "after 123456789012 ms at 12:34:56.789, effaced deadbeef", "after 123456789012 ms at 12:34:56.789, effaced deadbeef");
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

static std::string Narrow(const std::wstring& w)
{
    std::string s;
    for (wchar_t c : w)
        s += c < 0x80 ? char(c) : '?';
    return s;
}

static size_t ProgramIndex(const wchar_t* name)
{
    const auto& table = vendor_programs::Table();
    for (size_t i = 0; i < table.size(); i++)
        if (std::wstring(table[i].name) == name)
            return i;
    return SIZE_MAX;
}

static void VendorTests()
{
    using namespace vendor_programs;
    const auto& table = Table();
    size_t lconnect = ProgramIndex(L"Lian Li L-Connect"), signalrgb = ProgramIndex(L"SignalRGB");
    Check(lconnect != SIZE_MAX && signalrgb != SIZE_MAX, "the table has L-Connect and SignalRGB");
    if (lconnect == SIZE_MAX || signalrgb == SIZE_MAX)
        return;

    // Every name a closable program can put on the elevated command line is plain
    for (const auto& p : table) {
        if (!p.closable)
            continue;
        for (const wchar_t* w : p.windows)
            Check(Plain(w), "a closable program's file name is plain", Narrow(w));
        for (const auto& s : p.services) {
            Check(Plain(s.name), "a closable program's service name is plain", Narrow(s.name));
            Check(!s.image || Plain(s.image), "a closable program's service file is plain", Narrow(s.image ? s.image : L""));
        }
    }
    Check(!Plain(L"a & b") && !Plain(L"a\"b") && !Plain(L"%x%") && !Plain(L"a|b") && !Plain(L"") && !Plain(nullptr),
          "Plain refuses what cmd.exe reads as more than a name");

    // L-Connect's two services, with their processes, and no window: found as services only
    std::vector<Process> procs = { { L"explorer.exe", 10, true },
                                   { L"L-Connect-Service.exe", 20, false },
                                   { L"L-Connect-Service-Watcher.exe", 21, false } };
    std::vector<std::wstring> services = { L"Dhcp", L"LConnectService", L"LConnectServiceWatcher" };
    auto found = Find(procs, services);
    Check(found.size() == 1 && found[0].program == lconnect, "L-Connect's services are found as L-Connect");
    if (found.size() == 1) {
        Check(!found[0].HasWindow(), "L-Connect's services are not a window");
        Check(found[0].found.size() == 2 && found[0].found[0].kind == Kind::Service && found[0].found[1].kind == Kind::Service,
              "both services are found, as services");
        Check(found[0].found.size() == 2 && found[0].found[0].name == L"L-Connect Service Watcher", "the watcher comes first",
              found[0].found.empty() ? "" : Narrow(found[0].found[0].name));
    }

    // Whole names only, without case; a window counts in the user's session only
    found = Find({ { L"my-l-connect-helper.exe", 5, true }, { L"lconnect.exe", 6, true } }, {});
    Check(found.empty(), "a file name that only contains L-Connect's is not L-Connect");
    found = Find({ { L"l-connect 3.EXE", 7, true } }, {});
    Check(found.size() == 1 && found[0].HasWindow() && found[0].found[0].pid == 7 && found[0].found[0].name == L"L-Connect 3.exe",
          "L-Connect's window is found without case, under the table's name");
    found = Find({ { L"L-Connect 3.exe", 8, false } }, {});
    Check(found.empty(), "a window in another session does not count");
    found = Find({ { L"SignalRgb.exe", 9, true } }, { L"lconnectservice" });
    Check(found.size() == 2, "SignalRGB and L-Connect (a service name without case) are both found");
    Check(Find({}, { L"SignalRgbService" }).empty(), "SignalRGB's service alone, its window closed, is no program in the way");
    found = Find({ { L"SignalRgb.exe", 9, true } }, { L"SignalRgbService" });
    Check(found.size() == 1 && found[0].found.size() == 2 && found[0].found[1].kind == Kind::Service, "with its window it is found too");

    // The command line: tools by full path, the watcher stopped before the service it starts again,
    // a process only by its id and while it is still the table's file in its session
    const std::wstring sys = L"C:\\Windows\\system32";
    std::wstring cmd = StopCommand(sys, {}, { { lconnect, 1, 4000 }, { lconnect, 0, 4001 } }, 1);
    std::wstring want = L"/d /c \""
                        L"\"C:\\Windows\\system32\\sc.exe\" stop \"LConnectServiceWatcher\" >nul & "
                        L"\"C:\\Windows\\system32\\timeout.exe\" /t 2 /nobreak >nul & "
                        L"\"C:\\Windows\\system32\\sc.exe\" stop \"LConnectService\" >nul & "
                        L"\"C:\\Windows\\system32\\timeout.exe\" /t 3 /nobreak >nul & "
                        L"\"C:\\Windows\\system32\\taskkill.exe\" /F /PID 4001 /FI \"IMAGENAME eq L-Connect-Service-Watcher.exe\" "
                        L"/FI \"SESSION eq 0\" >nul 2>&1 & "
                        L"\"C:\\Windows\\system32\\taskkill.exe\" /F /PID 4000 /FI \"IMAGENAME eq L-Connect-Service.exe\" "
                        L"/FI \"SESSION eq 0\" >nul 2>&1\"";
    Check(cmd == want, "the services' command line", Narrow(cmd));
    Check(cmd.find(L"/IM") == std::wstring::npos, "nothing is ended by its file name alone", Narrow(cmd));
    // A service without a process: stopped, nothing ended
    cmd = StopCommand(sys, {}, { { lconnect, 1, 0 } }, 1);
    Check(cmd.find(L"taskkill") == std::wstring::npos && cmd.find(L"stop \"LConnectService\"") != std::wstring::npos,
          "a service without a process is only stopped", Narrow(cmd));
    // A window with administrator rights: asked to close, ended 5 s later, before the services
    cmd = StopCommand(sys, { { lconnect, 0, 77 } }, { { lconnect, 1, 4000 } }, 3);
    size_t ask = cmd.find(L"taskkill.exe\" /PID 77 /FI \"IMAGENAME eq L-Connect 3.exe\" /FI \"SESSION eq 3\""),
           end = cmd.find(L"taskkill.exe\" /F /PID 77 /FI \"IMAGENAME eq L-Connect 3.exe\" /FI \"SESSION eq 3\""),
           stop = cmd.find(L"stop \"LConnectService\"");
    Check(ask != std::wstring::npos && end != std::wstring::npos && stop != std::wstring::npos && ask < end && end < stop,
          "a window is asked, then ended, then the services stop", Narrow(cmd));
    Check(cmd.find(L"/t 5 /nobreak") != std::wstring::npos, "the window gets 5 s", Narrow(cmd));
    // Only the table's names: a place outside it, a window without a process, or an odd folder
    // gives nothing at all
    Check(StopCommand(sys, {}, { { table.size(), 0, 1 } }, 1).empty(), "a program outside the table gives no command line");
    Check(StopCommand(sys, {}, { { lconnect, 9, 1 } }, 1).empty(), "a service outside the table gives no command line");
    Check(StopCommand(sys, { { signalrgb, 9, 1 } }, {}, 1).empty(), "a window outside the table gives no command line");
    Check(StopCommand(sys, { { signalrgb, 0, 0 } }, {}, 1).empty(), "a window without a process id gives no command line");
    Check(StopCommand(L"C:\\Win&dows", {}, { { lconnect, 0, 1 } }, 1).empty(), "a folder with '&' gives no command line");
    Check(StopCommand(L"C:\\Windows\"", {}, { { lconnect, 0, 1 } }, 1).empty(), "a folder with a quote gives no command line");
    Check(StopCommand(L"relative", {}, { { lconnect, 0, 1 } }, 1).empty(), "a folder without a drive gives no command line");
    Check(StopCommand(L"C:x", {}, { { lconnect, 0, 1 } }, 1).empty(), "a drive-relative folder gives no command line");
    Check(StopCommand(L"C:/Windows/system32/", {}, { { lconnect, 0, 1 } }, 1).empty(),
          "a folder ending in '/' gives no command line");
    Check(StopCommand(L"C:\\Windows\\system32\\", {}, { { lconnect, 0, 1 } }, 1).empty(),
          "a folder ending in '\\' gives no command line");
    Check(StopCommand(sys, {}, {}, 1).empty(), "nothing to do gives no command line");
    // Nothing is ever disabled or reconfigured
    cmd = StopCommand(sys, { { lconnect, 0, 5 } }, { { lconnect, 0, 6 }, { lconnect, 1, 7 } }, 1);
    Check(cmd.find(L"config") == std::wstring::npos && cmd.find(L"disabled") == std::wstring::npos
              && cmd.find(L"delete") == std::wstring::npos,
          "the command line only stops and ends", Narrow(cmd));

    // "Restart OpenRGB" is there whenever the page's notice points to it: also for a service whose program isn't found
    {
        lighting::Status st;
        st.openrgb_unresponsive = true;
        Check(!st.OpenRgbRowShown(), "a copy of OpenRGB that the user started is theirs to restart");
        st.openrgb_service = true;
        Check(st.OpenRgbRowShown() && !st.openrgb_installed, "OpenRGB's service can be restarted, wherever its program is");
        st.openrgb_unresponsive = false;
        Check(!st.OpenRgbRowShown(), "no Restart OpenRGB while it answers");
    }
    // Restart OpenRGB's service: stopped, the process that holds it (with the ones it started)
    // ended 3 s later if it still runs, then started; never every OpenRGB.exe by its file name
    cmd = RestartCommand(sys, L"OpenRGB");
    want = L"/d /c \""
           L"\"C:\\Windows\\system32\\sc.exe\" stop \"OpenRGB\" & "
           L"\"C:\\Windows\\system32\\timeout.exe\" /t 3 /nobreak >nul & "
           L"\"C:\\Windows\\system32\\taskkill.exe\" /F /T /FI \"SERVICES eq OpenRGB\" >nul 2>&1 & "
           L"\"C:\\Windows\\system32\\timeout.exe\" /t 2 /nobreak >nul & "
           L"\"C:\\Windows\\system32\\sc.exe\" start \"OpenRGB\"\"";
    Check(cmd == want, "the OpenRGB service's restart command line", Narrow(cmd));
    Check(cmd.find(L"/IM") == std::wstring::npos && cmd.find(L"IMAGENAME") == std::wstring::npos,
          "the restart ends nothing by its file name", Narrow(cmd));
    Check(RestartCommand(L"C:\\Win&dows", L"OpenRGB").empty() && RestartCommand(sys, L"Open\"RGB").empty(),
          "an odd folder or name gives no restart command line");

    // A program's own folder: below it, case aside, quoted or not; not beside it or climbing out
    const std::wstring home = L"C:\\Program Files\\Lian-Li\\L-Connect 3";
    Check(InFolder(L"C:\\Program Files\\Lian-Li\\L-Connect 3\\L-Connect 3.exe", home), "a file in its folder is in it");
    Check(InFolder(L"\"c:\\program files\\lian-li\\l-connect 3\\L-Connect-Service.exe\"", home),
          "a quoted path, another case, is in it");
    Check(InFolder(L"\\\\?\\C:\\Program Files\\Lian-Li\\L-Connect 3\\x64\\a.exe", home), "a long-form path below it is in it");
    Check(!InFolder(L"C:\\Users\\me\\Downloads\\L-Connect 3.exe", home), "a file elsewhere is not");
    Check(!InFolder(L"C:\\Program Files\\Lian-Li\\L-Connect 3x\\L-Connect 3.exe", home), "a folder that only starts alike is not");
    Check(!InFolder(L"C:\\Program Files\\Lian-Li\\L-Connect 3\\..\\..\\Temp\\L-Connect 3.exe", home),
          "a path that climbs out is not");
    Check(!InFolder(L"C:\\Program Files\\Lian-Li\\L-Connect 3\\L-Connect 3.exe", L""), "no folder known: nothing is in it");
    Check(!InFolder(home, home), "the folder itself is not a file in it");
}

static void SdrNoticeTests()
{
    using namespace std::chrono_literals;
    using clock = SdrNotice::clock;
    const clock::time_point t0 {};

    using Send = SdrNotice::Send;

    SdrNotice n;
    Check(!n.DueAt() && !n.RestedOwed() && n.Take(t0 + 2s) == Send::none, "nothing written: nothing to tell");

    // One step: a single "rested" notice once the slider has rested 200 ms
    n.Written(t0);
    Check(n.DueAt() == t0 + 200ms && n.RestedOwed(), "one write is due 200 ms later");
    Check(n.Take(t0 + 199ms) == Send::none, "not before the slider has rested");
    Check(n.Take(t0 + 200ms) == Send::rested, "told once it has rested");
    Check(!n.DueAt() && !n.RestedOwed() && n.Take(t0 + 3s) == Send::none, "then nothing more until the next write");

    // A write just after a notice waits until 250 ms after it
    n.Written(t0 + 4s);
    Check(n.Take(t0 + 4s + 200ms) == Send::rested, "a new write is told again");
    n.Written(t0 + 4s + 210ms);
    Check(n.DueAt() == t0 + 4s + 450ms && n.Take(t0 + 4s + 449ms) == Send::none, "not sooner than 250 ms after the last notice");
    Check(n.Take(t0 + 4s + 450ms) == Send::rested && !n.DueAt(), "then rested, and nothing owed");

    // A continuous drag (a write every 16 ms for two seconds): "moving" about every 250 ms, one
    // "rested" after the drag, never two notices within 250 ms
    SdrNotice d;
    int moving = 0, rested = 0;
    clock::time_point last {};
    bool gaps_ok = true, rested_late = true, due_ok = true;
    for (auto t = t0; t <= t0 + 4s; t += 1ms) {
        if ((t - t0) % 16ms == 0ms && t < t0 + 2s)
            d.Written(t);
        auto to = d.Take(t);
        if (to != Send::none) {
            if ((moving || rested) && t - last < 250ms)
                gaps_ok = false;
            last = t;
        }
        if (to == Send::rested) {
            rested++;
            rested_late = rested_late && t >= t0 + 1984ms + 200ms;
        } else if (to == Send::moving) {
            moving++;
        }
        if (d.RestedOwed() != d.DueAt().has_value() || (d.DueAt() && *d.DueAt() <= t))
            due_ok = false; // (something owed has a time, and that time is ahead after each Take)
    }
    Check(gaps_ok && due_ok, "a drag is told at most every 250 ms, and always has its next time ahead");
    Check(moving == 8, "a two-second drag is told \"moving\" about four times a second", std::to_string(moving));
    Check(rested == 1 && rested_late && !d.DueAt(), "and \"rested\" once, after the drag", std::to_string(rested));

    // Writes 210 ms apart: each rests long enough, but 250 ms between two still holds, and the last is "rested"
    SdrNotice s;
    int slow = 0;
    clock::time_point slow_last {};
    bool slow_ok = true;
    Send slow_kind = Send::none;
    for (auto t = t0; t <= t0 + 2500ms; t += 1ms) {
        if ((t - t0) % 210ms == 0ms && t < t0 + 2s)
            s.Written(t);
        if (auto to = s.Take(t); to != Send::none) {
            if (slow && t - slow_last < 250ms)
                slow_ok = false;
            slow_last = t;
            slow_kind = to;
            slow++;
        }
    }
    Check(slow_ok && slow >= 4, "writes about a fifth of a second apart are told at most every 250 ms", std::to_string(slow));
    Check(slow_kind == Send::rested && !s.RestedOwed(), "the last of them is \"rested\", and then nothing is owed");
}

/// Case A1's last test: a phantom screen's hub with a failed unknown device on its port
static void ScreenPortTests()
{
    using screenmemory::LaterOnPort;
    using screenmemory::PortNode;
    const std::wstring root = L"USB\\ROOT_HUB30\\4&1A2B3C4D&0&0";
    const PortNode hub = { L"USB\\VID_1A86&PID_8091\\5&2B3C4D5E&0&3", root, 3, 1000, true };
    const PortNode unknown = { L"USB\\VID_0000&PID_0002\\5&2B3C4D5E&0&3", root, 3, 5000, false };
    std::vector<PortNode> nodes = { hub, unknown };
    Check(!LaterOnPort(hub, nodes), "the screen's port with only a failed unknown device on it is reset");

    std::vector<PortNode> taken = nodes;
    taken.push_back({ L"USB\\VID_046D&PID_C52B\\5&2B3C4D5E&0&3", root, 3, 2000, false });
    const PortNode* later = LaterOnPort(hub, taken);
    Check(later && later->id == taken.back().id, "a device that arrived on that port after the screen's hub keeps it from a reset");

    std::vector<PortNode> before = nodes;
    before.push_back({ L"USB\\VID_046D&PID_C52B\\5&2B3C4D5E&0&3", root, 3, 500, false });
    before.push_back({ L"USB\\VID_046D&PID_C52B\\5&2B3C4D5E&0&4", root, 4, 2000, false });
    before.push_back({ L"USB\\VID_046D&PID_C52B\\6&11111111&0&3", L"USB\\VID_05E3&PID_0610\\5&2B3C4D5E&0&2", 3, 2000, false });
    Check(!LaterOnPort(hub, before), "a device there before the screen's hub, or on another port or hub, does not count");

    std::vector<PortNode> unknown_times = taken;
    unknown_times.back().arrival = 0;
    Check(!LaterOnPort(hub, unknown_times), "a device whose arrival time is not known does not count: reset");
    PortNode hub_unknown = hub;
    hub_unknown.arrival = 0;
    Check(!LaterOnPort(hub_unknown, taken), "the screen's hub's arrival time not known: reset");

    std::vector<PortNode> screen = nodes;
    screen.push_back({ L"USB\\VID_1A86&PID_8091\\7&33333333&0&1", root, 3, 2000, true });
    screen.push_back({ L"USB\\VID_0000&PID_0002\\5&2B3C4D5E&0&3", root, 3, 9000, false });
    Check(!LaterOnPort(hub, screen), "the screen's own hubs and failed unknown devices do not count");
    std::vector<PortNode> receiver = nodes;
    receiver.push_back({ L"USB\\VID_1A86&PID_8091\\7&33333333&0&1", root, 3, 2000, false });
    Check(LaterOnPort(hub, receiver) != nullptr, "a hub with the screen's hub's ids that is not taken for the screen's counts");
}

/// Nova Lite's volume pipe lines (NovaLiteProtocol.hpp)
static void NovaLiteTests()
{
    using namespace nova;
    auto r = ParseState(R"j({"type":"state","version":1,"active":true,"isDefault":true,)j"
                        R"j("endpointId":"{0.0.0.00000000}.{623D5D01-aaaa}","endpointName":"Headphones (4- Arctis \"Nova\")",)j"
                        R"j("percent":54,"muted":false})j");
    Check(r && r->active && r->percent == 54 && !r->muted && r->endpoint == "{0.0.0.00000000}.{623D5D01-aaaa}",
          "a state line is read");
    r = ParseState(R"j( { "type" : "state", "active" : false, "endpointId" : "x\u00e9", "percent" : 100.4, "muted" : true } )j");
    Check(r && !r->active && r->percent == 100 && r->muted && r->endpoint == "x\xc3\xa9", "spaces, escapes and a fraction");
    Check(!ParseState(R"({"type":"hello","percent":3})"), "another type is not a state");
    Check(!ParseState(R"({"type":"state","active":true})"), "a state without its percent is not read");
    Check(!ParseState(R"({"type":"state","percent":5)"), "a cut-off line is not read");
    Check(!ParseState(R"({"type":"state","percent":5,"extra":{"a":1}})"), "a nested object is not read");
    Check(!ParseState(""), "an empty line is not read");
    Check(ParseState(R"({"type":"state","percent":-7})")->percent == 0, "the percent is kept to 0-100");
    Check(SameEndpoint("SWD\\MMDEVAPI\\{0.0.0.00000000}.{623D5D01-AAAA}", "{0.0.0.00000000}.{623d5d01-aaaa}"),
          "an endpoint id matches with its prefix, in either case");
    Check(!SameEndpoint("{0.0.0.00000000}.{623d5d01-aaaa}", "{0.0.0.00000000}.{623d5d01-bbbb}"), "another endpoint does not");
    Check(!SameEndpoint("", ""), "no endpoint matches none");
    Check(SetLine(140) == "{\"type\":\"set\",\"percent\":100}\n", "a set line, kept to 100");

    // The headset's own line
    auto h = ParseHeadset(R"j({"type":"headset","version":1,"station":true,"headsetOn":true,"battery":75,"charging":false,)j"
                          R"j("spare":null,"anc":"transparency","transparency":6,"sidetone":2,"micVolume":7,"micMuted":false})j");
    Check(h && h->station && h->on == true && h->battery == 75 && h->charging == false, "a headset line is read");
    Check(h && !h->spare && h->spare_empty, "a spare battery of null is an empty slot");
    Check(h && h->anc == std::string("transparency") && h->sidetone == 2 && h->mic_volume == 7, "the headset's controls are read");
    auto off = ParseHeadset(R"({"type":"headset","version":1,"station":false})");
    Check(off && !off->station && !off->battery, "no station: nothing else");
    Check(ParseHeadset(R"({"type":"headset","station":true,"sidetone":9,"anc":"loud"})")->sidetone == 3, "sidetone is kept to 0-3");
    Check(!ParseHeadset(R"({"type":"headset","station":true,"anc":"loud"})")->anc, "an unknown noise control is left out");
    Check(!ParseHeadset(R"({"type":"state","percent":5})"), "a state line is not a headset line");
    Check(!ParseState(R"({"type":"headset","station":true})"), "a headset line is not a state");
    Check(SetAncLine("anc") == "{\"type\":\"setAnc\",\"mode\":\"anc\"}\n" && SetAncLine("loud").empty(), "setAnc lines");
    Check(SetSidetoneLine(7) == "{\"type\":\"setSidetone\",\"level\":3}\n", "a setSidetone line, kept to 3");
    // Headset equality drives kHeadset / AudioPanel relayouts on live updates
    Headset h2 = *h;
    Check(h2 == *h, "identical headset snapshots compare equal");
    h2.battery = 74;
    Check(h2 != *h, "battery change differs");
    h2 = *h;
    h2.anc = "anc";
    Check(h2 != *h, "ANC change differs");
    h2 = *h;
    h2.sidetone = 0;
    Check(h2 != *h, "sidetone change differs");
    h2 = *h;
    h2.on = false;
    Check(h2 != *h, "headset power change differs");
}

/// The Screen effect's colors from a picture (lighting/ScreenColors.hpp)
/// The arrow keys always move the volume of a headset with 56 volume steps
static void NovaLiteKeyStepTests()
{
    // (Nova Lite's own rounding between percent and the base station's steps)
    auto percent = [](int raw) { return int(std::nearbyint((1 - raw / 56.0) * 100)); };
    auto raw = [](int p) { return int(std::nearbyint((100 - p) / 100.0 * 56)); };
    bool moves = true;
    for (int step = 0; step <= 56; step++) {
        int at = percent(step);
        for (int delta : { -1, 1 }) {
            int to = std::clamp(at + nova::KeyStep(true, delta), 0, 100);
            moves &= to == at || percent(raw(to)) != at;
        }
    }
    Check(moves, "every arrow key press moves the headset's volume");
    Check(nova::KeyStep(false, 1) == 1 && nova::KeyStep(true, 10) == 10 && nova::KeyStep(true, -1000) == -1000,
          "other devices and larger steps are as they were");
}

static void ScreenColorTests()
{
    using namespace screen_colors;
    // Two columns, two rows: red on the left, blue on the right
    std::vector<Linear> cells = { { 1.f, 0.f, 0.f }, { 0.f, 0.f, 1.f }, { 1.f, 0.f, 0.f }, { 0.f, 0.f, 1.f } };
    Grid g = Summarize(2, 2, cells);
    auto r = [](uint32_t c) { return int((c >> 16) & 0xFF); };
    auto b = [](uint32_t c) { return int(c & 0xFF); };
    Check(g.columns == 2 && g.cells.size() == 2, "a column for each column of the picture");
    Check(r(g.At(0.1f)) > 200 && b(g.At(0.1f)) < 40, "the left is red");
    Check(b(g.At(0.9f)) > 200 && r(g.At(0.9f)) < 40, "the right is blue");
    Check(g.At(-1.f) == g.cells[0] && g.At(2.f) == g.cells[1], "a place off the zone takes its nearest end");
    // Wide pictures keep at most 24 columns
    std::vector<Linear> wide(64, Linear { 0.5f, 0.5f, 0.5f });
    Check(Summarize(64, 1, wide).columns == 24, "at most 24 columns");
    // A dim grey picture beside a vivid patch: the patch counts most in the whole
    std::vector<Linear> mixed = { { 0.05f, 0.05f, 0.05f }, { 0.05f, 0.05f, 0.05f }, { 0.05f, 0.05f, 0.05f }, { 0.f, 0.8f, 0.f } };
    uint32_t all = Summarize(4, 1, mixed).overall;
    Check(int((all >> 8) & 0xFF) > r(all) + 40, "the vivid part counts most in the whole");
    Check(Summarize(1, 1, { Linear { 0.f, 0.f, 0.f } }).overall == 0, "black stays black");

    // HDR scRGB negative / non-finite channels must not poison Weight/Sum/ToSrgb with NaN
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    Check(ToSrgb(nan) == 0 && ToSrgb(inf) == 0 && ToSrgb(-inf) == 0 && ToSrgb(-0.5f) == 0 && ToSrgb(2.f) == 255,
          "ToSrgb clamps negative and non-finite inputs safely");
    Check(Summarize(1, 1, { Linear { -0.5f, -0.2f, -0.1f } }).overall == 0, "all-negative HDR pixel clamps to black");
    Grid wide_gamut = Summarize(1, 1, { Linear { 1.f, -0.4f, 0.f } });
    Check(r(wide_gamut.overall) > 200 && int((wide_gamut.overall >> 8) & 0xFF) == 0,
          "negative wide-gamut channel alongside red does not NaN-poison");
    Grid poisoned = Summarize(2, 2, { Linear { nan, inf, -inf }, Linear { 1.f, 0.f, 0.f },
                                      Linear { -0.3f, -0.2f, -0.1f }, Linear { 1.f, 0.f, 0.f } });
    Check(poisoned.cells[0] == 0 && r(poisoned.cells[1]) > 200 && r(poisoned.overall) > 150,
          "non-finite or negative cells do not poison neighboring columns or overall");

    // A turned display: the picture comes lying on its side. 3 x 2, numbered as the panel has it:
    //   1 2 3        turned a quarter clockwise it is seen as   4 1
    //   4 5 6                                                    5 2
    //                                                            6 3
    using namespace screen_colors;
    auto seen = [](Turn turn, std::vector<int> want, unsigned want_columns) {
        std::vector<Linear> cells;
        for (int i = 1; i <= 6; i++)
            cells.push_back({ float(i), 0.f, 0.f });
        unsigned columns = 3, rows = 2;
        Upright(turn, cells, columns, rows);
        bool ok = columns == want_columns && columns * rows == 6;
        for (size_t i = 0; i < 6; i++)
            ok &= int(cells[i].r) == want[i];
        return ok;
    };
    Check(seen(Turn::None, { 1, 2, 3, 4, 5, 6 }, 3), "an upright display is left as it is");
    Check(seen(Turn::Quarter, { 4, 1, 5, 2, 6, 3 }, 2), "turned a quarter");
    Check(seen(Turn::Half, { 6, 5, 4, 3, 2, 1 }, 3), "upside down");
    Check(seen(Turn::ThreeQuarters, { 3, 6, 2, 5, 1, 4 }, 2), "turned three quarters");

    // The slow way (a laptop's display on its other graphics card), from a picture in memory: red on
    // the left, blue on the right, with a grey bar across the bottom quarter
    HDC mem = CreateCompatibleDC(nullptr);
    BITMAPINFO info {};
    info.bmiHeader = { sizeof(BITMAPINFOHEADER), 1920, -1200, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(mem, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(mem, bitmap);
    auto fill = [&](RECT r, COLORREF c) {
        HBRUSH b = CreateSolidBrush(c);
        FillRect(mem, &r, b);
        DeleteObject(b);
    };
    fill({ 0, 0, 960, 1200 }, RGB(255, 0, 0));
    fill({ 960, 0, 1920, 1200 }, RGB(0, 0, 255));
    fill({ 0, 900, 1920, 1200 }, RGB(90, 90, 90));
    cells.clear();
    unsigned across = 0, down = 0;
    Check(ShrinkFrom(mem, { 0, 0, 1920, 1200 }, 64, cells, across, down) && across == 64 && down == 40 && cells.size() == 64 * 40,
          "a picture taken through GDI, 64 cells across");
    if (cells.size() == 64 * 40) {
        Check(cells[0].r > 0.99f && cells[0].b < 0.01f && cells[63].b > 0.99f && cells[63].r < 0.01f, "its left and right");
        Check(std::abs(cells[39 * 64].r - ToLinear(90)) < 0.01f && cells[29 * 64].r > 0.99f, "its bottom");
        Grid slow = Summarize(across, down, cells);
        Check((slow.At(0.1f) >> 16) > 200 && (slow.At(0.1f) & 0xFF) < 60 && (slow.At(0.9f) & 0xFF) > 200, "and the colors the lights get");
    }
    Check(!ShrinkFrom(mem, { 0, 0, 0, 0 }, 64, cells, across, down), "no display: refused");
    SelectObject(mem, old);
    DeleteObject(bitmap);
    DeleteDC(mem);
}

/// The default audio devices chosen, as they come and go (AudioChoices.hpp)
static void AudioChoiceTests()
{
    using namespace audio::choices;
    std::vector<std::wstring> list;
    Check(Choose(list, L"arctis"), "a new choice changes the list");
    Check(Choose(list, L"razer"), "a second new choice is inserted first");
    Check(!Choose(list, L"arctis"), "choosing an already-ranked device leaves the list unchanged");
    Check(list == std::vector<std::wstring> { L"razer", L"arctis" }, "an existing priority order is preserved");
    Check(!Choose(list, L""), "an empty id is not a choice");
    Check(list.size() == 2, "an empty id leaves the list unchanged");
    Check(RankOf(list, L"razer") == 0 && RankOf(list, L"arctis") == 1 && RankOf(list, L"missing") == list.size(),
          "RankOf reports index or list size when absent");
    Check(Outranks(list, L"razer", L"arctis") && !Outranks(list, L"arctis", L"razer")
              && Outranks(list, L"arctis", L"missing") && !Outranks(list, L"missing", L"arctis"),
          "Outranks compares list order and treats unlisted devices as lowest");
    for (int i = 0; i < 20; ++i)
        Choose(list, L"d" + std::to_wstring(i));
    Check(list.size() == kKept && list.front() == L"d19", "the list keeps the newest few");

    // Chosen in Windows' Sound settings: both there before and after
    Check(WasChosen(true, true), "a move between two devices that stay is a choice");
    // The device in use was unplugged or disabled: Windows fell back
    Check(!WasChosen(false, true), "Windows falling back is not a choice");
    // A device just plugged in took the role: Windows gave it, nobody chose it
    Check(!WasChosen(true, false), "Windows giving the role to a device that arrived is not a choice");
    // Rapid disconnect+reconnect ("flap"): departed before Refresh ran, so not continuous
    bool was_active = true, now_was_active = true, was_departed = true, now_departed = false;
    Check(!WasChosen(was_active && !was_departed, now_was_active && !now_departed),
          "a flapped default that departed before Refresh is not treated as a user switch");
    Check(!WasChosen(true, true && !true), "a flapped target that departed before Refresh is not a choice");

    std::vector<std::wstring> chosen { L"arctis", L"razer" };
    auto only = [](std::vector<std::wstring> on) {
        return [on](const std::wstring& id) { return std::find(on.begin(), on.end(), id) != on.end(); };
    };
    Check(Wanted(chosen, only({ L"steam", L"razer", L"arctis" })) == L"arctis", "the highest-priority choice there wins");
    Check(Wanted(chosen, only({ L"steam", L"razer" })) == L"razer", "then the one ranked after it");
    Check(Wanted(chosen, only({ L"steam" })).empty(), "no choice there: Windows' own stays");

    std::vector<std::wstring> order { L"a", L"b", L"c" };
    Check(Move(order, L"c", -1) && order == std::vector<std::wstring> { L"a", L"c", L"b" }, "moving up swaps with the one before");
    Check(!Move(order, L"a", -1) && order.front() == L"a", "the first can't move up");
    Check(!Move(order, L"b", 1), "the last can't move down");
    Check(!Move(order, L"x", 1), "a device not in the order can't move");
    Check(Forget(order, L"c") && order == std::vector<std::wstring> { L"a", L"b" }, "forgetting takes it out");
    Check(!Forget(order, L"c"), "forgetting it again changes nothing");

    // Which devices their hardware's name tells apart
    struct Named
    {
        std::wstring id, adapter;
    };
    const std::vector<Named> named { { L"speakers", L"Realtek(R) Audio" }, { L"headphones", L"Realtek(R) Audio" }, { L"headset", L"WH-1000XM5" } };
    Check(!AloneOnHardware(named[0], named) && !AloneOnHardware(named[1], named), "speakers and headphones on one sound chip: by their own names");
    Check(AloneOnHardware(named[2], named) && AloneOnHardware(named[0], { named[0], named[2] }), "alone on its hardware: by the hardware's");

    // DecideRestore: manual overrides, arrivals, powered-off headsets, Windows fallbacks, and force
    std::vector<std::wstring> prio { L"beats", L"airpods", L"arctis" };
    auto none = only({});
    // 1. Manual selection of lower-ranked device stays put on unrelated refresh
    Check(DecideRestore({ prio, L"arctis", L"arctis", false, false, only({ L"beats", L"arctis" }), none }).empty(),
          "manual selection of lower-ranked device stays put on unrelated refresh");
    // 2. Higher-priority device arriving overrides lower-ranked default (even with manual override)
    Check(DecideRestore({ prio, L"arctis", L"arctis", false, false, only({ L"beats", L"arctis" }), only({ L"beats" }) })
              == L"beats",
          "higher-priority arrival overrides manual selection");
    // 3. Lower-priority device arriving does not override higher-priority active device
    Check(DecideRestore({ prio, L"beats", L"", false, false, only({ L"beats", L"arctis" }), only({ L"arctis" }) }).empty(),
          "lower-priority arrival does not override higher-priority active device");
    // 4. Powered-off headset (not usable) is skipped even if ranked higher, and hands off when it powers off
    std::vector<std::wstring> arctis_first { L"arctis", L"beats" };
    Check(DecideRestore({ arctis_first, L"arctis", L"", false, false, only({ L"beats" }), none }) == L"beats",
          "powered-off headset is skipped and hands off to next usable device");
    // 5. Manual override on a powered-off headset is respected until another usable device arrives or order changes
    Check(DecideRestore({ arctis_first, L"arctis", L"arctis", false, false, only({ L"beats" }), none }).empty(),
          "manual override on powered-off headset is kept on unrelated refresh");
    // 6. Unrelated Windows switch restores manual_override if usable, else best
    Check(DecideRestore({ prio, L"hdmi", L"airpods", true, false, only({ L"beats", L"airpods", L"hdmi" }), none })
              == L"airpods",
          "Windows switch restores usable manual override");
    Check(DecideRestore({ prio, L"hdmi", L"airpods", true, false, only({ L"beats", L"hdmi" }), none }) == L"beats",
          "Windows switch restores best usable device when manual override is gone");
    // 7. force (startup / reorder / forget) enforces top usable device
    Check(DecideRestore({ prio, L"arctis", L"arctis", false, true, only({ L"beats", L"arctis" }), none }) == L"beats",
          "forced restore enforces highest-priority usable device");
    Check(DecideRestore({ prio, L"beats", L"", false, true, only({ L"beats", L"arctis" }), none }).empty(),
          "forced restore does nothing when already on best usable device");
}

/// The lights go dark while nobody can see them, by two options
static void AwayTests()
{
    using namespace away;
    const Options both {}, lock_only { true, false }, monitors_only { false, true }, neither { false, false };
    Now n;
    for (const Options& o : { both, lock_only, monitors_only, neither })
        Check(!Dark(n, o) && Watch(n, o) == o.monitors_off, "somebody at the PC: lit; the monitors are asked only with their option");
    n.none_on = true;
    Check(Dark(n, both) && Dark(n, monitors_only) && !Dark(n, lock_only) && !Dark(n, neither), "no monitor on (or only a virtual display): the monitors' option");
    Check(Watch(n, monitors_only) && Nobody(n), "and they are asked on, to see one come back");
    n = {};
    n.displays_off = true;
    Check(Dark(n, both) && Dark(n, monitors_only) && !Dark(n, lock_only) && !Watch(n, both), "displays switched off by Windows: the monitors' option too");
    n = {};
    n.locked = true;
    Check(Dark(n, both) && Dark(n, lock_only) && !Dark(n, monitors_only) && !Dark(n, neither), "locked: the lock's option");
    Check(!Watch(n, both) && Watch(n, monitors_only), "lit though locked: the monitors are asked still");
    n = {};
    n.suspending = true;
    Check(Dark(n, lock_only) && Dark(n, monitors_only) && !Dark(n, neither) && !Watch(n, both), "asleep: either option");
    n = {};
    n.ending = true;
    Check(Dark(n, lock_only) && !Dark(n, monitors_only) && !Watch(n, monitors_only), "signing out: the lock's option");
    n = {};
    n.others_turn = true;
    Check(!Watch(n, both) && Nobody(n) && !Dark(n, neither), "another person's turn");
    n = {};
    n.lit = false;
    Check(!Watch(n, both), "Lighting off: the monitors are left alone");
}

/// Devices dragged to another place on the audio page
static void ArrangeTests()
{
    using namespace audio::choices;
    using List = std::vector<std::wstring>;
    // The list from the page's rows: down to the last listed or dragged one, those unplugged kept
    Check(Arranged({ L"a", L"b" }, { L"b", L"a", L"c" }, L"b") == List { L"b", L"a" }, "a row dragged up goes ahead; one never chosen stays out");
    Check(Arranged({ L"a" }, { L"b", L"c", L"a" }, L"a") == List { L"b", L"c", L"a" }, "what is above a listed device is listed too");
    Check(Arranged({ L"a", L"gone", L"b" }, { L"b", L"a" }, L"b") == List { L"b", L"a", L"gone" }, "an unplugged device stays behind the one before it");
    Check(Arranged({ L"gone", L"a", L"b" }, { L"b", L"a" }, L"b") == List { L"gone", L"b", L"a" }, "and first when it was first");
    Check(Arranged({ L"a", L"gone", L"b" }, { L"b", L"a" }, L"a") == List { L"gone", L"b", L"a" }, "the dragged one doesn't take it along");
    List many;
    for (int i = 0; i < 30; i++)
        many.push_back(std::to_wstring(i));
    Check(Arranged({}, many, L"29").size() == kKept, "the list keeps its length");

    // The calls' order follows while it agreed
    Check(SameOrder({ L"a", L"b", L"c" }, { L"a", L"c" }) && !SameOrder({ L"a", L"b" }, { L"b", L"a" }) && SameOrder({}, { L"a" }), "same order, by what is in both");
    Check(InOrderOf({ L"a", L"x", L"b" }, { L"b", L"a", L"c" }) == List { L"b", L"x", L"a" }, "put in another list's order; its own stay put");
    // (a settings file made by hand; this read beyond the end of the list)
    Check(InOrderOf({ L"a", L"b", L"a" }, { L"b", L"a" }) == List { L"b", L"a" } && InOrderOf({ L"a", L"a" }, { L"a" }) == List { L"a" }
              && InOrderOf({ L"a", L"b" }, { L"b", L"b", L"a" }) == List { L"b", L"a" } && Once({ L"a", L"b", L"a" }) == List { L"a", L"b" },
          "a device named twice counts once");

    // The other half of a headset goes along
    auto half = [](const std::wstring& id) { return id.size() == 1 && id != L"m" ? id + L"-mic" : std::wstring(); }; // (m: a monitor, no microphone)
    const List mics { L"a-mic", L"cam", L"b-mic", L"c-mic" };
    Check(HalfMoved({ L"c", L"a", L"b" }, L"c", mics, half) == List { L"c-mic", L"a-mic", L"cam", L"b-mic" }, "dragged to the top: its microphone too");
    Check(HalfMoved({ L"b", L"c", L"a" }, L"a", mics, half) == List { L"cam", L"b-mic", L"c-mic", L"a-mic" }, "dragged to the end: its microphone too");
    Check(HalfMoved({ L"a", L"c", L"b" }, L"c", mics, half) == List { L"a-mic", L"c-mic", L"cam", L"b-mic" }, "in between: behind the microphone of the one above");
    Check(HalfMoved({ L"m", L"c", L"a", L"b" }, L"c", mics, half) == List { L"c-mic", L"a-mic", L"cam", L"b-mic" }, "with none above: before the one below");
    Check(HalfMoved({ L"a", L"m", L"b", L"c" }, L"m", mics, half) == mics, "a device without another half moves alone");

    // Which devices are two halves of one
    struct Part
    {
        std::wstring id, adapter, container;
    };
    const std::vector<Part> outs { { L"o1", L"Headset", L"{1}" }, { L"o2", L"Realtek", L"" }, { L"o3", L"Monitor", L"{3}" } };
    const std::vector<Part> ins { { L"i1", L"Headset Hands-Free", L"{1}" }, { L"i2", L"Realtek", L"" } };
    Check(OtherHalf(outs[0], outs, ins) == L"i1" && OtherHalf(ins[0], ins, outs) == L"o1", "one housing: two halves, whatever they are called");
    Check(OtherHalf(outs[1], outs, ins) == L"i2" && OtherHalf(outs[2], outs, ins).empty(), "inside the PC: by the hardware's name; a monitor has none");
    Check(OtherHalf(outs[1], outs, { ins[1], { L"i3", L"Realtek", L"" } }).empty(), "two microphones on one sound chip: neither");
}

/// Starting again keeps the device picked by hand, though another is ahead of it in the order
static void StartTests()
{
    using namespace audio::choices;
    const std::vector<std::wstring> order { L"headset", L"speakers" };
    auto all = [](const std::wstring&) { return true; };
    const std::wstring speakers = L"speakers", headset = L"headset", none;
    Check(PickAtStart(order, speakers, &speakers, all) == speakers, "the device last picked stays at the start");
    Check(PickAtStart(order, headset, &speakers, all) == speakers, "and it comes back when Windows moved on meanwhile");
    Check(PickAtStart(order, speakers, &none, all).empty(), "nothing was picked by hand: the order decides");
    Check(PickAtStart(order, speakers, nullptr, all) == speakers, "after an update nothing is known: what is in use stays");
    Check(PickAtStart(order, L"hdmi", nullptr, all).empty(), "a device never chosen doesn't");
    Check(PickAtStart(order, headset, &speakers, [](const std::wstring& id) { return id != L"speakers"; }).empty(),
          "nor one that can't be used");
    // What came while Lightswitch wasn't running
    Check(PickAtStart(order, speakers, &speakers, all, [](const std::wstring& id) { return id == L"headset"; }).empty(),
          "a device ahead of the pick has come meanwhile: the order decides");
    Check(PickAtStart(order, headset, &headset, all, [](const std::wstring& id) { return id == L"speakers"; }) == headset,
          "one behind it hasn't any say");
    const std::set<std::wstring> came { L"headset" };
    Check(DecideRestore({ order, headset, speakers, true, false, all, [&](const std::wstring& id) { return came.count(id) != 0; } }).empty(),
          "a device ahead of the pick came and Windows gave it the role at once: it keeps it");
    Check(DecideRestore({ { L"speakers", L"headset" }, headset, speakers, true, false, all, [&](const std::wstring& id) { return came.count(id) != 0; } })
              == speakers,
          "one behind the pick gives it back");
}

/// A headset switched off (Nova Lite says so) counts as back only once it is reported on
static void HeadsetPowerTests()
{
    using namespace audio::choices;
    using Ids = std::set<std::wstring>;
    const std::vector<std::wstring> order { L"headset", L"speakers" };
    auto wanted = [&](const HeadsetPower& p, const Ids& arrived) {
        return DecideRestore({ order, L"speakers", L"", false, false, [&](const std::wstring& id) { return !p.off.count(id); },
                               [&](const std::wstring& id) { return arrived.count(id) != 0; } });
    };

    HeadsetPower p;
    Check(p.Report(true, Power::Off, { L"headset" }).empty() && p.off == Ids { L"headset" }, "switched off: left out");
    Ids arrived = p.Report(false, Power::Unknown);
    Check(arrived.empty() && wanted(p, arrived).empty(), "Nova Lite quits with the headset off: the sound stays on the speakers");
    arrived = p.Report(true, Power::Off, { L"headset" });
    Check(arrived.empty() && p.off.count(L"headset"), "Nova Lite is back and the headset still off");
    arrived = p.Report(true, Power::Unknown);
    Check(arrived.empty() && p.off.count(L"headset") && wanted(p, arrived).empty(),
          "Nova Lite loses the base station for a moment: still off as far as is known");
    arrived = p.Report(true, Power::On);
    Check(arrived == Ids { L"headset" } && p.off.empty() && wanted(p, arrived) == L"headset", "switched on: the sound goes back to it");
    Check(p.Report(true, Power::On).empty(), "on again changes nothing");

    p.Report(true, Power::Off, { L"headset" });
    p.Report(false, Power::Unknown);
    Check(p.off.empty(), "with Nova Lite gone the headset isn't left out for good");
    arrived = p.Report(true, Power::On);
    Check(wanted(p, arrived) == L"headset", "switched on while Nova Lite was away: the sound goes back to it");
}

/// Global shortcut duplicate matching (Hotkeys.hpp)
static void HotkeyTests()
{
    using hotkeys::SameShortcut;
    WORD ctrl_alt_up = MAKEWORD(VK_UP, HOTKEYF_CONTROL | HOTKEYF_ALT);
    WORD ctrl_alt_up_ext = MAKEWORD(VK_UP, HOTKEYF_CONTROL | HOTKEYF_ALT | HOTKEYF_EXT);
    Check(SameShortcut(ctrl_alt_up, ctrl_alt_up_ext), "HOTKEYF_EXT is ignored when matching shortcuts");
    Check(SameShortcut(MAKEWORD(VK_F13, 0), MAKEWORD(VK_F13, HOTKEYF_EXT)), "bare F13 matches with or without HOTKEYF_EXT");
    Check(!SameShortcut(MAKEWORD(VK_UP, HOTKEYF_CONTROL), MAKEWORD(VK_UP, HOTKEYF_ALT)), "different modifiers do not match");
    Check(!SameShortcut(MAKEWORD(VK_UP, HOTKEYF_CONTROL), MAKEWORD(VK_DOWN, HOTKEYF_CONTROL)), "different keys do not match");
    Check(!SameShortcut(0, 0) && !SameShortcut(MAKEWORD(0, HOTKEYF_EXT), 0), "unassigned shortcuts never collide");
}

/// Hardware-adopted group look behavior and migration (LookAdoption.hpp)
/// The mute hotkey says "muted" only when every microphone is, and always has a place to say it
static void MicMuteTests()
{
    using mic_mute::Notice;
    Check(Notice(true, 2, 2) == L"Microphone muted", "every microphone took the mute");
    Check(Notice(false, 2, 2) == L"Microphone on", "every microphone is on again");
    Check(Notice(true, 0, 0) == L"No microphone", "no microphone");
    Check(Notice(true, 1, 0) == L"Couldn't mute the microphone", "the only microphone refused");
    Check(Notice(true, 3, 2) == L"1 microphone is still on", "one of three refused");
    Check(Notice(true, 3, 0) == L"3 microphones are still on", "all of three refused");
    Check(Notice(true, 1, 1, 1) == L"1 microphone is still on", "one whose mute can't be read isn't called muted");
    Check(Notice(true, 0, 0, 1) == L"Couldn't mute the microphone", "the only microphone can't be read");
    Check(Notice(false, 1, 0) == L"Couldn't unmute the microphone", "unmuting refused");

    // Which lights show it: none by themselves until the hotkey is set
    unsigned none = 0, all = 14, damaged = 99;
    using mic_mute::LightChoice;
    Check(LightChoice(nullptr, false, 7, 14) == 0 && LightChoice(nullptr, true, 7, 14) == 7, "the keyboard once the hotkey is set");
    Check(LightChoice(&none, true, 7, 14) == 0 && LightChoice(&all, false, 7, 14) == 14, "what was chosen stays");
    Check(LightChoice(&damaged, false, 7, 14) == 7, "a damaged value reads as the keyboard, as before");

    // The red dot and lights: only when nobody can hear the user
    using mic_mute::ShownMuted;
    const bool muted = true, live = false;
    Check(ShownMuted(&muted, &muted), "both microphones muted shows as muted");
    Check(!ShownMuted(&muted, &live) && !ShownMuted(&live, &muted), "one of the two live doesn't");
    Check(ShownMuted(&muted, nullptr) && !ShownMuted(nullptr, nullptr), "one microphone alone; none at all");

    RECT monitor { 0, 0, 1920, 1080 };
    RECT bottom = TrayTip::ByTheClock({ 0, 0, 1920, 1032 }, monitor);
    Check(bottom.left == 1919 && bottom.top == 1032, "taskbar at the bottom: on its edge, by the clock");
    RECT top = TrayTip::ByTheClock({ 0, 48, 1920, 1080 }, monitor);
    Check(top.bottom == 48 && top.top == 47, "taskbar at the top: on its edge");
}

static void LookAdoptionTests()
{
    using namespace lighting;
    using namespace lighting::adoption;

    Look global;
    global.brightness = 100;
    global.color = 0xFFFFFF;
    global.effect = Effect::Static;
    global.speed = 10;
    global.color2 = 0xFFFFFF;

    // Hardware key change from main creates an adopted group look
    std::optional<Look> group;
    bool adopted = false;
    Check(AdoptGroupLevel(global, group, adopted, 65) == AdoptResult::Adopted && adopted && group
              && group->brightness == 65 && group->color == 0xFFFFFF,
          "hardware key away from main creates adopted group look");

    // Repeated same level is unchanged
    Check(AdoptGroupLevel(global, group, adopted, 65) == AdoptResult::Unchanged && adopted && group
              && group->brightness == 65,
          "repeating adopted level leaves state unchanged");

    // Out-of-range brightness percent is clamped to [0, 100]
    Check(AdoptGroupLevel(global, group, adopted, -15) == AdoptResult::Adopted && adopted && group
              && group->brightness == 0,
          "hardware brightness below 0 clamps to 0");
    Check(AdoptGroupLevel(global, group, adopted, 150) == AdoptResult::ReturnedToMain && !adopted && !group,
          "hardware brightness above 100 clamps to 100 and returns to main");

    // Hardware key returning to main brightness clears override
    Check(AdoptGroupLevel(global, group, adopted, 40) == AdoptResult::Adopted && adopted && group
              && group->brightness == 40,
          "hardware key sets adopted level again");
    Check(AdoptGroupLevel(global, group, adopted, 100) == AdoptResult::ReturnedToMain && !adopted && !group,
          "hardware key returning to main brightness clears group look");

    // Turned to 0 by its keys: dark like any other level, whatever else of the main look changes
    Check(AdoptGroupLevel(global, group, adopted, 0) == AdoptResult::Adopted && adopted && group && group->brightness == 0,
          "keys to 0 are a level");
    Look other_color = global;
    other_color.color = 0x112233;
    Check(SyncAdoptedOnMainLook(global, other_color, group, adopted) && group && group->brightness == 0, "another color keeps it dark");
    Look moved = other_color;
    moved.brightness = 90;
    Check(SyncAdoptedOnMainLook(other_color, moved, group, adopted) && !group, "the main slider brings it back");

    // Keys pressed while the lights are out would save a level counted from 0
    Check(TakesDeviceLevel(false, false, false) && !TakesDeviceLevel(true, false, false) && !TakesDeviceLevel(false, true, false)
              && !TakesDeviceLevel(false, false, true), "keys count only on a device that shows its own look");

    // The lowest levels share a brightness on the device: stepped away and back is back
    Look low = global;
    low.brightness = 10;
    AdoptGroupLevel(low, group, adopted, 25);
    Check(AdoptGroupLevel(low, group, adopted, 11) == AdoptResult::ReturnedToMain && !group, "back at 10%, which reads as 11%");

    // Main color/effect/speed change (brightness unchanged) syncs into adopted look while keeping brightness
    AdoptGroupLevel(global, group, adopted, 40);
    Look main_color = global;
    main_color.color = 0x00D8FF;
    main_color.effect = Effect::Breathing;
    main_color.speed = 70;
    main_color.color2 = 0xFF0000;
    Check(SyncAdoptedOnMainLook(global, main_color, group, adopted) && adopted && group
              && group->brightness == 40 && group->color == 0x00D8FF && group->effect == Effect::Breathing
              && group->speed == 70 && group->color2 == 0xFF0000,
          "main color/effect/speed change syncs to adopted group while keeping its brightness");
    Check(!SyncAdoptedOnMainLook(main_color, main_color, group, adopted),
          "identical main look produces no sync change");

    // Main brightness catching up to adopted brightness clears it
    Look main_catch_up = main_color;
    main_catch_up.brightness = 40;
    Check(SyncAdoptedOnMainLook(main_color, main_catch_up, group, adopted) && !adopted && !group,
          "main brightness matching adopted brightness rejoins group to main");

    // Moving main brightness slider clears adopted group look even when target differs
    AdoptGroupLevel(global, group, adopted, 30);
    Look main_dim = global;
    main_dim.brightness = 80;
    Check(SyncAdoptedOnMainLook(global, main_dim, group, adopted) && !adopted && !group,
          "main brightness change clears adopted group look");

    // User-chosen group look claims ownership even when equal to adopted look, and ignores main sync
    AdoptGroupLevel(global, group, adopted, 55);
    Look same_as_adopted = *group;
    Check(ApplyUserGroupLook(group, adopted, same_as_adopted) && !adopted && group && *group == same_as_adopted,
          "explicit user edit equal to adopted look clears adopted flag");
    Check(!ApplyUserGroupLook(group, adopted, same_as_adopted),
          "repeating identical user look returns false");
    Check(!SyncAdoptedOnMainLook(global, main_dim, group, adopted) && !adopted && group && *group == same_as_adopted,
          "user-chosen group look is not overwritten by main look changes");

    // Hardware key change on user-chosen group look updates brightness while keeping adopted false
    Check(AdoptGroupLevel(global, group, adopted, 25) == AdoptResult::UpdatedOwn && !adopted && group
              && group->brightness == 25,
          "hardware key updates user-chosen group brightness without marking it adopted");
    Check(AdoptGroupLevel(global, group, adopted, 25) == AdoptResult::Unchanged && !adopted,
          "repeating user-chosen group brightness is unchanged");
    // Even matching global brightness keeps user-chosen group look owned
    Check(AdoptGroupLevel(global, group, adopted, 100) == AdoptResult::UpdatedOwn && !adopted && group
              && group->brightness == 100,
          "hardware key matching global on user-chosen group keeps group override");

    // Clearing user look resets both group and adopted
    // A brightness set by hand leaves the colors following the main look
    {
        using lighting::adoption::Over;
        using lighting::adoption::SetLevel;
        std::optional<Look> own;
        bool keys = false;
        Look main;
        main.color = 0xFFFFFF;
        Check(!SetLevel(own, keys, main, 100) && !own, "the brightness it shows already changes nothing");
        Check(SetLevel(own, keys, main, 40) && own && own->level_only && own->brightness == 40, "a brightness of its own");
        Look red = main;
        red.color = 0xFF0000;
        red.effect = lighting::Effect::Breathing;
        red.brightness = 70;
        Check(Over(*own, red).color == 0xFF0000 && Over(*own, red).effect == lighting::Effect::Breathing && Over(*own, red).brightness == 40,
              "the main color and effect show at that brightness");
        Look zone = Over(*own, red);
        zone.brightness = 10;
        Check(Over(zone, Over(*own, main)).color == 0xFFFFFF && Over(zone, Over(*own, main)).brightness == 10, "so do they through a group");
        keys = true;
        own = red;
        Check(SetLevel(own, keys, red, 30) && !keys && own->level_only, "after the device's own keys too");
        own = red;
        Check(SetLevel(own, keys, red, 20) && !own->level_only && own->color == 0xFF0000 && own->brightness == 20, "colors chosen by hand stay chosen");
        Check(Over(*own, main).color == 0xFF0000, "and show whatever the main look is");
    }
    Check(ApplyUserGroupLook(group, adopted, std::nullopt) && !adopted && !group,
          "clearing group look resets optional and adopted flag");

    // DropIfMatchesGlobal drops stale look identical to global and leaves differing look alone
    group = global;
    adopted = false;
    Check(DropIfMatchesGlobal(global, group, adopted) && !group && !adopted,
          "DropIfMatchesGlobal clears stale group look identical to main look");
    Look custom = global;
    custom.color = 0xFF0000;
    group = custom;
    adopted = false;
    Check(!DropIfMatchesGlobal(global, group, adopted) && group && *group == custom && !adopted,
          "DropIfMatchesGlobal keeps user group look that differs from main look");
}

/// A controller on a slow bus: four updates a second, shared fairly by its zones
/// OpenRGB queues every color without a limit: a new look must not wait behind an old effect
static void BacklogTests()
{
    // An effect on six zones, 25 frames a second wanted; the hardware takes 15 ms for each zone
    orgb::Backlog b;
    std::vector<uint64_t> queue; // when each will be done
    uint64_t busy_until = 0, longest = 0;
    int frames = 0;
    for (uint64_t now = 1000; now < 21000; now += 33) {
        while (!queue.empty() && queue.front() <= now) {
            b.Done(7, queue.front());
            queue.erase(queue.begin());
        }
        if (!b.Ready(7, now))
            continue;
        frames++;
        for (int zone = 0; zone < 6; zone++) {
            busy_until = std::max(busy_until, now) + 15;
            queue.push_back(busy_until);
            b.Sent(7, now);
        }
        longest = std::max(longest, busy_until - now);
    }
    Check(longest <= 150, "after 20 s of an effect a new color still shows within a sixth of a second");
    Check(frames >= 180, "and the effect runs as fast as the hardware takes it");
    // A server that confirms nothing, or lost one
    orgb::Backlog silent;
    for (int i = 0; i < 6; i++)
        silent.Sent(1, 1000);
    Check(!silent.Ready(1, 1500) && silent.Ready(2, 1500), "waited for, and only that controller");
    Check(silent.Ready(1, 3000), "not for ever");
    silent.Done(1, 3001);
    silent.Sent(1, 3002);
    Check(silent.Ready(1, 3003), "a late word about one given up on counts for nothing");
}

static void SlowBusTests()
{
    lighting::SlowBus bus;
    const std::string zones[] = { "a", "b", "c" };
    int sent[3] = {};
    std::vector<uint64_t> times;
    for (uint64_t now = 1000; now < 61000; now += 40)
        for (int z = 0; z < 3; z++)
            if (bus.Turn(7, zones[z], now, false)) {
                sent[z]++;
                times.push_back(now);
            }
    Check(sent[0] > 60 && std::abs(sent[0] - sent[1]) <= 1 && std::abs(sent[1] - sent[2]) <= 1,
          "three zones that always change take turns");
    bool paced = true;
    for (size_t i = 1; i < times.size(); i++)
        paced &= times[i] - times[i - 1] >= lighting::SlowBus::gap_ms;
    Check(paced, "never more than four updates a second on that controller");
    Check(bus.Turn(8, "x", 61000, false), "another controller has turns of its own");
    Check(bus.Turn(7, "a", 61000, true) && bus.Turn(7, "b", 61000, true), "the periodic resend goes out at once");

    // One zone waits, then has nothing to send any more, or is gone: it holds nobody up
    lighting::SlowBus one;
    Check(one.Turn(1, "a", 1000, false), "the first update goes at once");
    Check(!one.Turn(1, "b", 1010, false) && !one.Turn(1, "a", 1020, false), "then the pause");
    Check(!one.Turn(1, "a", 1300, false), "b was first in line");
    one.Leave(1, "b");
    Check(one.Turn(1, "a", 1310, false), "b left the line");
    Check(!one.Turn(1, "b", 1320, false) && !one.Turn(1, "a", 1330, false) && one.Turn(1, "a", 2400, false),
          "a zone that stopped asking is passed over");
}

static void HeatTests()
{
    using lighting::adoption::HeatStep;
    const lighting::HeatRange range { 40, 70 };
    Check(HeatStep(-1, 20, range, 30) == 0, "no temperature: the first color");
    Check(HeatStep(40, 0, range, 30) == 0 && HeatStep(70, 0, range, 30) == 30 && HeatStep(95, 3, range, 30) == 30, "the two ends");
    Check(HeatStep(56, 15, range, 30) == 15 && HeatStep(57, 15, range, 30) == 15 && HeatStep(58, 15, range, 30) == 18,
          "a step is kept until two degrees past it");

    // An alert shows only on what is lit
    using lighting::Group;
    using lighting::adoption::AlertShows;
    lighting::Look lit, dark, off;
    lit.effect = dark.effect = lighting::Effect::Static;
    lit.brightness = 1;
    dark.brightness = 0;
    off.effect = lighting::Effect::Off;
    Check(AlertShows(Group::Keyboard, Group::Keyboard, lit) && AlertShows(Group::Count, Group::Mouse, lit), "on its group, or on all");
    Check(!AlertShows(Group::Keyboard, Group::Mouse, lit) && !AlertShows(std::nullopt, Group::Mouse, lit), "on no other");
    Check(!AlertShows(Group::Count, Group::Keyboard, dark) && !AlertShows(Group::Count, Group::Keyboard, off), "never on what is kept dark");
}

static void SceneTests()
{
    // A scene saved whole, and the header split since; and the other way round
    using lighting::scene_keys::Fit;
    using lighting::scene_keys::PartKey;
    using Switches = std::map<std::string, bool>;
    using Looks = std::map<std::string, int>;
    Switches on { { "a|0", true }, { "a|1", false }, { "b|0", true } };
    Looks look { { "a|0", 7 } };
    Fit(std::map<std::string, size_t> { { "a|0", 3 }, { "a|1", 2 } }, on, look);
    Check(on.at(PartKey("a|0", 1)) && on.at(PartKey("a|0", 3)) && look.at(PartKey("a|0", 2)) == 7, "a header split since lights as it did");
    Check(!on.at(PartKey("a|1", 2)) && !on.count(PartKey("b|0", 1)) && on.at("b|0"), "one that was off stays off, others are left alone");

    on = { { "a|0", false }, { PartKey("a|0", 1), false }, { PartKey("a|0", 2), true } };
    look = { { "a|0", 1 }, { PartKey("a|0", 1), 2 }, { PartKey("a|0", 2), 3 } };
    Switches same = on;
    Looks same_look = look;
    Fit(std::map<std::string, size_t> { { "a|0", 3 } }, same, same_look);
    Check(same == on && same_look == look, "still split: as saved");
    Fit(std::map<std::string, size_t> {}, on, look);
    Check(on == Switches { { "a|0", true } } && look == Looks { { "a|0", 3 } }, "whole again: on when a part was, with its look");

    // The rules follow a renamed scene
    using scene_times::Rule;
    std::vector<Rule> rules(3);
    rules[0].scene = L"Night";
    rules[1].scene = L"night";
    rules[1].trigger = scene_times::Trigger::ProgramStarts;
    rules[2].scene = L"Day";
    Check(scene_times::RenameIn(rules, L"Night", L"Evening") && rules[0].scene == L"Evening" && rules[1].scene == L"Evening"
              && rules[2].scene == L"Day",
          "rules by time and on events follow a new name");
    Check(!scene_times::RenameIn(rules, L"Night", L"Evening"), "nothing left to change");
    rules[2].scene.clear();
    Check(!scene_times::RenameIn(rules, L"", L"x"), "a rule without a scene stays without");
}

static void ProcessTests()
{
    using processes::ProgramOf;
    const std::map<DWORD, std::wstring> files { { 1, L"player.exe" }, { 2, L"applicationframehost.exe" }, { 3, L"Media.UI.exe" } };
    Check(ProgramOf(1, {}, files) == L"player.exe", "a window is its own process's");
    Check(ProgramOf(2, { 2, 3 }, files) == L"Media.UI.exe", "a Store app's is the app's, not Windows' frame around it");
    Check(ProgramOf(2, {}, files).empty() && ProgramOf(9, {}, files).empty(), "nothing where it can't be told");
}

/// HDR on while a listed program runs, and off again only where it was switched on here
static void HdrProgramTests()
{
    using hdr_programs::Core;
    using hdrctl::State;
    const std::wstring game = L"game.exe", none;
    {
        Core c;
        Check(c.Look(game, State::Off, true).to == true, "HDR goes on with the program");
        c.Finished(true, false, true);
        Check(!c.Look(game, State::On, true).to && c.Owes(), "nothing more while it runs");
        Check(c.Look(none, State::On, true).to == false, "and off when it has ended");
        c.Finished(true, false, true);
        Check(!c.Owes() && !c.Look(none, State::Off, true).to, "then it is done");
    }
    {
        Core c;
        c.Look(game, State::On, true);
        Check(!c.Look(none, State::On, true).to, "HDR that was on already is left on");
    }
    {
        Core c;
        c.Look(game, State::Off, true);
        c.Finished(true, false, true);
        Check(!c.Look(none, State::Unavailable, true).to && c.Owes(), "the monitor went off first: owed");
        Check(!c.Look(none, State::Unavailable, true).to && c.Owes(), "for as long as it is away");
        {
            Core back = c;
            Check(back.Look(none, State::On, true).to == false, "it is back: off");
            back.Finished(false, true, true);
            Check(back.Look(none, State::On, true).to == false, "refused at once, as a display just back may: once more");
            back.Finished(false, true, true);
            Check(!back.Look(none, State::On, true).to && !back.Owes(), "refused again: that was it");
        }
        {
            // Lightswitch started again, with what it had noted
            Core again;
            again.off_owed = true;
            Check(!again.Look(game, State::On, true).to && again.Owes(), "the program still runs: left on");
            Check(!again.Look(none, State::On, true).to || !again.Owes(), "it ends");
            Core after;
            after.off_owed = true;
            Check(after.Look(none, State::On, true).to == false, "it doesn't run any more: off");
            after.Finished(true, false, true);
            Check(!after.Owes(), "and that is done");
            Core off;
            off.off_owed = true;
            Check(!off.Look(none, State::Off, true).to && !off.Owes(), "off already: nothing, and nothing owed");
        }
        Check(c.Look(none, State::On, true).to == false, "and done when it is back");
    }
    {
        Core c;
        c.Look(game, State::Off, true);
        c.Finished(true, false, true);
        Check(!c.Look(game, State::Unavailable, true).to && !c.Look(game, State::On, true).to, "away and back while it runs: nothing");
        Check(!c.Look(game, State::Off, true).to, "HDR switched off by hand then is not switched on again");
        Check(!c.Look(none, State::Unavailable, true).to && !c.Look(none, State::Off, true).to && !c.Owes(),
              "nor off, and nothing stays owed");
    }
    {
        Core c;
        Check(!c.Look(game, State::Unavailable, true).to, "started without an HDR display");
        Check(c.Look(game, State::Off, true).to == true, "HDR goes on once it is there");
    }
    {
        Core c;
        c.Look(game, State::Off, true);
        c.Finished(true, true, true); // one display took it, another refused
        Check(c.Look(none, State::On, true).to == false, "the one that took it is switched back");
        c.Finished(true, true, true);
        Check(c.Owes(), "one refused to go back: owed");
        Check(c.Look(none, State::On, true).to == false, "tried once more");
        c.Finished(false, true, true);
        Check(!c.Owes(), "and then given up");
    }
    {
        Core c;
        c.Look(game, State::Off, true);
        c.Finished(false, true, true);
        Check(!c.Owes() && !c.Look(none, State::On, true).to, "refused at the start: nothing to undo");
    }
    {
        Core c; // the program starts again after a restart in the middle of a game
        c.off_owed = true;
        Check(!c.Look(none, State::On, false).to && c.Owes(), "not while the PC is locked");
        Check(c.Look(none, State::On, true).to == false, "HDR left on by an earlier run goes off");
    }
    struct Step { bool sent, taken; };
    auto judge = [](std::vector<Step> s) { return hdr_programs::Judge(s); };
    Check(judge({ { true, true }, { true, false } }).moved && !judge({ { true, true }, { true, false } }).Failed(),
          "one of two switched is not a failure");
    Check(judge({ { false, false }, { true, false } }).Failed(), "one there already and one refused is");
    Check(!judge({ { false, false } }).Failed(), "everything there already isn't");
}

/// Scenes that wait for a device: what counts as connecting
static void ArrivalTests()
{
    using Set = std::set<std::wstring>;
    using List = std::vector<std::wstring>;
    audio::choices::Arrivals a;
    audio::choices::HeadsetPower power;
    using audio::choices::Power;
    auto look = [&](const Set& active) {
        return a.Look(active, [&](const std::wstring& id) { return power.off.count(id) != 0; },
                      [&](const std::wstring& id) { return power.was_off.count(id) != 0; });
    };
    Check(look({ L"speakers", L"headset" }).empty(), "the first look only learns what is there");
    Check(look({ L"speakers", L"headset", L"usb" }) == List { L"usb" }, "a device plugged in");
    power.Report(true, Power::Off, { L"headset" });
    Check(look({ L"speakers", L"headset" }).empty(), "the headset switched off");
    power.Report(true, Power::On);
    Check(look({ L"speakers", L"headset" }) == List { L"headset" }, "switched on: it has connected");
    power.Report(true, Power::Off, { L"headset" });
    look({ L"speakers", L"headset" });
    power.Report(false, Power::Unknown);
    Check(look({ L"speakers", L"headset" }).empty(), "Nova Lite closed while it is off: nothing has connected");
    power.Report(true, Power::Off, { L"headset" });
    look({ L"speakers", L"headset" });
    power.Report(true, Power::On);
    Check(look({ L"speakers", L"headset" }) == List { L"headset" }, "Nova Lite is back, and it is switched on");
    power.Report(true, Power::Off, { L"headset" });
    look({ L"speakers", L"headset" });
    power.Report(false, Power::Unknown);
    look({ L"speakers" });
    Check(look({ L"speakers", L"headset" }) == List { L"headset" }, "without Nova Lite, its station plugged in again counts");
}

/// The guide of the first start: short, and naming what a new user has to find
static void GuideTests()
{
    const std::wstring text = first_run::GuideText();
    for (const wchar_t* word : { L"^", L"Display", L"Lighting", L"Audio", L"HDR", L"Right-click", L"Middle-click", L"scenes", L"hotkeys" })
        Check(text.find(word) != std::wstring::npos, "the guide names what there is to find");
    Check(text.size() < 900, "the guide stays short");
    const std::wstring ordinary = first_run::GuideText(false);
    Check(ordinary.find(L"HDR") == std::wstring::npos && ordinary.find(L"mouse wheel") != std::wstring::npos, "nothing of HDR on a PC without it");
}

/// What screen readers are told of the flyout's controls
static void AccessTests()
{
    using reader::ColorName;
    Check(ColorName(0xFF0000) == L"red" && ColorName(0x0050FF) == L"blue" && ColorName(0x00E640) == L"green", "plain colors");
    Check(ColorName(0xFFFFFF) == L"white" && ColorName(0x000000) == L"black" && ColorName(0x808080) == L"grey", "no hue");
    Check(ColorName(0xFF6A00) == L"orange" && ColorName(0xFFD000) == L"yellow" && ColorName(0x8A2BE2) == L"purple"
              && ColorName(0xFF2D95) == L"pink" && ColorName(0x00D8FF) == L"cyan",
          "the other swatches");
    Check(ColorName(0x8CB0FF) == L"light blue" && ColorName(0x00174D) == L"dark blue", "light and dark ones");
    std::vector<reader::Item> items(3);
    items[0].id = items[1].id = items[2].id = L"a";
    reader::MakeUnique(items);
    Check(items[0].id != items[1].id && items[1].id != items[2].id && items[0].id != items[2].id, "every control has an id of its own");
    Check(reader::Find(items, items[2].id) == &items[2] && !reader::Find(items, L"gone"), "found by it");
}

namespace {

/// A made-up window for AccessProviderTests: a line of text, a switch, a slider, two choices
struct FakeReaderHost : reader::Host
{
    std::vector<reader::Item> items;
    std::wstring focus, pressed;
    int set = -1;
    std::vector<reader::Item> AccessItems() const override { return items; }
    std::wstring AccessFocus() const override { return focus; }
    void AccessPress(const std::wstring& id) override
    {
        pressed = id;
        for (auto& i : items)
            if (i.id == id)
                i.on = !i.on;
    }
    void AccessSet(const std::wstring& id, int number) override
    {
        for (auto& i : items)
            if (i.id == id)
                set = i.number = number;
    }
    void AccessSetFocus(const std::wstring& id) override { focus = id; }
    float AccessScale() const override { return 1.5f; }
};

std::wstring PropertyText(IRawElementProviderSimple* e, PROPERTYID which)
{
    VARIANT v;
    VariantInit(&v);
    e->GetPropertyValue(which, &v);
    std::wstring s = v.vt == VT_BSTR && v.bstrVal ? v.bstrVal : v.vt == VT_I4 ? std::to_wstring(v.lVal) : v.vt == VT_BOOL ? (v.boolVal ? L"yes" : L"no") : L"";
    VariantClear(&v);
    return s;
}

} // namespace

/// The provider asked directly, as Windows asks it for a screen reader (no window is shown)
static void AccessProviderTests()
{
    using reader::Role;
    static const UINT wm_do = WM_APP + 7;
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    Check(hwnd != nullptr, "a window for messages only");
    FakeReaderHost host;
    auto add = [&](Role role, const wchar_t* id, const wchar_t* name, int stop) {
        reader::Item i;
        i.role = role;
        i.id = id;
        i.name = name;
        i.stop = stop;
        i.rect = D2D1::RectF(0.f, 10.f * float(host.items.size()), 100.f, 10.f * float(host.items.size() + 1));
        host.items.push_back(i);
    };
    add(Role::Text, L"t", L"A line", -1);
    add(Role::Switch, L"s", L"HDR", 0);
    add(Role::Slider, L"b", L"Brightness", 1);
    add(Role::Fold, L"f", L"Fans devices", 2);
    host.items[2].number = 40;
    auto window = std::make_unique<reader::Window>(hwnd, host, L"Lightswitch", wm_do);
    auto pump = [&] {
        MSG m;
        while (PeekMessageW(&m, hwnd, wm_do, wm_do, PM_REMOVE))
            window->Do();
    };
    IRawElementProviderSimple* root = window->Root();
    IRawElementProviderFragment* at = nullptr;
    root->QueryInterface(__uuidof(IRawElementProviderFragment), reinterpret_cast<void**>(&at));
    Check(PropertyText(root, UIA_NamePropertyId) == L"Lightswitch", "the window's name");
    // From the first to the last, by their order
    std::vector<std::wstring> names;
    std::vector<IRawElementProviderSimple*> found;
    IRawElementProviderFragment* next = nullptr;
    at->Navigate(NavigateDirection_FirstChild, &next);
    while (next && names.size() < 10) {
        IRawElementProviderSimple* simple = nullptr;
        next->QueryInterface(__uuidof(IRawElementProviderSimple), reinterpret_cast<void**>(&simple));
        names.push_back(PropertyText(simple, UIA_NamePropertyId));
        found.push_back(simple);
        IRawElementProviderFragment* after = nullptr;
        next->Navigate(NavigateDirection_NextSibling, &after);
        next->Release();
        next = after;
    }
    Check(names == std::vector<std::wstring> { L"A line", L"HDR", L"Brightness", L"Fans devices" }, "every item, in order");
    if (found.size() == 4) {
        Check(PropertyText(found[0], UIA_IsKeyboardFocusablePropertyId) == L"no" && PropertyText(found[1], UIA_IsKeyboardFocusablePropertyId) == L"yes",
              "text is no stop for the keyboard");
        IUnknown* none = nullptr;
        found[0]->GetPatternProvider(UIA_InvokePatternId, &none);
        Check(!none, "text can't be pressed");
        IUnknown* face = nullptr;
        found[1]->GetPatternProvider(UIA_TogglePatternId, &face);
        IToggleProvider* toggle = nullptr;
        if (face)
            face->QueryInterface(__uuidof(IToggleProvider), reinterpret_cast<void**>(&toggle));
        Check(toggle != nullptr, "a switch can be switched");
        if (toggle) {
            ToggleState state = ToggleState_On;
            toggle->get_ToggleState(&state);
            Check(state == ToggleState_Off, "it is off");
            toggle->Toggle();
            Check(host.pressed.empty(), "nothing happens during the call");
            pump();
            toggle->get_ToggleState(&state);
            Check(host.pressed == L"s" && state == ToggleState_On, "and is on after it");
            host.items[1].enabled = false;
            Check(FAILED(toggle->Toggle()), "a greyed switch refuses");
            toggle->Release();
        }
        if (face)
            face->Release();
        found[2]->GetPatternProvider(UIA_RangeValuePatternId, (face = nullptr, &face));
        IRangeValueProvider* range = nullptr;
        if (face)
            face->QueryInterface(__uuidof(IRangeValueProvider), reinterpret_cast<void**>(&range));
        if (range) {
            double value = 0;
            range->get_Value(&value);
            Check(value == 40, "a slider's value");
            range->SetValue(55.4);
            pump();
            Check(host.set == 55, "and setting it");
            host.items[2].value = L"55, 200 nits";
            IUnknown* words = nullptr;
            found[2]->GetPatternProvider(UIA_ValuePatternId, &words);
            IValueProvider* as_text = nullptr;
            if (words)
                words->QueryInterface(__uuidof(IValueProvider), reinterpret_cast<void**>(&as_text));
            Check(as_text && SUCCEEDED(as_text->SetValue(L"70")) && FAILED(as_text->SetValue(L"much")), "a slider with words takes a number as text");
            pump();
            Check(host.set == 70, "that one");
            if (as_text)
                as_text->Release();
            if (words)
                words->Release();
            range->Release();
        }
        Check(range != nullptr, "a slider is one");
        if (face)
            face->Release();
        found[3]->GetPatternProvider(UIA_ExpandCollapsePatternId, (face = nullptr, &face));
        IExpandCollapseProvider* fold = nullptr;
        if (face)
            face->QueryInterface(__uuidof(IExpandCollapseProvider), reinterpret_cast<void**>(&fold));
        if (fold) {
            fold->Expand();
            pump();
            Check(host.items[3].on, "a group opens");
            fold->Expand();
            pump();
            Check(host.items[3].on, "opening an open one doesn't close it");
            fold->Release();
        }
        if (face)
            face->Release();
        // An item that is gone, and then the whole window
        host.items.erase(host.items.begin() + 2);
        VARIANT v;
        VariantInit(&v);
        Check(FAILED(found[2]->GetPropertyValue(UIA_NamePropertyId, &v)), "an item that is gone says so");
        // (a message any other program posts, with nothing asked for, does nothing)
        host.pressed.clear();
        window->Do();
        Check(host.pressed.empty(), "a stray message");
        window.reset();
        Check(FAILED(found[1]->GetPropertyValue(UIA_NamePropertyId, &v)), "so does every item once the window is gone");
    }
    for (auto* f : found)
        Check(f->Release() == 0, "nothing held on to");
    at->Release();
    Check(root->Release() == 0, "nor the window's provider");
    DestroyWindow(hwnd);
}

/// What the microphone mute hotkey holds muted, on made-up microphones
static void MicHeldTests()
{
    using namespace mic_mute;
    using Set = std::set<std::wstring>;
    struct Room
    {
        Held held;
        std::map<std::wstring, Mic> mics;
        Set refuses, ignores; ///< the call fails; it is taken, and the microphone stays as it was
        Set left;
        size_t given_up = 0;
        std::vector<Mic> List() const
        {
            std::vector<Mic> list;
            for (const auto& [id, m] : mics) {
                list.push_back(m);
                list.back().muted &= m.readable;
            }
            return list;
        }
        void Add(const wchar_t* id, bool muted = false, bool is_default = false) { mics[id] = { id, muted, is_default }; }
        bool On(const wchar_t* id) const { return !mics.at(id).muted; }
        void Set1(const std::wstring& id, bool mute)
        {
            Mic& m = mics.at(id);
            if (m.readable && !refuses.count(id) && !ignores.count(id))
                m.muted = mute;
        }
        /// As Controller::MicsFollow
        void Look(bool waited = false)
        {
            auto answer = held.Look(List(), waited, std::exchange(left, {}));
            given_up += answer.given_up;
            for (const auto& id : answer.mute)
                Set1(id, true);
            for (const auto& id : answer.mute)
                held.Tried(id, mics.at(id).readable && mics.at(id).muted);
        }
        /// As Controller::ToggleMicMute
        void Press()
        {
            std::vector<std::wstring> ids;
            for (const auto& [id, m] : mics)
                if (m.readable)
                    ids.push_back(id);
            auto before = List();
            const bool mute = held.Mutes(before);
            if (!mute)
                ids = held.ToUnmute(before);
            Set took;
            for (const auto& id : ids) {
                Set1(id, mute);
                if (mics.at(id).muted == mute)
                    took.insert(id);
            }
            held.Pressed(mute, before, took);
            Look();
        }
        /// Lightswitch starts again: only what it muted is kept
        void Restart()
        {
            Set own = held.own;
            held = {};
            held.own = own;
            Look();
        }
    };
    auto room = [] {
        Room r;
        r.Add(L"desk", false, true);
        r.Add(L"line");
        r.Look();
        return r;
    };
    {
        Room r = room();
        r.Add(L"cam", true);
        r.Look();
        r.Press();
        Check(!r.On(L"desk") && !r.On(L"line"), "all muted");
        r.Add(L"headset");
        r.Look();
        Check(!r.On(L"headset"), "a headset that connects is muted too");
        r.Press();
        Check(r.On(L"desk") && r.On(L"line") && r.On(L"headset") && !r.On(L"cam"), "on again, but not the camera muted by hand");
        r.Add(L"usb");
        r.Look();
        Check(r.On(L"usb"), "what connects then stays on");
    }
    {
        Room r = room();
        r.Press();
        r.mics[L"desk"].muted = false; // (in Windows)
        r.Look();
        Check(!r.held.active, "one switched on elsewhere: it holds no more");
        r.Press();
        Check(!r.On(L"desk") && !r.On(L"line"), "muted again");
        r.Press();
        Check(r.On(L"desk") && r.On(L"line"), "and both come on: the hotkey never forgets what it muted");
    }
    {
        Room r = room();
        r.Add(L"headset");
        r.Look();
        r.Press();
        r.mics.erase(L"headset");
        r.Look();
        r.Press();
        r.Add(L"headset", true);
        r.Look();
        r.Press();
        r.Press();
        Check(r.On(L"headset"), "one that was away at the unmute comes on at the next");
    }
    {
        Room r = room();
        r.Add(L"cam", true);
        r.Look();
        r.Press();
        r.refuses = { L"desk", L"line", L"cam" };
        r.Press();
        r.refuses.clear();
        Check(r.held.active && !r.On(L"desk"), "Windows refused the unmute: it still holds");
        r.Add(L"headset");
        r.Look();
        Check(!r.On(L"headset"), "for a headset too");
        r.Press();
        Check(r.On(L"desk") && !r.On(L"cam"), "the next press leaves the camera muted");
    }
    {
        Room r = room();
        r.Press();
        r.Add(L"headset");
        r.refuses = { L"headset" };
        r.Look();
        r.Look();
        Check(r.On(L"headset") && r.held.active, "one that refuses at first");
        r.Add(L"usb");
        r.refuses.clear();
        r.Look();
        Check(!r.On(L"headset") && !r.On(L"usb") && !r.given_up, "is tried again, and the next one is muted");
        r.Add(L"stubborn");
        r.refuses = { L"stubborn" };
        for (int i = 0; i < 50; i++)
            r.Look();
        Check(!r.given_up && r.held.pending.size() == 1, "other changes meanwhile use up none of its time");
        for (int i = 0; i < 20; i++)
            r.Look(true);
        Check(r.given_up == 1 && r.held.pending.empty() && r.held.active, "one that never takes it is said once, and the rest stay muted");
    }
    {
        Room r;
        r.Add(L"cam", true, true);
        r.Add(L"desk");
        r.Look();
        r.Press();
        r.mics[L"cam"].muted = false;
        r.Look();
        r.Add(L"headset");
        r.Look();
        Check(r.On(L"headset"), "one muted by hand switched on ends it as well: somebody speaks");
    }
    {
        Room r = room();
        r.Press();
        r.Add(L"headset");
        r.mics[L"headset"].readable = false;
        r.Look();
        Check(!r.held.pending.empty(), "one that can't be read yet is waited for");
        r.mics[L"headset"].readable = true;
        r.Look();
        Check(!r.On(L"headset"), "and muted once it can");
    }
    {
        Room r = room();
        r.Press();
        r.Add(L"headset");
        r.ignores = { L"headset" };
        r.Look();
        Check(r.held.pending.size() == 1 && !r.held.own.count(L"headset"), "one that takes the call and stays on isn't taken for muted");
        r.Look();
        Check(r.held.active, "nor for one switched on by hand");
        r.mics[L"headset"].muted = true; // (late)
        r.ignores.clear();
        r.Look();
        r.Press();
        Check(r.On(L"headset"), "muted a moment later, it is the hotkey's all the same");
    }
    {
        Room r = room();
        r.Press();
        r.mics[L"desk"].muted = false;
        r.left = { L"desk" };
        r.Look();
        Check(r.held.active && !r.On(L"desk"), "gone and back between two looks: connected anew, so muted");
    }
    {
        Room r = room();
        r.Add(L"headset");
        r.Look();
        r.Press();
        r.mics.erase(L"headset");
        r.Look();
        r.Press();
        r.Add(L"headset");
        r.Look();
        r.mics[L"headset"].muted = true; // (by hand)
        r.Look();
        r.Press();
        r.Press();
        Check(!r.On(L"headset") && r.On(L"desk"), "back switched on, then muted by hand: left muted");
    }
    {
        Room r;
        r.Add(L"desk", false, true);
        r.Add(L"cam", true);
        r.Look();
        r.Press();
        r.mics[L"desk"].readable = false;
        r.Press();
        Check(!r.On(L"cam"), "its own can't be read: one muted by hand isn't switched on instead");
        Check(Notice(false, 0, 0, 1) == L"Couldn't unmute the microphone", "and that is said");
    }
    {
        Room r = room();
        r.refuses = { L"line" };
        r.Press();
        Check(!r.On(L"desk") && r.On(L"line") && r.held.pending.size() == 1, "one that refuses the hotkey itself");
        r.refuses.clear();
        r.Look(true);
        Check(!r.On(L"line"), "is tried again too");
        r.Press();
        Check(r.On(L"line"), "and comes on with the others");
    }
    {
        Room r = room();
        r.Press();
        r.Restart();
        r.mics[L"desk"].muted = false;
        r.Look();
        r.Press();
        r.Press();
        Check(r.On(L"desk") && r.On(L"line"), "started again meanwhile: it still knows what it muted");
    }
    for (bool at_press : { false, true }) {
        Room r = room();
        auto cam = [&] {
            r.Add(L"cam", true); // (by hand)
            r.mics[L"cam"].readable = false;
            r.Look();
        };
        if (at_press)
            cam();
        r.Press();
        if (!at_press)
            cam();
        r.mics[L"cam"].readable = true;
        r.Look(true);
        r.Press();
        Check(!r.On(L"cam") && r.On(L"desk"), "muted by hand, and readable only a moment later: not the hotkey's");
    }
    {
        Room r = room();
        r.Add(L"virtual");
        r.ignores = { L"virtual" };
        r.Look();
        r.Press();
        for (int i = 0; i < 10; i++)
            r.Look(true);
        Check(r.given_up == 1 && !r.On(L"desk"), "one that can't be muted");
        r.Press();
        Check(r.On(L"desk") && r.On(L"line") && !r.held.active, "doesn't keep the others from coming on again");
        r.Press();
        Check(!r.On(L"desk"), "nor from being muted");
    }
    /* Any order of events. While it holds: every microphone that is on is being tried, or was given
     * up and said; and only a press, a microphone switched on by hand or a restart ends it. Always:
     * a muted one was muted by hand, or else the hotkey knows it as its own. */
    unsigned seed = 7;
    auto roll = [&seed](unsigned n) { return (seed = seed * 1103515245u + 12345u) / 65536u % n; };
    int bad = 0;
    for (int run = 0; run < 20000 && !bad; run++) {
        Room r = room();
        Set by_hand, told;
        const wchar_t* names[] = { L"desk", L"line", L"cam", L"headset" };
        auto flip = [](Set& set, const wchar_t* id) {
            if (!set.erase(id))
                set.insert(id);
        };
        for (int step = 0; step < 40; step++) {
            const wchar_t* id = names[roll(4)];
            auto at = r.mics.find(id);
            bool there = at != r.mics.end(), held_before = r.held.active, may_end = false;
            size_t given_up = r.given_up;
            Set tried;
            for (const auto& [name, waits] : r.held.pending)
                tried.insert(name);
            switch (roll(10)) {
            case 0:
                if (there) {
                    r.mics.erase(at);
                    r.left.insert(id);
                } else {
                    r.Add(id, roll(2) && (by_hand.count(id) || r.held.own.count(id)), id == names[0]);
                    r.mics[id].readable = roll(4) != 0;
                    if (r.On(id))
                        by_hand.erase(id);
                }
                r.Look();
                break;
            case 1: // gone and back at once, with its mute or without
                if (there) {
                    at->second.muted &= roll(2) != 0;
                    r.left.insert(id);
                    if (r.On(id))
                        by_hand.erase(id);
                }
                r.Look();
                break;
            case 2:
            case 3:
                if (there && at->second.readable) {
                    at->second.muted = !at->second.muted;
                    if (at->second.muted && !tried.count(id))
                        by_hand.insert(id);
                    may_end = !at->second.muted;
                }
                r.Look();
                break;
            case 4: flip(r.refuses, id); break;
            case 5: flip(r.ignores, id); break;
            case 6:
                if (there)
                    at->second.readable = !at->second.readable;
                r.Look();
                break;
            case 7: r.Look(true); break;
            case 8:
                if (roll(4) == 0) {
                    r.Restart();
                    may_end = true;
                }
                break;
            default:
                r.Press();
                may_end = true;
                told.clear();
                break;
            }
            if (r.given_up != given_up)
                for (const auto& name : tried)
                    if (!r.held.pending.count(name))
                        told.insert(name);
            if (held_before && !r.held.active && !may_end)
                bad = 1;
            for (const auto& [name, m] : r.mics) {
                if (!m.readable)
                    continue;
                if (!m.muted)
                    by_hand.erase(name);
                if (r.held.active && !m.muted && !r.held.pending.count(name) && !told.count(name))
                    bad = 2;
                if (m.muted && !r.held.own.count(name) && !by_hand.count(name))
                    bad = 3;
                if (m.muted && r.held.own.count(name) && by_hand.count(name))
                    bad = 4;
            }
            if (bad) {
                printf("order of events: run %d, step %d, problem %d\n", run, step, bad);
                break;
            }
        }
    }
    Check(!bad, "any order of events");
}

/// "Switch on all" on the Lighting page
static void SwitchOnAllTests()
{
    using namespace lighting;
    auto device = [](bool supported, Group group, std::vector<Group> zones) {
        DeviceView d;
        d.supported = supported;
        d.group = group;
        for (Group g : zones) {
            ZoneView z;
            z.group = g;
            d.zones.push_back(z);
        }
        return d;
    };
    AllOn none = WhatSwitchesOn({});
    Check(!none.devices && none.groups.empty(), "no device, nothing to switch on");
    AllOn all = WhatSwitchesOn({ device(true, Group::Motherboard, { Group::Motherboard, Group::FansStrips }), device(true, Group::Memory, { Group::Memory }),
                                 device(false, Group::Monitor, { Group::Monitor }), device(true, Group::Keyboard, {}) });
    Check(all.devices == 3, "a device that can't be driven isn't counted");
    Check(all.groups == std::set<Group> { Group::Motherboard, Group::FansStrips, Group::Memory, Group::Keyboard },
          "the group of every zone, and of a device with no zone yet");
    DeviceView fans = device(true, Group::FansStrips, { Group::FansStrips, Group::Cooling }), strip = device(true, Group::FansStrips, { Group::FansStrips });
    fans.untested = true;
    all = WhatSwitchesOn({ fans, strip });
    Check(all.devices == 1 && all.groups == std::set<Group> { Group::FansStrips }, "an untested device isn't among all");
    Check(SparesUntested(Group::FansStrips, std::vector { strip }, std::vector { fans }) && !SparesUntested(Group::Cooling, std::vector { fans }, std::vector { strip }),
          "a group's switch leaves an untested device, unless it is all there is");
}

/// Keys of the flyout
static void FlyoutKeyTests()
{
    using namespace flyout_keys;
    Check(IsMenuKey(VK_APPS, false) && IsMenuKey(VK_F10, true) && !IsMenuKey(VK_F10, false) && !IsMenuKey(VK_F4, true), "the menu key and Shift+F10");
    Check(NextTab(0, 4, false) == 1 && NextTab(3, 4, false) == 0 && NextTab(0, 4, true) == 3, "Ctrl+Tab, around at the ends");
    Check(NextTab(0, 1, false) == 0 && NextTab(-1, 3, false) == 0 && NextTab(0, 0, false) == -1, "one tab, a tab that is gone, none");
}

/// The hour that comes twice when summer time ends
static void ClockBackTests()
{
    using scene_times::StillAhead;
    auto at = [](WORD y, WORD m, WORD d, WORD h, WORD min) { return SYSTEMTIME { y, m, 0, d, h, min, 0, 0 }; };
    Check(StillAhead(L"2026-10-25 02:30 Sleep", at(2026, 10, 25, 2, 0)), "02:30 came on, and it is 02:00 again");
    Check(!StillAhead(L"2026-10-25 02:30 Sleep", at(2026, 10, 25, 2, 30)), "02:30 for the second time");
    Check(!StillAhead(L"2026-10-25 02:30 Sleep", at(2026, 10, 25, 7, 0)), "later that day");
    Check(StillAhead(L"2027-01-01 00:15 Night", at(2026, 12, 31, 23, 30)), "over the end of a year");
    Check(!StillAhead(L"2026-10-25 22:30 Night", at(2026, 10, 25, 9, 0)), "the clock set back by half a day: rules start over");
    Check(!StillAhead(L"", at(2026, 10, 25, 2, 0)) && !StillAhead(L"nonsense", at(2026, 10, 25, 2, 0)), "nothing applied yet");
}

static void DdcTests()
{
    using namespace brightness;
    bool all = true;
    for (unsigned long most = 1; most <= 255; most++)
        for (int p = 0; p <= 100; p++)
            all &= DdcTaken(p, most, DdcFromPercent(p, most), most);
    Check(all, "a value read back as written counts as taken, whatever the monitor's steps");
    Check(!DdcTaken(80, 100, 20, 100), "another value doesn't");
    Check(!DdcTaken(80, 10, 7, 10), "nor the step beside it");
    Check(DdcTaken(50, 100, 51, 100), "one that rounds does");
    Check(DdcToPercent(5, 0) == 0, "a monitor that says its maximum is 0");

    // A notch or a key press moves every monitor, whatever its steps and however often it is read back
    bool moves = true, ends = true;
    for (unsigned long most = 1; most <= 255; most++)
        for (int delta : { 1, 2, 5, 10 }) {
            unsigned long raw = 0;
            for (int i = 0; i < 300 && raw < most; i++) {
                unsigned long next = DdcFromPercent(StepTo(DdcToPercent(raw, most), delta, unsigned(most)), most);
                // (more steps than percent: a percent is always at least one of them)
                moves &= next > raw;
                raw = next;
            }
            ends &= raw == most;
            for (int i = 0; i < 300 && raw > 0; i++) {
                unsigned long next = DdcFromPercent(StepTo(DdcToPercent(raw, most), -delta, unsigned(most)), most);
                moves &= next < raw;
                raw = next;
            }
            ends &= raw == 0;
        }
    Check(moves, "each notch or key press changes the brightness, on a monitor with any number of steps");
    Check(ends, "... all the way up and down");
    Check(StepTo(50, 5, 100) == 55 && StepTo(50, -1, 100) == 49 && StepTo(98, 5, 100) == 100, "with a hundred steps: by percent");
    Check(StepTo(60, -5, 10) == 50 && StepTo(60, 5, 10) == 70 && StepTo(0, -1, 3) == 0 && StepTo(100, 1, 3) == 100, "with ten: one of them");
    Check(StepTo(50, 1, 0) == 100, "a monitor that says it has none");
}

/// A changed brightness on a device: its keys, or the program that sets it up
static void BrightnessKeyTests()
{
    using namespace brightness_keys;
    bool stable = true;
    for (int p = 1; p <= 100; p++)
        stable &= At(Raw(p), p); // or it would be written again at every check
    for (int raw = 1; raw <= 255; raw++)
        stable &= At(raw, Percent(raw));
    Check(stable, "a level that was set, or taken from the device, counts as reached");
    Check(!At(41, 45), "another doesn't");
    Check(Raw(0) == 0 && Raw(1) == 1 && Raw(100) == 255, "the ends of the scale");
}

static void GpuCounterTests()
{
    using namespace gpu_counters;
    const std::wstring tag = LuidTag(0, 0xC0DE);
    Check(tag == L"luid_0x00000000_0x0000c0de", "a counter's name for an adapter");
    std::vector<std::pair<std::wstring, double>> list { { L"luid_0x00000000_0x0000C0DE_phys_0", 5 },
                                                        { L"pid_4_luid_0x00000000_0x0000c0de_phys_0", 2 },
                                                        { L"luid_0x00000000_0x00001111_phys_0", 100 } };
    Check(SumOf(list, tag) == 7.0, "only that adapter's count, in any case");
    Check(!SumOf(list, LuidTag(1, 0xC0DE)), "none of another's");
    Check(SumOf(list, L"") == 107.0, "all of them without a name");
}

static void WindowSizeTests()
{
    // 1366x768 without the taskbar at 150%, and 1920x1080 at 200%: the window asked for is higher
    for (RECT work : { RECT { 0, 0, 1366, 696 }, RECT { 0, 0, 1920, 984 }, RECT { -1366, 40, 0, 768 } }) {
        RECT r = window_parts::FitInto(work, work.left + 900, work.top + 60, 1000, 1120);
        Check(r.left >= work.left && r.top >= work.top && r.right <= work.right && r.bottom <= work.bottom, "a window fits its display");
    }
    RECT r = window_parts::FitInto({ 0, 0, 2560, 1400 }, 100, 80, 500, 560);
    Check(r.left == 100 && r.top == 80 && r.right == 600 && r.bottom == 640, "one that fits stays where it is asked for");

    // One that grows for longer texts: in place where there is room, else moved left, never wider than the display
    const RECT work = { 0, 0, 1366, 696 };
    r = window_parts::Widened(work, { 100, 80, 900, 600 }, 200);
    Check(r.left == 100 && r.right == 1100 && r.top == 80 && r.bottom == 600, "a window grows in place");
    r = window_parts::Widened(work, { 500, 80, 1300, 600 }, 200);
    Check(r.left == 366 && r.right == 1366, "a window that grows stays on its display");
    r = window_parts::Widened(work, { 500, 80, 1300, 600 }, 900);
    Check(r.left == 0 && r.right == 1366, "a window grows to its display's width at most");
    r = window_parts::Widened(work, { -200, 80, 1300, 600 }, 100);
    Check(r.left == -200 && r.right == 1300, "one that is wider already keeps its place");
    r = window_parts::Widened(work, { 900, 80, 1500, 600 }, 0);
    Check(r.left == 900 && r.right == 1500, "one that doesn't grow isn't moved");
}

int BoardSensorTests(); // board-sensors-tests.cpp
int FanTests(); // fan-tests.cpp
int FanProcessTests(); // fan-process-tests.cpp
int SignInTests(); // signin-tests.cpp
int LanguageTests();
int ShownTextsTests();

/* The tests that wait for something (threads, sockets, processes) run in processes of their own, a
 * few at a time. One that fails is tried again alone, at most twice: on a PC that is busy with other
 * things a moment can take seconds. A test that needed that is named, so that nothing hides. */
struct Suite
{
    const wchar_t* name;
    int (*run)();
};
static const Suite kWaiting[] = {
    { L"razer-driver", RazerDriverTests }, { L"limited-start", LimitedStartTests }, { L"pipe-watch", PipeWatchTests },
    { L"lianli", LianLiTests },            { L"closing", ClosingTests },            { L"fan-process", FanProcessTests },
    { L"music", MusicTests },              { L"smart", SmartTests },                { L"update", UpdateTests },
};

static HANDLE StartSuite(const Suite& s)
{
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring line = L"\"" + std::wstring(exe) + L"\" --only " + s.name;
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    std::fflush(stdout);
    if (!CreateProcessW(exe, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi))
        return nullptr;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

static bool Passed(HANDLE process)
{
    DWORD code = 1;
    WaitForSingleObject(process, INFINITE);
    GetExitCodeProcess(process, &code);
    CloseHandle(process);
    return code == 0;
}

static int WaitingTests()
{
    constexpr size_t kAtOnce = 3;
    std::vector<std::pair<const Suite*, HANDLE>> running;
    std::vector<const Suite*> again;
    auto finish_first = [&] {
        std::vector<HANDLE> all;
        for (const auto& r : running)
            all.push_back(r.second);
        size_t i = WaitForMultipleObjects(DWORD(all.size()), all.data(), FALSE, INFINITE) - WAIT_OBJECT_0;
        if (i >= running.size())
            i = 0;
        if (!Passed(running[i].second))
            again.push_back(running[i].first);
        running.erase(running.begin() + ptrdiff_t(i));
    };
    for (const Suite& s : kWaiting) {
        if (running.size() == kAtOnce)
            finish_first();
        if (HANDLE process = StartSuite(s))
            running.push_back({ &s, process });
        else
            again.push_back(&s);
    }
    while (!running.empty())
        finish_first();
    int failed = 0;
    for (const Suite* s : again) {
        bool passed = false;
        for (int i = 0; i < 2 && !passed; i++) {
            HANDLE process = StartSuite(*s);
            passed = process && Passed(process);
        }
        std::printf(passed ? "%ls: passed when tried again alone\n" : "FAIL: %ls: three times\n", s->name);
        failed += !passed;
    }
    return failed;
}

int main()
{
    std::setvbuf(stdout, nullptr, _IOFBF, 1 << 16); // (whole lines, with several processes writing)
    // A copy of this program started by closing-tests.cpp, in place of a vendor's
    if (const wchar_t* kind = wcsstr(GetCommandLineW(), L" --stand-in "))
        return StandIn(kind + 12);
    if (const wchar_t* only = wcsstr(GetCommandLineW(), L" --only ")) {
        for (const Suite& s : kWaiting)
            if (wcscmp(s.name, only + 8) == 0)
                return s.run();
        std::printf("no tests of that name\n");
        return 1;
    }
    LangTests();
    failures += KeyColorTests();
    failures += KeyColorViewTests();
    failures += LanguageTests();
    failures += ShownTextsTests();
    ScrubTests();
    AudioChoiceTests();
    ArrangeTests();
    AwayTests();
    StartTests();
    HeadsetPowerTests();
    HotkeyTests();
    HdrProgramTests();
    ArrivalTests();
    GuideTests();
    AccessTests();
    AccessProviderTests();
    MicHeldTests();
    SwitchOnAllTests();
    FlyoutKeyTests();
    ClockBackTests();
    DdcTests();
    BrightnessKeyTests();
    failures += RazerLevelTests();
    GpuCounterTests();
    WindowSizeTests();
    MicMuteTests();
    LookAdoptionTests();
    NovaLiteTests();
    NovaLiteKeyStepTests();
    ScreenColorTests();
    SlowBusTests();
    BacklogTests();
    HeatTests();
    SceneTests();
    failures += ReadyScenesTests();
    failures += EngineTests();
    failures += ScreenFlashTests();
    failures += SceneHotkeysTests();
    failures += AvailabilityTests();
    failures += DarkWindowTests();
    failures += MenusTests();
    failures += RemoteTests();
    failures += MonitorSwitchTests();
    ProcessTests();
    SensorTests();
    VendorTests();
    SdrNoticeTests();
    ScreenPortTests();
    failures += ScreenPortWatchTests();
    failures += SessionTests();
    failures += BoardSensorTests();
    failures += FanTests();
    failures += SignInTests();
    if (!wcsstr(GetCommandLineW(), L" --pure")) // (those that only decide and reckon: over in seconds)
        failures += WaitingTests();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "all passed", failures, failures == 1 ? "" : "s");
    return failures;
}
