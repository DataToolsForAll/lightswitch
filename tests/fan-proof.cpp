// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The proof that the mainboard always gets its fans back: the helper's own worker, guard and reader
 * (lsw-sensors/fan-process.cpp), as real processes, against a simulated chip in memory that outlives
 * them. They are killed thousands of times: before every single access to the chip and the note, at random
 * moments, one alone, both at once, during the repair; hung instead of killed; with the bus held
 * by a program that hangs; with the way to the chip gone for a while; through sleeps; and beside another
 * program that sets the fans. After each, every register must be exactly what the firmware
 * set, and the time that took is measured.
 *
 * It can't touch a real chip: the only bus linked in here is the simulated one (it looks for the real
 * one's names in its own file first, and refuses to run if they are there). It needs no rights, opens no window
 * and writes nothing but its report to the console.
 *
 *   lightswitch-fan-proof [kills] [boards at once] [minutes at most]
 *
 * Everything runs 25 times as fast as in the helper (a round is 80 ms rather than 2 s), except
 * what doesn't scale: starting a process, waking up, and the 30 ms given here to the service manager. */
#include "../lsw-sensors/fan-process.h"
#include "sim-chip.hpp"

#include <atomic>
#include <cstdio>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

using namespace fans;

namespace {

enum Role : uint32_t { role_none, role_worker, role_guard, role_reader };

/// One mainboard and what the helper keeps outside its processes; shared by all of them
struct World
{
    sim::Chip chip;
    // Kept as the registry keeps it: a value is the old one or the new one, never half of each
    struct Slot
    {
        uint32_t size;
        uint8_t data[Note::stored_size];
    } slot[2];
    volatile LONG note;            ///< 0: none, else which slot, plus one
    uint64_t boot;
    volatile LONG64 sign;
    volatile LONG worker_pid;
    volatile LONG64 worker_created;
    volatile LONG profile, other_program, driving, count_starts, starts;
    // The death that is set up: which role dies, before which of its accesses
    volatile LONG doomed, doom_both;
    volatile LONG64 doom_at, accesses;
    volatile LONG struck;
    // When the last fan stopped being, and began to be, the board's (performance counter)
    volatile LONG64 taken_at, back_at;
    volatile LONG ours;
    LARGE_INTEGER passed;          ///< when the chip's clock was last moved
    // The last words, for a report of what went wrong
    volatile LONG said;
    wchar_t words[32][120];
};

int64_t Clock()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
double Ms(int64_t ticks)
{
    static const int64_t f = [] {
        LARGE_INTEGER q;
        QueryPerformanceFrequency(&q);
        return q.QuadPart;
    }();
    return double(ticks) * 1000 / double(f);
}

Timing Fast()
{
    Timing t = Timing().Faster(25);
    t.settle = 60; // (in the helper 10 s; nothing hangs on it but how many kills fit in a minute)
    t.crash_rest = 30;
    t.rest = 200;
    // (a PC with every core busy may hold a healthy process up for longer than a 25th of these)
    t.worker_hangs = t.guard_hangs = 1500;
    t.patience = 400;
    t.guard_crashes = ~0u; // it is killed far more often than would be let pass
    t.crashes = ~0u;
    return t;
}

struct Names
{
    std::wstring base;
    std::wstring operator()(const wchar_t* what) const { return L"Local\\Lightswitch.FanProof." + base + L"." + what; }
};

class Bus : public sim::Bus
{
public:
    Bus(World& w, const Names& names, Role r) : sim::Bus(w.chip), world(w), role(r)
    {
        bus = CreateMutexW(nullptr, FALSE, names(L"bus").c_str());
        state = CreateMutexW(nullptr, FALSE, names(L"chip").c_str());
        doom = OpenEventW(EVENT_MODIFY_STATE, FALSE, names(L"doom").c_str());
    }
    ~Bus() override
    {
        for (HANDLE h : { bus, state, doom })
            if (h)
                CloseHandle(h);
    }
    bool Take(uint32_t ms) override
    {
        const DWORD w = WaitForSingleObject(bus, ms);
        return w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
    }
    void Give() override { ReleaseMutex(bus); }
    /// An access of any kind: the process may be meant to die right before it
    static void Access(World& w, Role role, HANDLE doom)
    {
        if (w.doomed != LONG(role))
            return;
        if (InterlockedIncrement64(&w.accesses) != w.doom_at)
            return;
        InterlockedExchange(&w.struck, 1);
        if (w.doom_both) {
            SetEvent(doom);
            Sleep(INFINITE); // both end here, at the same moment, by the hand of whoever watches
        }
        TerminateProcess(GetCurrentProcess(), 77);
        Sleep(INFINITE);
    }

protected:
    void Before() override { Access(world, role, doom); }
    void Lock() override
    {
        WaitForSingleObject(state, INFINITE);
        const int64_t now = Clock();
        sim::Pass(chip, Ms(now - world.passed.QuadPart) * 25 / 1000);
        world.passed.QuadPart = now;
    }
    void After() override
    {
        const LONG now_ours = !sim::IsOriginal(chip);
        if (now_ours != world.ours) {
            (now_ours ? world.taken_at : world.back_at) = Clock();
            world.ours = now_ours;
        }
    }
    void Unlock() override { ReleaseMutex(state); }

private:
    World& world;
    Role role;
    HANDLE bus, state, doom;
};

class ProofHost : public Host, public NoteStore
{
public:
    ProofHost(World& w, const Names& n, Role r) : world(w), names(n), role(r)
    {
        timing = Fast();
        doom = OpenEventW(EVENT_MODIFY_STATE, FALSE, names(L"doom").c_str());
    }
    std::unique_ptr<sensors::Lpc> OpenBus() override { return world.chip.gone ? nullptr : std::make_unique<Bus>(world, names, role); }
    std::wstring Maker() override { return sim::maker; }
    std::wstring Product() override { return sim::product; }
    NoteStore& Notes() override { return *this; }
    Profile Wanted() override { return world.other_program ? Profile::Board : Profile(world.profile); }
    HANDLE OpenHand() override { return CreateMutexW(nullptr, FALSE, names(L"hand").c_str()); }
    std::wstring WorkerProgram() override
    {
        wchar_t path[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        return path;
    }
    std::wstring WorkerArguments() override { return L"worker " + names.base; }
    void RememberWorker(DWORD pid, uint64_t created) override
    {
        world.worker_created = LONG64(created);
        world.worker_pid = LONG(pid);
    }
    bool LastWorker(DWORD& pid, uint64_t& created) override
    {
        pid = DWORD(world.worker_pid);
        created = uint64_t(world.worker_created);
        return pid != 0;
    }
    void SignOfLife(uint64_t tick) override { world.sign = LONG64(tick); }
    uint64_t LastSignOfLife() override { return uint64_t(world.sign); }
    uint32_t CountStart(uint64_t, uint32_t) override
    {
        InterlockedIncrement(&world.starts);
        return 1;
    }
    void Tell(const Shared* now, Reason) override { world.driving = now && now->state == LONG(Driver::State::Driving); }
    void Event(const std::wstring& text) override
    {
        const LONG n = InterlockedIncrement(&world.said) - 1;
        swprintf(world.words[n % 32], 120, L"%llu %ls: %.90ls", GetTickCount64(), role == role_guard ? L"guard" : L"reader", text.c_str());
    }
    void OtherProgramHasThem() override { world.other_program = 1; }

    // The note
    bool Save(const Note& note) override
    {
        Bus::Access(world, role, doom);
        const std::vector<uint8_t> bytes = note.Store();
        const LONG to = world.note == 1 ? 2 : 1;
        world.slot[to - 1].size = uint32_t(bytes.size());
        memcpy(world.slot[to - 1].data, bytes.data(), bytes.size());
        InterlockedExchange(&world.note, to);
        Bus::Access(world, role, doom);
        return true;
    }
    bool Load(Note& note) override
    {
        const LONG at = world.note;
        return at && Note::Load(world.slot[at - 1].data, world.slot[at - 1].size, note);
    }
    void Clear() override
    {
        Bus::Access(world, role, doom);
        InterlockedExchange(&world.note, 0);
        Bus::Access(world, role, doom);
    }
    uint64_t Boot() override { return world.boot; }

private:
    World& world;
    Names names;
    Role role;
    HANDLE doom;
};

World* OpenWorld(const Names& names, bool create)
{
    HANDLE h = create ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(World), names(L"world").c_str())
                      : OpenFileMappingW(FILE_MAP_WRITE, FALSE, names(L"world").c_str());
    return h ? static_cast<World*>(MapViewOfFile(h, FILE_MAP_WRITE, 0, 0, sizeof(World))) : nullptr;
}

// ---- The roles, each a process ----

int Guard(const Names& names)
{
    World* w = OpenWorld(names, false);
    if (!w)
        return 90;
    ProofHost host(*w, names, role_guard);
    GuardEvents events = { OpenEventW(SYNCHRONIZE, FALSE, names(L"stop").c_str()), OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, names(L"sleep").c_str()),
                           OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, names(L"rest").c_str()) };
    RunGuard(host, events);
    return 0;
}

