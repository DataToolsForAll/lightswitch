// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "fan-process.h"

#include <algorithm>
#include <vector>

namespace fans {

namespace {

bool TakeMutex(HANDLE mutex, DWORD ms)
{
    if (!mutex)
        return false;
    const DWORD w = WaitForSingleObject(mutex, ms);
    return w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
}

std::wstring Wide(const char* ascii) { return std::wstring(ascii, ascii + strlen(ascii)); }

uint64_t CreatedAt(HANDLE process)
{
    FILETIME created {}, exited, kernel, user;
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
        return 0;
    return uint64_t(created.dwHighDateTime) << 32 | created.dwLowDateTime;
}

/// Milliseconds since Windows started, without the time it slept
uint64_t AwakeTime()
{
    ULONGLONG t = 0;
    QueryUnbiasedInterruptTime(&t);
    return t / 10000;
}

/// One worker, as its guard holds it
struct Worker
{
    HANDLE process = nullptr, stop = nullptr, section = nullptr, self = nullptr;
    Shared* shared = nullptr;

    ~Worker()
    {
        if (shared)
            UnmapViewOfFile(shared);
        for (HANDLE h : { process, stop, section, self })
            if (h)
                CloseHandle(h);
    }

    bool Start(Host& host)
    {
        SECURITY_ATTRIBUTES inherited = { sizeof(inherited), nullptr, TRUE };
        section = CreateFileMappingW(INVALID_HANDLE_VALUE, &inherited, PAGE_READWRITE, 0, sizeof(Shared), nullptr);
        stop = CreateEventW(&inherited, TRUE, FALSE, nullptr);
        if (!section || !stop
            || !DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &self, SYNCHRONIZE, TRUE, 0))
            return false;
        shared = static_cast<Shared*>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, sizeof(Shared)));
        if (!shared)
            return false;
        shared->guard_beat = LONG64(GetTickCount64());
        shared->worker_beat = shared->guard_beat;
        shared->degrees = -1;

        // Only these three handles go to it
        HANDLE pass[] = { section, self, stop };
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<uint8_t> memory(size);
        auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.data());
        if (!InitializeProcThreadAttributeList(list, 1, 0, &size))
            return false;
        STARTUPINFOEXW si {};
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = section;
        si.StartupInfo.hStdOutput = self;
        si.StartupInfo.hStdError = stop;
        si.lpAttributeList = list;
        PROCESS_INFORMATION pi {};
        const std::wstring program = host.WorkerProgram();
        std::wstring command = L"\"" + program + L"\" " + host.WorkerArguments();
        const bool ok = UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, sizeof(pass), nullptr, nullptr)
            && CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE,
                              CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &si.StartupInfo, &pi);
        DeleteProcThreadAttributeList(list);
        if (!ok)
            return false;
        process = pi.hProcess;
        CloseHandle(pi.hThread);
        // Known before it does anything. (It waits for that itself, rather than being started suspended: a guard
        // that is ended right here would leave a process behind that nobody ever wakes or ends.)
        host.RememberWorker(pi.dwProcessId, CreatedAt(process));
        InterlockedExchange(&shared->known, 1);
        return true;
    }
};

/// Ends the worker an earlier guard left behind and that hangs (one that works ends by itself as soon
/// as its guard is gone)
void EndOldWorker(Host& host)
{
    DWORD pid = 0;
    uint64_t created = 0;
    if (!host.LastWorker(pid, created) || !pid || !created)
        return;
    HANDLE old = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (!old)
        return;
    if (CreatedAt(old) == created) {
        TerminateProcess(old, 1);
        WaitForSingleObject(old, 5000);
    }
    CloseHandle(old);
}

/// The chip, for giving back. Opened ahead, so that nothing has to be found when it is needed.
struct Reach
{
    std::unique_ptr<sensors::Lpc> bus;
    sensors::SuperIo chip;

    bool Ready(Host& host, bool regardless = false)
    {
        if (bus && chip.ite)
            return true;
        if (!bus)
            bus = host.OpenBus();
        return bus && FindChip(host, *bus, chip, regardless);
    }
    /// Tries once; what it was reached through is opened afresh when that didn't work
    bool GiveBack(Host& host)
    {
        Note note;
        if (!host.Notes().Load(note))
            return true;
        if (!note.AnyOurs() && note.boot == host.Notes().Boot())
            return true;
        if (Ready(host, true) && Recover(*bus, chip, host.Notes(), host.timing.patience))
            return true;
        bus.reset();
        chip = sensors::SuperIo();
        return false;
    }
};

