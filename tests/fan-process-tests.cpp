// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The guard and the reader's lookout (lsw-sensors/fan-process.cpp) in one process, against the simulated
 * chip: what the proof with its real processes (fan-proof.cpp) doesn't see, because its chip is always
 * there at first and it only looks at how the registers end. No other process is started here. */
#include "../lsw-sensors/fan-process.h"
#include "sim-chip.hpp"

#include <cstdio>
#include <thread>
#include <vector>

using namespace fans;

namespace {

int failures = 0;

void Check(bool ok, const char* what)
{
    if (!ok) {
        std::printf("FAILED  fan processes: %s\n", what);
        failures++;
    }
}

struct TestBus : sim::Bus
{
    TestBus(sim::Chip& c, int& w) : sim::Bus(c), writes(w) { }
    bool PortOut(unsigned port, unsigned value) override
    {
        writes += port == sim::base + 6;
        return sim::Bus::PortOut(port, value);
    }
    int& writes; ///< to the chip's registers
};

struct TestHost : Host, NoteStore
{
    sim::Chip chip;
    std::vector<uint8_t> stored;
    std::vector<std::wstring> events;
    std::wstring hand_name = L"Local\\Lightswitch.FanTests." + std::to_wstring(GetCurrentProcessId());
    uint64_t sign = 0;
    int writes = 0, not_there = 0; ///< `not_there`: how often the bus can't be opened yet

    TestHost()
    {
        sim::Reset(chip);
        timing = Timing().Faster(1000);
    }
    std::unique_ptr<sensors::Lpc> OpenBus() override
    {
        if (not_there > 0 && not_there--)
            return nullptr;
        return std::make_unique<TestBus>(chip, writes);
    }
    std::wstring Maker() override { return sim::maker; }
    std::wstring Product() override { return sim::product; }
    NoteStore& Notes() override { return *this; }
    Profile Wanted() override { return Profile::Quieter; }
    HANDLE OpenHand() override { return CreateMutexW(nullptr, FALSE, hand_name.c_str()); }
    std::wstring WorkerProgram() override { return L""; } // (none: it can't be started)
    std::wstring WorkerArguments() override { return L""; }
    void RememberWorker(DWORD, uint64_t) override { }
    bool LastWorker(DWORD&, uint64_t&) override { return false; }
    void SignOfLife(uint64_t tick) override { sign = tick; }
    uint64_t LastSignOfLife() override { return sign; }
    uint32_t CountStart(uint64_t, uint32_t) override { return 1; }
    void Tell(const Shared*, Reason) override { }
    void Event(const std::wstring& text) override { events.push_back(text); }
    void OtherProgramHasThem() override { }
    bool Said(const wchar_t* text) const
    {
        for (const std::wstring& e : events)
            if (e.find(text) != std::wstring::npos)
                return true;
        return false;
    }

    bool Save(const Note& note) override
    {
        stored = note.Store();
        return true;
    }
    bool Load(Note& note) override { return Note::Load(stored.data(), stored.size(), note); }
    void Clear() override { stored.clear(); }
    uint64_t Boot() override { return 5; }

    /// The fans are ours, and whoever set them is gone
    void LeaveOurs()
    {
        TestBus bus(chip, writes);
        sensors::SuperIo io;
        io.Detect(bus, sim::maker, sim::product, true);
        Timing calm;
        Driver driver(bus, io, *this, Profile::Quieter, calm);
        uint64_t now = 1000000;
        for (int i = 0; i < 20; i++) {
            sim::Pass(chip, 2);
            driver.Round(now += 2000);
        }
    }
};

/// Windows starts the service before the way to the chip is open: it is looked for again
void LateChipTests()
{
    GuardEvents events = { CreateEventW(nullptr, TRUE, FALSE, nullptr), CreateEventW(nullptr, TRUE, FALSE, nullptr), CreateEventW(nullptr, TRUE, FALSE, nullptr) };
    {
        TestHost host;
        host.not_there = 3;
        RunGuard(host, events);
        Check(host.Said(L"couldn't be started"), "a chip that answers a little late is found"); // (as far as it gets without a worker's program)
    }
    {
        TestHost host;
        host.not_there = 1000;
        RunGuard(host, events);
        Check(host.Said(L"no chip here") && host.not_there > 900, "one that never does isn't looked for for ever");
    }
    for (HANDLE h : { events.stop, events.sleep, events.at_rest })
        CloseHandle(h);
}

void LookoutTests()
{
    {
        TestHost host;
        host.LeaveOurs();
        Check(!sim::IsOriginal(host.chip), "ours at first");
        host.sign = 1;
        Lookout lookout;
        lookout.Round(host, nullptr, nullptr);
        Note note;
        Check(sim::IsOriginal(host.chip) && host.Load(note) && !note.AnyOurs(), "the reader gives back what nobody looks after");
        const int before = host.writes;
        for (int i = 0; i < 50; i++)
            lookout.Round(host, nullptr, nullptr);
        Check(host.writes == before, "once");
    }
    {
        // The one that holds the right to set the fans hangs with it, for good
        TestHost host;
        host.LeaveOurs();
        host.sign = 1;
        HANDLE hand = host.OpenHand(), held = CreateEventW(nullptr, TRUE, FALSE, nullptr), done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::thread hung([&] {
            WaitForSingleObject(hand, INFINITE);
            SetEvent(held);
            WaitForSingleObject(done, INFINITE);
            ReleaseMutex(hand);
        });
        WaitForSingleObject(held, INFINITE);
        Lookout lookout;
        lookout.Round(host, nullptr, nullptr);
        Check(sim::IsOriginal(host.chip), "given back although another process holds the right to");
        const int before = host.writes;
        for (int i = 0; i < 50; i++) {
            sim::Pass(host.chip, 5);
            lookout.Round(host, nullptr, nullptr);
        }
        Check(host.writes == before, "and the board's fans aren't touched again every few seconds");
        host.chip.reg[sim::control[1]] &= 0x7F; // it wakes for a moment and sets one more
        lookout.Round(host, nullptr, nullptr);
        Check(sim::IsOriginal(host.chip), "unless one is set again");
        SetEvent(done);
        hung.join();
        lookout.Round(host, nullptr, nullptr);
        Note note;
        Check(host.Load(note) && !note.AnyOurs() && sim::IsOriginal(host.chip), "settled once the right is free");
        for (HANDLE h : { hand, held, done })
            CloseHandle(h);
    }
}

} // namespace

int FanProcessTests()
{
    LateChipTests();
    LookoutTests();
    return failures;
}