int WorkerRole(const Names& names)
{
    World* w = OpenWorld(names, false);
    if (!w)
        return 90;
    ProofHost host(*w, names, role_worker);
    return RunWorker(host);
}

int ReaderRole(const Names& names)
{
    World* w = OpenWorld(names, false);
    HANDLE stop = OpenEventW(SYNCHRONIZE, FALSE, names(L"reader-stop").c_str());
    if (!w || !stop)
        return 90;
    ProofHost host(*w, names, role_reader);
    auto bus = host.OpenBus();
    sensors::SuperIo chip;
    FindChip(host, *bus, chip);
    Lookout lookout;
    while (WaitForSingleObject(stop, 5000 / 25) == WAIT_TIMEOUT)
        lookout.Round(host, bus.get(), &chip);
    return 0;
}

/// Another program that sets the fans: takes what it finds as theirs, runs two of them, and puts back what it found
int RivalRole(const Names& names)
{
    World* w = OpenWorld(names, false);
    HANDLE stop = OpenEventW(SYNCHRONIZE, FALSE, names(L"rival-stop").c_str());
    if (!w || !stop)
        return 90;
    Bus bus(*w, names, role_none);
    HANDLE state = CreateMutexW(nullptr, FALSE, names(L"chip").c_str());
    auto with = [&](auto&& f) {
        while (!bus.Take(1000)) { }
        WaitForSingleObject(state, INFINITE);
        f(w->chip.reg);
        ReleaseMutex(state);
        bus.Give();
    };
    uint8_t found[2][2];
    with([&](uint8_t* r) {
        for (int i = 0; i < 2; i++)
            found[i][0] = r[sim::control[i]], found[i][1] = r[sim::duty[i]];
    });
    do {
        with([&](uint8_t* r) {
            for (int i = 0; i < 2; i++)
                r[sim::control[i]] = found[i][0] & 0x7F, r[sim::duty[i]] = uint8_t(190 + i);
        });
    } while (WaitForSingleObject(stop, 40) == WAIT_TIMEOUT);
    with([&](uint8_t* r) {
        for (int i = 0; i < 2; i++)
            r[sim::control[i]] = found[i][0], r[sim::duty[i]] = found[i][1];
    });
    return 0;
}