/// Until everything is back. A stop doesn't end this before `tries` more were made.
bool GiveBackAll(Host& host, Reach& reach, HANDLE stop, int tries)
{
    bool told = false;
    for (int failed = 0;; failed++) {
        Note note;
        const bool any = host.Notes().Load(note) && note.AnyOurs();
        if (reach.GiveBack(host)) {
            if (any)
                host.Event(L"the board runs its fans again");
            return true;
        }
        if (!told)
            host.Event(L"the fans couldn't be given back yet: the chip doesn't answer; trying on");
        told = true;
        const bool stopping = !stop || WaitForSingleObject(stop, 0) == WAIT_OBJECT_0;
        if (stopping && failed >= tries)
            return false;
        Sleep(std::min<DWORD>(host.timing.round / 2 * DWORD(std::min(failed, 10) + 1), host.timing.settle));
    }
}

} // namespace

bool FindChip(Host& host, sensors::Lpc& bus, sensors::SuperIo& chip, bool regardless)
{
    const std::wstring maker = host.Maker(), product = host.Product();
    sensors::Hold held(bus, host.timing.patience);
    return (held || regardless) && chip.Detect(bus, maker, product, false) == memsensors::FanStatus::Ok && chip.ite;
}

bool GiveBackLeftovers(Host& host, int tries, HANDLE stop)
{
    Note note;
    if (!host.Notes().Load(note) || !note.AnyOurs())
        return true;
    Reach reach;
    return GiveBackAll(host, reach, stop, tries);
}

