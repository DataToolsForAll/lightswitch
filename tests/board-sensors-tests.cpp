// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/// The sensor helper's readings against a mainboard in memory (fake-buses.hpp)
#include "../lsw-sensors/cpu-temp.h"
#include "../lsw-sensors/memory-temps.h"
#include "../lsw-sensors/superio.h"
#include "MemorySensors.h"
#include "fake-buses.hpp"

#include <cstdio>

using namespace sensors;
using memsensors::FanStatus;

namespace {

int failures = 0;

void Check(bool ok, const char* what)
{
    if (!ok) {
        std::printf("FAILED  board sensors: %s\n", what);
        failures++;
    }
}

unsigned Swapped(unsigned v) { return (v >> 8 & 0xFF) | (v & 0xFF) << 8; }

void MemoryTests()
{
    fakes::Smbus bus;
    // DDR5 in the second and fourth place: 41.25 and -3.5 degrees
    bus.bytes[0x51] = { { 0x00, 0x51 }, { 0x01, 0x18 }, { 0x31, 0x94 }, { 0x32, 0x02 } };
    bus.bytes[0x53] = { { 0x00, 0x51 }, { 0x01, 0x18 }, { 0x31, 0xC8 }, { 0x32, 0x1F } };
    std::vector<MemoryModule> found;
    {
        Hold hold(bus, 1);
        found = FindModules(bus);
        Check(found.size() == 2 && found[0].address == 0x51 && found[1].address == 0x53 && !found[0].jc42, "DDR5 modules");
        Check(found.size() == 2 && ReadModule(bus, found[0]) == 413 && ReadModule(bus, found[1]) == -35, "their temperatures");
        Check(!bus.asked[0x18] && !bus.asked[0x19] && !bus.asked[0x1B], "no other device is asked beside DDR5");
    }
    // DDR4 with a sensor in place 0, without one in 1, DDR3 with one in 2, and another device at 0x1B
    fakes::Smbus old;
    old.bytes[0x50] = { { 0x00, 0x23 }, { 0x01, 0x11 }, { 0x02, 0x0C }, { 0x0E, 0x80 } };
    old.bytes[0x51] = { { 0x00, 0x23 }, { 0x01, 0x11 }, { 0x02, 0x0C }, { 0x0E, 0x00 } };
    old.bytes[0x52] = { { 0x00, 0x92 }, { 0x01, 0x11 }, { 0x02, 0x0B }, { 0x0E, 0x80 } };
    old.bytes[0x53] = { { 0x00, 0x23 }, { 0x01, 0x11 }, { 0x02, 0x0C }, { 0x0E, 0x80 } };
    auto sensor = [&](unsigned address, unsigned maker, unsigned id, unsigned capabilities, unsigned raw) {
        old.words[address] = { { 0x00, Swapped(capabilities) }, { 0x01, 0 }, { 0x05, Swapped(raw) }, { 0x06, Swapped(maker) }, { 0x07, Swapped(id) } };
    };
    sensor(0x18, 0x104A, 0x2201, 0x00EF, 0xC000 | (43 * 16 + 8)); // 43.5, with alarm bits above it
    sensor(0x19, 0x104A, 0x2201, 0x00EF, 40 * 16);
    sensor(0x1A, 0x104A, 0x2201, 0x00EF, 40 * 16);
    sensor(0x1B, 0x1234, 0x2201, 0x00EF, 40 * 16);
    {
        Hold hold(old, 1);
        found = FindModules(old);
        Check(found.size() == 1 && found[0].address == 0x50 && found[0].jc42 == 0x18, "DDR4: only the known sensor its module announces");
        Check(found.size() == 1 && ReadModule(old, found[0]) == 435, "a DDR4 module's temperature");
        Check(!old.asked[0x19] && !old.asked[0x1A], "a place whose module announces no DDR4 sensor isn't asked");
        old.words[0x18][0x05] = Swapped(0x1FF0);
        Check(ReadModule(old, { 0x50, 0x18 }) == -10, "below zero");
        old.words[0x18][0x00] = Swapped(0x0001);
        Check(FindModules(old).empty(), "a sensor without the capabilities its kind must have isn't one");
        old.words.erase(0x18);
        Check(ReadModule(old, { 0x50, 0x18 }) == memsensors::no_reading, "a sensor that is gone");
    }
    Check(!bus.misuse && !old.misuse, "never without the bus");
}

void SetTach(fakes::Lpc& chip, unsigned low, unsigned high, unsigned count)
{
    chip.regs[low] = count & 0xFF;
    chip.regs[high] = count >> 8;
}

fakes::Lpc IteBoard()
{
    fakes::Lpc chip;
    chip.kind = fakes::Lpc::Kind::Ite;
    chip.id = 0x8696;
    chip.base = 0xA40;
    chip.regs = { { 0x58, 0x90 }, { 0x00, 0x13 }, { 0x0C, 0x74 }, { 0x51, 0x10 }, { 0x0A, 0x40 }, { 0x29, 35 }, { 0x2A, 38 }, { 0x2B, 62 },
                  { 0x2C, 0x80 }, { 0x15, 0x80 }, { 0x16, 0x00 }, { 0x6B, 128 } };
    SetTach(chip, 0x0D, 0x18, 675);    // 1000 RPM
    SetTach(chip, 0x0E, 0x19, 0xFFFF); // stands still
    SetTach(chip, 0x0F, 0x1A, 20);     // nothing there
    SetTach(chip, 0x82, 0x83, 225);    // 3000 RPM
    return chip;
}

void IteTests()
{
    fakes::Lpc chip = IteBoard();
    SuperIo io;
    Readings r;
    {
        Hold hold(chip, 1);
        Check(io.Detect(chip, L"GIGABYTE TECHNOLOGY CO., LTD.", L"X870E AORUS PRO ICE", true) == FanStatus::Ok && io.id == 0x8696 && io.port == 0xA40,
              "an ITE chip");
        Check(io.Read(chip, r), "its reading");
    }
    Check(r.fans == 6 && r.cpu == 0 && r.pump == 4 && r.rpm[0] == 1000 && r.rpm[1] == 0 && r.rpm[2] == memsensors::no_rpm && r.rpm[4] == 3000,
          "its fans");
    Check(r.percent[0] == memsensors::no_percent && r.percent[1] == 50, "a fan the board runs has no percentage, another its own");
    Check(r.temps == 6 && r.cpu_temp == 2 && r.temp[2] == 62 && r.temp[3] == memsensors::no_temp, "its temperatures");
    Check(io.board.known && io.board.case_fans == 0x0E && !io.board.controls_unpaired, "the board's case fans");
    Check(!chip.misuse && chip.device == 0x07 && !chip.config_mode, "nothing written, and the chip left as it was");
    {
        Hold hold(chip, 1);
        Check(io.Detect(chip, L"GIGABYTE TECHNOLOGY CO., LTD.", L"SOMETHING ELSE", true) == FanStatus::Ok && !io.board.known, "a board that isn't in the table");
        Check(io.Read(chip, r) && r.cpu == 0 && r.cpu_temp == memsensors::no_index && !io.board.case_fans, "has its CPU fan only");
        AddCpu(r, 71);
        Check(r.temps == 7 && r.cpu_temp == 6 && r.temp[6] == 71, "and takes the CPU's own sensor");
        AddCpu(r, 90);
        Check(r.temp[6] == 71 && r.temps == 7, "once");
        chip.id = 0x8655;
        Check(io.Detect(chip, L"", L"", true) == FanStatus::UnknownChip && io.id == 0x8655, "an ITE chip that isn't read");
        chip.id = 0x8696;
        chip.regs[0x58] = 0x12;
        Check(io.Detect(chip, L"", L"", true) == FanStatus::NoController, "one whose monitoring part isn't ITE's");
        fakes::Lpc none;
        none.held = true;
        Check(io.Detect(none, L"", L"", true) == FanStatus::NoChip && !io.id && !none.misuse, "no chip at all");
    }
    Check(!chip.misuse, "still nothing written");
}

fakes::Lpc NuvotonBoard(unsigned id)
{
    fakes::Lpc chip;
    chip.kind = fakes::Lpc::Kind::Nct6775;
    chip.id = id;
    chip.regs = { { 0x804F, 0x5C }, { 0x004F, 0xA3 },
                  { 0x4C0, 0x02 }, { 0x4C1, 0xBC }, { 0x4C2, 0x04 }, { 0x4C3, 0xD2 }, { 0x4CE, 0x0B }, { 0x4CF, 0xB8 },
                  { 0x003, 102 }, { 0xB09, 255 },
                  { 0x100, 0x01 }, { 0x073, 33 }, { 0x200, 0x10 }, { 0x075, 57 }, { 0x300, 0x08 }, { 0x077, 61 }, { 0x621, 0x01 }, { 0x027, 33 },
                  { 0x622, 0x02 }, { 0x150, 0xF0 } };
    return chip;
}

void NuvotonTests()
{
    SuperIo io;
    Readings r;
    fakes::Lpc chip = NuvotonBoard(0xD42B);
    {
        Hold hold(chip, 1);
        Check(io.Detect(chip, L"ASUSTEK COMPUTER INC.", L"ROG CROSSHAIR VIII HERO", true) == FanStatus::Ok && io.id == 0xD42B, "a Nuvoton chip");
        Check(io.Read(chip, r), "its reading");
    }
    Check(r.fans == 7 && r.cpu == 1 && r.pump == 6 && r.rpm[0] == 700 && r.rpm[1] == 1234 && r.rpm[6] == 3000 && r.percent[1] == 40 && r.percent[6] == 100,
          "its fans");
    Check(r.cpu_temp == 0 && r.temp[0] == 61, "an AMD CPU's temperature");
    Check(r.temps == 4 && r.temp[1] == 33 && r.temp[2] == 57 && r.temp[3] == memsensors::no_temp, "each other source once");
    Check(!chip.misuse && chip.bank == 0x03 && chip.device == 0x07, "the bank and the device as they were");
    {
        Hold hold(chip, 1);
        Check(io.Detect(chip, L"ASROCK", L"SOME BOARD", false) == FanStatus::Ok && io.Read(chip, r) && r.cpu_temp == 0 && r.temp[0] == 57, "an Intel CPU's");
        Check(r.cpu == 1 && r.pump == memsensors::no_index, "a board that isn't in the table");
        chip.regs[0x200] = 0x03; // the board points that register at another sensor
        Check(io.Read(chip, r) && r.temp[0] == memsensors::no_temp, "a register that follows something else now isn't the CPU's");
        chip.regs[0x300] = 0;
        chip.regs[0x409] = 66;
        Check(io.Detect(chip, L"", L"", true) == FanStatus::Ok && io.Read(chip, r) && r.cpu_temp == 0 && r.temp[0] == 66, "AMD's own, where no input follows it");
        Check(io.Detect(chip, L"", L"", false) == FanStatus::Ok && io.Read(chip, r) && r.cpu_temp == memsensors::no_index, "none is said to be the CPU's without proof");
        // Ports the firmware shuts, in the second slot
        chip = NuvotonBoard(0xD802);
        chip.held = true;
        chip.at = 1;
        chip.lock = 0x30;
        Check(io.Detect(chip, L"", L"", true) == FanStatus::Ok && chip.lock == 0x30 && io.Read(chip, r) && r.rpm[1] == 1234 && chip.lock == 0x30,
              "ports the firmware shuts are shut again");
        // ...and only after a sleep
        chip.lock = 0;
        Check(io.Detect(chip, L"", L"", true) == FanStatus::Ok, "open ports");
        chip.lock = 0x10;
        Check(!io.Read(chip, r) && chip.lock == 0x10, "shut later: no reading");
        Check(io.Detect(chip, L"", L"", true) == FanStatus::Ok && io.Read(chip, r), "until it is looked for again");
        chip.regs[0x4F] = 0;
        Check(io.Detect(chip, L"", L"", true) == FanStatus::NoController, "a chip without Nuvoton's mark");
        chip.regs[0x4F] = 0xA3;
        chip.enabled = false;
        Check(io.Detect(chip, L"", L"", true) == FanStatus::NoController, "monitoring that is off stays off");
        chip.enabled = true;
        chip.id = 0xB472;
        Check(io.Detect(chip, L"", L"", true) == FanStatus::UnknownChip && io.id == 0xB472, "a chip that isn't read");
        // Two boards that share a place in LibreHardwareMonitor's source, but not their fans' order
        chip = NuvotonBoard(0xD806);
        chip.held = true;
        Check(io.Detect(chip, L"ASUSTEK COMPUTER INC.", L"TUF GAMING X870-PRO WIFI7 W NEO", true) == FanStatus::Ok && io.Read(chip, r) && r.cpu == 1 && r.pump == 6,
              "a board whose CPU fan is its second");
        Check(io.Detect(chip, L"ASUSTEK COMPUTER INC.", L"TUF GAMING B850-BTF WIFI W", true) == FanStatus::Ok && io.Read(chip, r) && r.cpu == 0 && r.pump == 1,
              "and one whose CPU fan is its first");
        // Some firmware leaves the low three bits of the ports' base set (Linux's nct6775.c masks them too)
        chip = NuvotonBoard(0xD802);
        chip.held = true;
        chip.base = 0x200;
        chip.base_low_bits = 7;
        Check(io.Detect(chip, L"", L"", true) == FanStatus::Ok && io.port == 0x200 && io.Read(chip, r) && r.rpm[1] == 1234, "a base with its low bits set");
        // NCT6776: counts of 13 bits
        chip = NuvotonBoard(0xC333);
        chip.held = true;
        chip.regs[0x632] = 0x54; // 0x54 << 5 | 0x0C = 2700: 500 RPM
        chip.regs[0x633] = 0x0C;
        chip.regs[0x630] = 0xFF;
        chip.regs[0x631] = 0x1F;
        chip.regs[0x200] = 0x0C;
        Check(io.Detect(chip, L"", L"", false) == FanStatus::Ok && io.Read(chip, r) && r.fans == 5 && r.rpm[1] == 500 && r.rpm[0] == 0 && r.temp[0] == 57, "an NCT6776");
    }
    Check(!chip.misuse && chip.bank == 0x03, "nothing else written");

    fakes::Lpc msi;
    msi.kind = fakes::Lpc::Kind::Nct6683;
    msi.id = 0xD592;
    msi.base = 0xA20;
    msi.regs = { { 0x602, 0x02 }, { 0x603, 0x0F }, { 0x180, 0x80 }, { 0x1A0, 0x46 }, { 0x100, 58 }, { 0x1A1, 0x01 }, { 0x102, 36 }, { 0x1A2, 0x60 }, { 0x104, 99 },
                 { 0x140, 0x03 }, { 0x141, 0xE8 }, { 0x142, 0x0B }, { 0x143, 0xB8 }, { 0x160, 64 }, { 0x161, 255 } };
    {
        Hold hold(msi, 1);
        Check(io.Detect(msi, L"MICRO-STAR INTERNATIONAL CO., LTD.", L"MAG B650 TOMAHAWK WIFI (MS-7D75)", true) == FanStatus::Ok && io.Read(msi, r), "an NCT6687");
        Check(r.fans == 8 && r.cpu == 0 && r.pump == 1 && r.rpm[0] == 1000 && r.rpm[1] == 3000 && r.percent[0] == 25 && r.percent[1] == 100, "its fans");
        Check(r.cpu_temp == 0 && r.temps == 2 && r.temp[0] == 58 && r.temp[1] == 36, "its temperatures, and no voltage among them");
        Check(io.Detect(msi, L"ACME", L"BOARD", true) == FanStatus::NoController, "another maker's unknown board");
        msi.regs[0x180] = 0;
        Check(io.Detect(msi, L"MSI", L"", true) == FanStatus::NoController, "monitoring that is off stays off there too");
    }
    Check(!msi.misuse, "nothing written there");
}

/// What goes into the block passes the check every tray since 0.9 makes
void BlockTests()
{
    fakes::Lpc chip = NuvotonBoard(0xD802);
    chip.held = true;
    SuperIo io;
    Readings r;
    io.Detect(chip, L"", L"", true);
    io.Read(chip, r);
    memsensors::Section s {};
    s.memory.magic = memsensors::magic;
    s.memory.version = memsensors::version;
    s.memory.size = sizeof(memsensors::Block);
    s.memory.fan_layout = memsensors::fan_layout;
    s.memory.fan_size = sizeof(memsensors::FanBlock);
    auto valid = [&](const Readings& x) {
        s.fans = {};
        s.fans.magic = memsensors::fan_magic;
        s.fans.count = x.fans;
        s.fans.cpu = x.cpu;
        s.fans.extras = memsensors::fan_extras;
        s.fans.pump = x.pump;
        memcpy(s.fans.rpm, x.rpm, sizeof(x.rpm));
        memcpy(s.fans.percent, x.percent, sizeof(x.percent));
        s.fans.temps = x.temps;
        s.fans.cpu_temp = x.cpu_temp;
        memcpy(s.fans.temp, x.temp, sizeof(x.temp));
        return memsensors::ValidateFans(s, 0);
    };
    Check(valid(r).valid && valid(r).CpuRpm() == 1234 && valid(r).CpuTemperature() == 61, "a Nuvoton board's block");
    Readings only;
    AddCpu(only, 48);
    Check(valid(only).valid && valid(only).CpuRpm() == -1 && valid(only).CpuTemperature() == 48, "a CPU sensor alone");
    Check(valid(Readings()).valid && valid(Readings()).CpuTemperature() == -1, "nothing at all");
}

void CpuTests()
{
    using namespace cpu_temp;
    Check(FromAmd(500u << 21, 0) == 63 && FromAmd((500u + 392) << 21 | 0x80000, 0) == 63 && FromAmd((500u + 392) << 21 | 0x30000, 0) == 63, "AMD's scales");
    Check(FromAmd(640u << 21, AmdOffset("AMD Ryzen 7 2700X Eight-Core Processor")) == 70, "a CPU that says too much");
    Check(FromAmd(0, 0) == -1 && FromAmd(0xFFFFFFFF, 0) == -1, "no answer");
    Check(FromIntel(100ull << 16, 0x80000000 | 38ull << 16) == 62 && FromIntel(100ull << 16, 38ull << 16) == -1 && FromIntel(0, 0x80000000) == -1, "Intel's");
}

} // namespace

int BoardSensorTests()
{
    MemoryTests();
    IteTests();
    NuvotonTests();
    BlockTests();
    CpuTests();
    return failures;
}