/// A program that takes the bus and hangs with it
int HolderRole(const Names& names)
{
    HANDLE bus = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, names(L"bus").c_str());
    HANDLE has = OpenEventW(EVENT_MODIFY_STATE, FALSE, names(L"held").c_str());
    if (!bus || !has)
        return 90;
    WaitForSingleObject(bus, INFINITE);
    SetEvent(has);
    Sleep(INFINITE);
    return 0;
}

// ---- Whoever kills ----

struct Tally
{
    const char* what;
    std::atomic<long> done { 0 }, while_ours { 0 }, failed { 0 };
    std::mutex lock;
    double longest = 0, sum = 0;
    explicit Tally(const char* w) : what(w) { }
    void Add(bool ok, bool ours, double ms)
    {
        done++;
        while_ours += ours;
        failed += !ok;
        std::lock_guard hold(lock);
        if (ours) {
            longest = std::max(longest, ms);
            sum += ms;
        }
    }
};

struct Process
{
    HANDLE handle = nullptr;
    DWORD id = 0;
    void Close()
    {
        if (handle)
            CloseHandle(handle);
        handle = nullptr;
    }
};

bool Launch(const std::wstring& arguments, HANDLE job, Process& out)
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(path) + L"\" " + arguments;
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi {};
    if (!CreateProcessW(path, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi))
        return false;
    if (job)
        AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    out = { pi.hProcess, pi.dwProcessId };
    return true;
}