void RunGuard(Host& host, const GuardEvents& events)
{
    const Timing& t = host.timing;
    auto stopping = [&] { return WaitForSingleObject(events.stop, 0) == WAIT_OBJECT_0; };
    HANDLE hand = host.OpenHand();
    Reach reach;

    /* First what an earlier run left. A worker that outlived its guard gives everything back itself and
     * lets go of the hand; one that doesn't is ended. Then once more from here, whoever did it. */
    bool mine = !hand || TakeMutex(hand, t.guard_hangs);
    if (!mine) {
        EndOldWorker(host);
        mine = TakeMutex(hand, t.guard_hangs);
    }
    bool clean = GiveBackAll(host, reach, events.stop, 5);
    SetEvent(events.at_rest);

    const uint32_t starts = host.CountStart(GetTickCount64(), t.crash_window);
    Reason ended = Reason::Stopped;
    std::vector<uint64_t> lost; // when workers were lost
    uint32_t wait = t.settle;
    int not_found = 0;
    if (starts > t.guard_crashes) {
        host.Event(L"started " + std::to_wstring(starts) + L" times in a short while: the board keeps its fans until the next start of Windows");
        ended = Reason::Crashed;
    } else if (!hand || !mine) {
        host.Event(L"another process holds the right to set the fans: the board keeps them");
        ended = Reason::Hung;
    }

    while (clean && hand && mine && starts <= t.guard_crashes && host.Wanted() != Profile::Board) {
        // Settled: after a start, a sleep or a lost worker the board has its fans for a while
        const uint64_t until = GetTickCount64() + wait;
        while (GetTickCount64() < until && WaitForSingleObject(events.stop, DWORD(std::min<uint64_t>(until - GetTickCount64(), t.settle))) == WAIT_TIMEOUT) { }
        const uint64_t asleep_since = AwakeTime();
        while (!stopping() && WaitForSingleObject(events.sleep, 0) == WAIT_OBJECT_0) {
            if (AwakeTime() - asleep_since >= t.rest)
                ResetEvent(events.sleep); // awake for that long: nobody said so, and nobody will
            WaitForSingleObject(events.stop, t.round / 2);
        }
        if (stopping())
            break;

        // The guard's own way to the chip is open before anything is taken. (Windows may start this before
        // PawnIO's driver, and another program may hold the bus just now: looked for a few times.)
        if (!reach.Ready(host)) {
            reach = Reach(); // afresh
            if (++not_found < 5) {
                wait = t.rest;
                continue;
            }
            host.Event(L"no chip here whose fans can be set, or it doesn't answer: the board keeps its fans");
            ended = Reason::NothingToTake;
            break;
        }
        ResetEvent(events.at_rest);
        ReleaseMutex(hand);
        mine = false;
        Worker worker;
        if (!worker.Start(host)) {
            SetEvent(events.at_rest);
            host.Event(L"the part that sets the fans couldn't be started");
            ended = Reason::Crashed;
            break;
        }
        /* Looked after: until it ends, is told to, or hangs. Its beat counts from when this process itself
         * was last held up (a sleep stops both). */
        bool told = false, hung = false, sleeping = false;
        uint64_t last = GetTickCount64(), judge_from = last, signed_at = 0, told_at = 0;
        LONG shown_state = -1, shown_reason = -1;
        for (;;) {
            HANDLE wait_for[] = { worker.process, events.stop, events.sleep };
            const DWORD w = WaitForMultipleObjects(told ? 1 : 3, wait_for, FALSE, told ? t.round / 8 + 1 : t.round);
            const uint64_t now = GetTickCount64();
            if (now - last >= t.jump)
                judge_from = now;
            last = now;
            InterlockedExchange64(&worker.shared->guard_beat, LONG64(now));
            if (now - signed_at >= t.alive) {
                host.SignOfLife(now);
                signed_at = now;
            }
            const LONG state = worker.shared->state, reason = worker.shared->reason;
            if (state != shown_state || reason != shown_reason) {
                shown_state = state;
                shown_reason = reason;
                if (state == LONG(Driver::State::Driving))
                    host.Event(L"runs " + std::to_wstring(worker.shared->count) + L" fan(s)");
                else if (reason)
                    host.Event(L"gave the fans back: " + Wide(ReasonText(Reason(reason))));
            }
            host.Tell(worker.shared, Reason(reason));
            if (w == WAIT_OBJECT_0)
                break;
            if (!told && w != WAIT_TIMEOUT) {
                told = true;
                sleeping = w == WAIT_OBJECT_0 + 2;
                told_at = now;
                SetEvent(worker.stop);
            }
            const uint64_t seen = std::max(uint64_t(worker.shared->worker_beat), judge_from);
            if (now > seen && now - seen >= t.worker_hangs) {
                hung = true;
                break;
            }
            // Told to stop and still there: it had its time to give the fans back
            if (told && now - told_at >= t.worker_hangs + t.patience) {
                hung = true;
                break;
            }
        }
        if (hung) {
            TerminateProcess(worker.process, 1);
            WaitForSingleObject(worker.process, 5000); // (one stuck in the driver may not go; the fans come first)
        }
        DWORD code = 1;
        GetExitCodeProcess(worker.process, &code);
        const Reason reason = hung ? Reason::Hung : code ? Reason::Crashed : Reason(worker.shared->reason);
        mine = TakeMutex(hand, 0);
        clean = GiveBackAll(host, reach, events.stop, 5);
        SetEvent(events.at_rest);
        host.Tell(nullptr, reason);
        ended = reason;
        if (!mine)
            mine = TakeMutex(hand, t.guard_hangs);
        if (stopping())
            break;
        wait = t.settle;
        if (sleeping || reason == Reason::Slept)
            continue;
        if (reason == Reason::Crashed || reason == Reason::Hung) {
            const uint64_t now = GetTickCount64();
            std::erase_if(lost, [&](uint64_t when) { return now - when > t.crash_window; });
            lost.push_back(now);
            host.Event(std::wstring(L"lost: ") + Wide(ReasonText(reason)));
            if (lost.size() >= t.crashes) {
                host.Event(L"that was too often: the board keeps its fans until the next start of Windows");
                break;
            }
            wait = t.crash_rest;
            continue;
        }
        if (reason == Reason::OtherProgram)
            host.OtherProgramHasThem();
        break; // it said why it ended: that stands until the next start, or the user's next choice
    }
    if (stopping())
        ended = Reason::Stopped;
    host.Tell(nullptr, ended);
    host.SignOfLife(0);
    if (mine)
        ReleaseMutex(hand);
    if (hand)
        CloseHandle(hand);
}