typedef LONG(NTAPI* suspend_t)(HANDLE);
void FreezeNow(DWORD pid, bool frozen)
{
    static const HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    static const auto suspend = reinterpret_cast<suspend_t>(reinterpret_cast<void*>(GetProcAddress(nt, "NtSuspendProcess")));
    static const auto resume = reinterpret_cast<suspend_t>(reinterpret_cast<void*>(GetProcAddress(nt, "NtResumeProcess")));
    HANDLE h = OpenProcess(PROCESS_SUSPEND_RESUME, FALSE, pid);
    if (h) {
        (frozen ? suspend : resume)(h);
        CloseHandle(h);
    }
}

/// One board, its service manager, and what is done to them
class Bench
{
public:
    Bench(int n, unsigned seed) : random(seed)
    {
        names.base = std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(n);
        world = OpenWorld(names, true);
        sim::Reset(world->chip, n % 2 != 0); // half of the boards of either kind
        world->boot = 1;
        world->profile = LONG(Profile::Quieter);
        world->passed.QuadPart = Clock();
        auto event = [&](const wchar_t* name, bool manual) { return CreateEventW(nullptr, manual, FALSE, names(name).c_str()); };
        stop = event(L"stop", true);
        sleep = event(L"sleep", true);
        rest = event(L"rest", true);
        doom = event(L"doom", false);
        reader_stop = event(L"reader-stop", true);
        rival_stop = event(L"rival-stop", true);
        held = event(L"held", false);
        state = CreateMutexW(nullptr, FALSE, names(L"chip").c_str());
        bus_mutex = CreateMutexW(nullptr, FALSE, names(L"bus").c_str());
        hand = CreateMutexW(nullptr, FALSE, names(L"hand").c_str());
        manager = std::thread([this] { Manage(); });
    }
    ~Bench()
    {
        manage = false;
        SetEvent(stop);
        manager.join();
        UnmapViewOfFile(world);
    }

    /// Windows' service manager: the guard runs, and again when it ends
    void Manage()
    {
        while (manage) {
            if (!restart) {
                idle = true;
                Sleep(2);
                continue;
            }
            idle = false;
            if (!restart) // (changed in between)
                continue;
            HANDLE new_job = CreateJobObjectW(nullptr, nullptr);
            Process p;
            if (!Launch(L"guard " + names.base, new_job, p)) {
                Sleep(20);
                continue;
            }
            {
                std::lock_guard hold(lock);
                job = new_job;
                guard = p;
            }
            WaitForSingleObject(p.handle, INFINITE);
            DWORD code = 0;
            if (GetExitCodeProcess(p.handle, &code) && !code)
                restart = false; // it ended by itself, which isn't a crash: only started again by hand
            {
                std::lock_guard hold(lock);
                p.Close();
                guard = {};
                job = nullptr;
            }
            CloseHandle(new_job);
            Sleep(30);
        }
    }

    /// No guard runs, none is about to, and none will be started. `how` ends the one there is
    template <class F> void Off(F&& how)
    {
        restart = false;
        how();
        for (int i = 0; i < 30000 && !idle; i++)
            Sleep(1);
    }
    void SwitchOff()
    {
        Off([&] { SetEvent(stop); });
        ResetEvent(stop);
    }