int RunWorker(Host& host)
{
    const Timing& t = host.timing;
    HANDLE section = GetStdHandle(STD_INPUT_HANDLE), guard = GetStdHandle(STD_OUTPUT_HANDLE), stop = GetStdHandle(STD_ERROR_HANDLE);
    auto* shared = section ? static_cast<Shared*>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, sizeof(Shared))) : nullptr;
    if (!shared || WaitForSingleObject(guard, 0) != WAIT_TIMEOUT || WaitForSingleObject(stop, 0) == WAIT_FAILED)
        return 2; // not started by a guard
    for (const uint64_t since = GetTickCount64(); !shared->known; Sleep(1))
        if (WaitForSingleObject(guard, 0) != WAIT_TIMEOUT || GetTickCount64() - since >= t.guard_hangs)
            return 2;
    HANDLE hand = host.OpenHand();
    if (!TakeMutex(hand, t.guard_hangs))
        return 3;
    std::unique_ptr<sensors::Lpc> bus = host.OpenBus();
    sensors::SuperIo chip;
    if (!bus)
        return 4;
    const Profile wanted = host.Wanted();
    if (wanted == Profile::Board || !FindChip(host, *bus, chip)) {
        shared->reason = LONG(Reason::NothingToTake);
        shared->state = LONG(Driver::State::Finished);
        return 0;
    }
    Driver driver(*bus, chip, host.Notes(), wanted, t);
    const uint64_t start = GetTickCount64();
    bool given_back = true;
    for (;;) {
        InterlockedExchange64(&shared->worker_beat, LONG64(GetTickCount64()));
        // (the guard may have gone since the last wait: nothing is set without one)
        const bool guarded = WaitForSingleObject(guard, 0) == WAIT_TIMEOUT;
        // (nor when the PC went to sleep while this process was started)
        if (guarded && WaitForSingleObject(stop, 0) == WAIT_TIMEOUT)
            driver.Round(GetTickCount64());
        shared->degrees = driver.degrees;
        shared->count = LONG(driver.mine);
        for (unsigned i = 0; i < driver.mine; i++) {
            shared->fan[i].index = driver.note.fan[i].index;
            shared->fan[i].percent = driver.percent[i];
            shared->fan[i].rpm = driver.rpm[i];
        }
        shared->reason = LONG(driver.reason);
        shared->state = LONG(driver.state);
        if (driver.state == Driver::State::Finished) {
            given_back = driver.End(driver.reason);
            break;
        }
        HANDLE wait_for[] = { stop, guard };
        const DWORD rounds = driver.state == Driver::State::Driving ? 1 : 2; // (nothing is ours: less often)
        const DWORD w = guarded ? WaitForMultipleObjects(2, wait_for, FALSE, t.round * rounds) : DWORD(WAIT_OBJECT_0 + 1);
        const uint64_t now = GetTickCount64(), beat = std::max(uint64_t(shared->guard_beat), start);
        const bool alone = w == WAIT_OBJECT_0 + 1 || (now > beat && now - beat >= t.guard_hangs);
        if (w == WAIT_TIMEOUT && !alone)
            continue;
        given_back = driver.End(Reason::Stopped);
        // Without a guard nobody else may be there to try again
        for (int i = 0; !given_back && alone && i < 30; i++) {
            Sleep(t.round / 2);
            InterlockedExchange64(&shared->worker_beat, LONG64(GetTickCount64()));
            given_back = driver.End(Reason::Stopped);
        }
        if (given_back) {
            // (a guard that only hung learns that this was no crash of the fans' doing)
            shared->reason = LONG(alone ? Reason::Slept : Reason::Stopped);
            shared->state = LONG(Driver::State::Finished);
        }
        break;
    }
    bus.reset();
    ReleaseMutex(hand);
    CloseHandle(hand);
    return given_back ? 0 : 5;
}

void Lookout::Round(Host& host, sensors::Lpc* bus, const sensors::SuperIo* chip)
{
    Note note;
    if (!host.Notes().Load(note))
        return;
    const uint64_t now = GetTickCount64(), sign = host.LastSignOfLife();
    if (sign && (sign > now || now - sign < host.timing.dead)) {
        given_back = false;
        return;
    }
    if (!sign && note.AnyOurs() && now < host.timing.dead) // (Windows has only just started: the service comes first)
        return;
    const uint64_t boot = host.Notes().Boot();
    if (!note.AnyOurs() && note.boot != boot) {
        host.Notes().Clear();
        return;
    }
    Reach own;
    if (!bus || !chip || !chip->ite) {
        if (!own.Ready(host, true))
            return; // the next round tries again
        bus = own.bus.get();
        chip = &own.chip;
    }
    HANDLE hand = host.OpenHand();
    const bool mine = TakeMutex(hand, 0);
    if (!note.AnyOurs()) {
        bool undone = false;
        {
            sensors::Hold held(*bus, host.timing.bus);
            undone = mine && held && UndoLeft(*bus, *chip, note, seen, 3);
        }
        if (undone)
            host.Event(L"another program had put back what it had found, Lightswitch's speeds: the board runs its fans again");
    } else if (mine) {
        if (Recover(*bus, *chip, host.Notes(), host.timing.patience))
            host.Event(L"the sensor helper gave the fans back to the board: nothing else was looking after them");
    } else {
        // Whoever holds the hand hangs. The note stays for whoever comes after it, so this comes by every
        // round: nothing is written again to fans the board runs
        sensors::Hold held(*bus, host.timing.patience);
        if (!given_back || AnyManual(*bus, *chip, note))
            given_back = GiveBack(*bus, *chip, note, boot) == Restored::Yes;
    }
    if (mine)
        given_back = false;
    if (mine)
        ReleaseMutex(hand);
    if (hand)
        CloseHandle(hand);
}

} // namespace fans