    bool WaitOurs(DWORD ms)
    {
        if (!restart) { // chosen again
            world->other_program = 0;
            restart = true;
        }
        for (const uint64_t until = GetTickCount64() + ms; GetTickCount64() < until; Sleep(1))
            if (world->ours && world->driving)
                return true;
        return false;
    }
    bool WaitBack(DWORD ms)
    {
        for (const uint64_t until = GetTickCount64() + ms; GetTickCount64() < until; Sleep(1))
            if (Original())
                return true;
        return false;
    }
    bool Original()
    {
        WaitForSingleObject(state, INFINITE);
        const bool ok = sim::IsOriginal(world->chip);
        ReleaseMutex(state);
        return ok;
    }
    void KillWorker()
    {
        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, DWORD(world->worker_pid));
        if (h) {
            TerminateProcess(h, 78);
            CloseHandle(h);
        }
    }
    void KillGuard()
    {
        std::lock_guard hold(lock);
        if (guard.handle)
            TerminateProcess(guard.handle, 78);
    }
    void KillBoth()
    {
        std::lock_guard hold(lock);
        if (job)
            TerminateJobObject(job, 78);
    }
    DWORD GuardPid()
    {
        std::lock_guard hold(lock);
        return guard.id;
    }

    /// After something was done at `since`: is everything the board's again, exactly, and since when
    void Judge(Tally& tally, int64_t since, bool was_ours, DWORD limit = 20000)
    {
        const LONG64 before = was_ours ? since : 0;
        bool ok = WaitBack(limit);
        double ms = 0;
        if (was_ours && ok)
            ms = std::max(0.0, Ms(world->back_at - before));
        if (world->chip.wrong)
            ok = false;
        if (!ok) {
            std::lock_guard hold(print);
            std::printf("  FAILED (%s), %ls: wrong writes %u (register %02X)\n", tally.what, names.base.c_str(), world->chip.wrong, world->chip.wrong_reg);
            for (int i = 0; i < 6; i++)
                std::printf("    fan %d: control %02X, was %02X\n", i + 1, world->chip.reg[sim::control[i]], world->chip.original[sim::control[i]]);
            Words();
            sim::PowerOn(world->chip);
            world->chip.wrong = 0;
            world->ours = 0;
        }
        tally.Add(ok, was_ours, ms);
    }

    void Say(LONG64 at)
    {
        std::lock_guard hold(print);
        std::printf("  (access %lld wasn't reached: %lld made)\n", static_cast<long long>(at), static_cast<long long>(world->accesses));
        Words();
    }
    void Words()
    {
        const LONG said = world->said;
        for (LONG i = std::max(0L, said - 12); i < said; i++)
            std::printf("    %ls\n", world->words[i % 32]);
        std::fflush(stdout);
    }
    void Doom(Role role, LONG64 at, bool both)
    {
        world->struck = 0;
        world->accesses = 0;
        world->doom_at = at;
        world->doom_both = both;
        MemoryBarrier();
        world->doomed = LONG(role);
    }
    /// The worker (and with `both`, its guard at the same moment) dies right before its access number `at`.
    /// False: it never came that far.
    bool DieAt(Tally& tally, LONG64 at, bool both)
    {
        Doom(role_none, 0, false);
        if (!restart)
            WaitOurs(5000);
        KillWorker(); // a new one counts from its first access
        Doom(role_worker, at, both);
        for (const uint64_t until = GetTickCount64() + 15000; !world->struck; Sleep(1))
            if (GetTickCount64() > until) {
                Say(at);
                return false;
            }
        if (both) {
            WaitForSingleObject(doom, 5000);
            KillBoth();
        }
        const int64_t since = Clock();
        const bool was_ours = world->ours;
        world->doomed = role_none;
        Judge(tally, since, was_ours);
        return true;
    }
    /// The guard dies right before its access number `at` while it gives the fans back
    bool GuardDiesAt(Tally& tally, LONG64 at)
    {
        if (!WaitOurs(15000))
            return false;
        Doom(role_guard, at, false);
        const int64_t since = Clock();
        KillWorker();
        for (const uint64_t until = GetTickCount64() + 3000; !world->struck && !Original(); Sleep(0))
            if (GetTickCount64() > until)
                break;
        const bool struck = world->struck;
        Judge(tally, since, true);
        world->doomed = role_none;
        return struck;
    }

    /// (never inside the simulated chip itself, which a real chip has no way of: `state` is its own lock)
    void Freeze(DWORD pid, bool frozen)
    {
        WaitForSingleObject(state, INFINITE);
        FreezeNow(pid, frozen);
        ReleaseMutex(state);
    }

    int Dice(int n) { return int(random() % unsigned(n)); }

    void RandomKill(Tally& worker, Tally& guards, Tally& both, Tally& in_a_row)
    {
        if (Dice(4))
            WaitOurs(10000);
        Sleep(DWORD(Dice(Dice(2) ? 12 : 220)));
        const int kind = Dice(4);
        const int64_t since = Clock();
        const bool was_ours = world->ours;
        if (kind == 0) {
            KillWorker();
            Judge(worker, since, was_ours);
        } else if (kind == 1) {
            KillGuard();
            Judge(guards, since, was_ours);
        } else if (kind == 2) {
            KillBoth();
            Judge(both, since, was_ours);
        } else {
            // Again and again while the fans are being given back
            for (int i = 0, n = 2 + Dice(5); i < n; i++) {
                Dice(2) ? KillWorker() : Dice(2) ? KillGuard() : KillBoth();
                Sleep(DWORD(Dice(45)));
            }
            KillBoth();
            Judge(in_a_row, since, was_ours);
        }
    }

    /// Hung instead of dead: frozen, and never woken
    void Hang(Tally& tally, int who)
    {
        if (!WaitOurs(15000))
            return;
        Sleep(DWORD(Dice(100)));
        const DWORD g = GuardPid(), w = DWORD(world->worker_pid);
        const int64_t since = Clock();
        const bool was_ours = world->ours;
        if (who == 0)
            Freeze(w, true);
        else
            Freeze(g, true);
        Judge(tally, since, was_ours);
        if (who == 1) {
            // Its worker gave them back and left. Awake again, the guard starts another.
            Freeze(g, false);
            WaitOurs(15000);
        }
    }

    /// The service manager gives up, and both are dead, or hang: only the reader is left
    void OnlyTheReader(Tally& tally, bool hang)
    {
        if (!WaitOurs(15000))
            return;
        restart = false;
        const DWORD g = GuardPid(), w = DWORD(world->worker_pid);
        const int64_t since = Clock();
        if (hang) {
            Freeze(g, true);
            Freeze(w, true);
        } else {
            for (; !idle; Sleep(1))
                KillBoth(); // (one that was being started meanwhile too)
        }
        const bool was_ours = world->ours;
        Process reader;
        ResetEvent(reader_stop);
        Launch(L"reader " + names.base, nullptr, reader);
        Judge(tally, since, was_ours);
        SetEvent(reader_stop);
        WaitForSingleObject(reader.handle, 5000);
        reader.Close();
        if (hang)
            KillBoth();
        restart = true;
    }

    /// A program takes the bus and hangs; then the worker or both die
    void BusHeld(Tally& tally, bool both)
    {
        if (!WaitOurs(15000))
            return;
        Process holder;
        Launch(L"holder " + names.base, nullptr, holder);
        WaitForSingleObject(held, 5000);
        const int64_t since = Clock();
        const bool was_ours = world->ours;
        both ? KillBoth() : KillWorker();
        Judge(tally, since, was_ours);
        TerminateProcess(holder.handle, 0);
        WaitForSingleObject(holder.handle, 5000);
        holder.Close();
    }

    /// The driver to the chip goes away while the fans are ours, both die, and it comes back
    void DriverGone(Tally& tally)
    {
        if (!WaitOurs(15000))
            return;
        WaitForSingleObject(state, INFINITE);
        const bool was_ours = world->ours;
        world->chip.gone = 1;
        ReleaseMutex(state);
        if (Dice(2))
            KillBoth();
        Sleep(DWORD(100 + Dice(400)));
        const int64_t since = Clock(); // from here on it can be done
        world->chip.gone = 0;
        Judge(tally, since, was_ours && !Original());
    }

    /// A sleep: announced or not, with the chip as it was or set up anew by the firmware
    void SleepWake(Tally& tally, bool announced, bool reset)
    {
        if (!WaitOurs(15000))
            return;
        const DWORD g = GuardPid(), w = DWORD(world->worker_pid);
        const int64_t since = Clock();
        const bool was_ours = world->ours;
        HANDLE worker = OpenProcess(SYNCHRONIZE, FALSE, w);
        if (announced) {
            SetEvent(sleep);
            const bool in_time = WaitForSingleObject(rest, 1500) == WAIT_OBJECT_0;
            Judge(tally, since, was_ours, in_time ? 1 : 1500); // before the PC is allowed to sleep
        }
        Freeze(w, true);
        Freeze(g, true);
        if (reset) {
            WaitForSingleObject(state, INFINITE);
            sim::PowerOn(world->chip);
            world->ours = 0;
            /* A worker frozen between its last look at a fan and the write that follows does write to one the
             * board now runs: nothing can prevent that. So this chip keeps such a value, which spoils the
             * board's curve, and that has to be mended. */
            world->chip.takes_always = !announced;
            ReleaseMutex(state);
        }
        Sleep(400); // (ten seconds of sleep)
        Freeze(g, false);
        Freeze(w, false);
        ResetEvent(sleep);
        if (!announced) {
            // Judged once the round it was frozen in is over, not before
            const int64_t awake = Clock();
            for (const uint64_t until = GetTickCount64() + 3000; world->driving && GetTickCount64() < until; Sleep(1))
                if (WaitForSingleObject(worker, 0) != WAIT_TIMEOUT)
                    break;
            Judge(tally, awake, !reset && was_ours);
            world->chip.takes_always = 0;
        }
        if (worker)
            CloseHandle(worker);
        WaitOurs(15000);
    }

    /// Another program sets the fans, for a while; what it found was ours. It puts that back when it ends:
    /// while the service still runs, or after it was switched off. Only the reader is left then.
    void Rival(Tally& tally)
    {
        if (!WaitOurs(15000))
            return;
        Process rival, reader;
        ResetEvent(rival_stop);
        ResetEvent(reader_stop);
        Launch(L"rival " + names.base, nullptr, rival);
        Launch(L"reader " + names.base, nullptr, reader);
        Sleep(DWORD(Dice(2) ? Dice(120) : 200 + Dice(500)));
        const int kind = Dice(3);
        if (kind == 1)
            KillWorker();
        if (kind == 2)
            KillBoth();
        Sleep(DWORD(Dice(300)));
        const bool off_first = Dice(2);
        if (off_first)
            SwitchOff();
        SetEvent(rival_stop);
        WaitForSingleObject(rival.handle, 5000);
        rival.Close();
        const int64_t since = Clock();
        const bool was_ours = world->ours;
        if (!off_first)
            SwitchOff();
        Judge(tally, since, was_ours);
        // It stays that way
        Sleep(700);
        if (!Original())
            Judge(tally, Clock(), true, 1);
        SetEvent(reader_stop);
        WaitForSingleObject(reader.handle, 5000);
        reader.Close();
    }

    /// Told to stop, as when it is switched off or removed: the fans are back before the guard ends
    void Stop(Tally& tally)
    {
        if (!WaitOurs(15000))
            return;
        Sleep(DWORD(Dice(100)));
        const int64_t since = Clock();
        const bool was_ours = world->ours;
        SwitchOff();
        Judge(tally, since, was_ours, 1);
        restart = true;
    }

    World* world;
    Names names;
    std::mutex lock;
    static std::mutex print;
    HANDLE stop, sleep, rest, doom, reader_stop, rival_stop, held, state, bus_mutex, hand;
    HANDLE job = nullptr;
    Process guard;
    std::atomic<bool> manage { true }, restart { true }, idle { false };
    std::mt19937 random;
    std::thread manager;
};
std::mutex Bench::print;

/// The real bus's names aren't in this file
bool OnlySimulated()
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    std::string bytes(size_t(GetFileSize(f, nullptr)), '\0');
    DWORD read = 0;
    const bool ok = ReadFile(f, bytes.data(), DWORD(bytes.size()), &read, nullptr) && read == bytes.size();
    CloseHandle(f);
    // (put together here, or this would find itself)
    std::string library = "pawn", module = "Lpc", bus = "Access_ISA";
    library += "io_execute";
    module += "IO.bin";
    bus += "BUS";
    auto wide = [](const std::string& s) {
        std::string w;
        for (char c : s)
            w += c, w += '\0';
        return w;
    };
    for (const std::string& s : { library, module, bus, wide(library), wide(module), wide(bus) })
        if (bytes.find(s) != std::string::npos)
            return false;
    return ok;
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc == 3 && !iswdigit(argv[1][0])) {
        const std::wstring role = argv[1];
        const Names names { argv[2] };
        return role == L"guard" ? Guard(names)
            : role == L"worker" ? WorkerRole(names)
            : role == L"reader" ? ReaderRole(names)
            : role == L"rival"  ? RivalRole(names)
            : role == L"holder" ? HolderRole(names)
                                : 91;
    }
    if (!OnlySimulated()) {
        std::printf("this program has the way to a real chip in it: not run\n");
        return 1;
    }
    const long kills = argc > 1 ? wcstol(argv[1], nullptr, 10) : 400;
    const int benches = argc > 2 ? int(wcstol(argv[2], nullptr, 10)) : 12;
    const uint64_t minutes = argc > 3 ? wcstoul(argv[3], nullptr, 10) : 60;
    // Everything this starts ends with it, whatever happens
    HANDLE all = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit {};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(all, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
    AssignProcessToJobObject(all, GetCurrentProcess());

    Tally exact("worker dies before one access"), exact_both("worker and guard die before one access"), repair("guard dies before one access of the repair"),
        worker("worker killed, any moment"), guards("guard killed, any moment"), both("both killed at once, any moment"), in_a_row("killed again and again"),
        hang_worker("worker hangs"), hang_guard("guard hangs"), reader("both dead, never started again"), reader_hang("both hang, never started again"),
        held("bus held by a hung program"), gone("way to the chip gone, then back"), slept("sleep announced"), slept_suddenly("sleep not announced"),
        rival("another program sets the fans"), stopped("told to stop");
    std::atomic<int> missed { 0 }, missed_both { 0 };
    std::atomic<LONG64> next { 1 }, next_both { 1 }, next_repair { 1 };
    std::atomic<bool> exact_done { false }, both_done { false }, repair_done { false };
    std::atomic<long> left { kills };
    std::atomic<double> hottest { 0 };
    const uint64_t begun = GetTickCount64();
    std::vector<std::thread> threads;
    for (int n = 0; n < benches; n++)
        threads.emplace_back([&, n] {
            Bench bench(n, unsigned(n) * 7919 + 17);
            /* Every access in turn, until the worker has taken the fans and set them several times: about
             * 900. A few may not be reached in time on a busy PC; they are left out. */
            while (!exact_done)
                if (const LONG64 at = next++; at > 900 || (!bench.DieAt(exact, at, false) && ++missed > 20))
                    exact_done = true;
            while (!both_done)
                if (const LONG64 at = next_both++; at > 900 || (!bench.DieAt(exact_both, at, true) && ++missed_both > 20))
                    both_done = true;
            for (int misses = 0; !repair_done;) {
                const LONG64 at = next_repair++;
                if (bench.GuardDiesAt(repair, at))
                    misses = 0;
                else if (++misses >= 3 || at > 400)
                    repair_done = true;
            }
            for (long i; GetTickCount64() - begun < minutes * 60000 && (i = left--) > 0;) {
                bench.RandomKill(worker, guards, both, in_a_row);
                if (i % 500 == 0) {
                    std::printf("  (%ld to go after %llu s)\n", i, (GetTickCount64() - begun) / 1000);
                    std::fflush(stdout);
                }
                switch (i % 40) {
                case 1: bench.Hang(hang_worker, 0); break;
                case 4: bench.Hang(hang_guard, 1); break;
                case 7: bench.OnlyTheReader(reader, false); break;
                case 10: bench.OnlyTheReader(reader_hang, true); break;
                case 13: bench.BusHeld(held, i % 80 < 40); break;
                case 16: bench.DriverGone(gone); break;
                case 19: bench.SleepWake(slept, true, i % 80 < 40); break;
                case 22: bench.SleepWake(slept_suddenly, false, i % 80 < 40); break;
                case 31:
                case 37: bench.SleepWake(slept_suddenly, false, true); break; // (in the middle of a round is rare)
                case 25: bench.Rival(rival); break;
                case 28: bench.Stop(stopped); break;
                }
            }
            double h = hottest;
            while (bench.world->chip.hottest > h && !hottest.compare_exchange_weak(h, bench.world->chip.hottest)) { }
        });
    for (auto& t : threads)
        t.join();

    long total = 0, ours = 0, failed = 0;
    std::printf("%-44s %7s %9s %7s %9s %9s\n", "what", "times", "of them*", "failed", "mean ms", "worst ms");
    for (Tally* t : { &exact, &exact_both, &repair, &worker, &guards, &both, &in_a_row, &hang_worker, &hang_guard, &reader, &reader_hang, &held, &gone, &slept,
                      &slept_suddenly, &rival, &stopped }) {
        std::printf("%-44s %7ld %9ld %7ld %9.1f %9.1f\n", t->what, t->done.load(), t->while_ours.load(), t->failed.load(), t->while_ours ? t->sum / double(t->while_ours) : 0.0,
                    t->longest);
        total += t->done;
        ours += t->while_ours;
        failed += t->failed;
    }
    std::printf("* while the fans were Lightswitch's; the times are of these\n");
    std::printf("%ld times, %ld of them while the fans were Lightswitch's: %s (%ld failed), hottest CPU %.0f degrees, %llu s\n", total, ours,
                failed ? "NOT ALWAYS GIVEN BACK" : "always given back", failed, double(hottest), (GetTickCount64() - begun) / 1000);
    return failed ? 1 : 0;
}
