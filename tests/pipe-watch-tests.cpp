// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The wait for Nova Lite's pipe (Lightswitch/PipeWatch.hpp, NovaLite.cpp), with pipes of the
 * test's own names: no pipe of another program is opened. */

#include "NovaLite.hpp"
#include "PipeWatch.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

static int failures = 0;

static void Check(bool ok, const char* what)
{
    if (!ok) {
        failures++;
        std::printf("FAIL: %s\n", what);
    }
}

static HANDLE MakePipe(const std::wstring& name)
{
    return CreateNamedPipeW((L"\\\\.\\pipe\\" + name).c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 4096, 4096, 0, nullptr);
}

template <typename F>
static bool Soon(F what, unsigned ms)
{
    for (ULONGLONG end = GetTickCount64() + ms; GetTickCount64() < end; Sleep(5))
        if (what())
            return true;
    return what();
}

int PipeWatchTests()
{
    const std::wstring name = L"LightswitchTest." + std::to_wstring(GetCurrentProcessId());
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    // The caller's part: the pipe is asked for, then waited for, until it is there. (Other programs
    // on this PC make pipes too, so a single wait may say "maybe".)
    auto until_there = [&](PipeWatch& watch, unsigned rest, unsigned& looks) {
        for (ULONGLONG end = GetTickCount64() + 8000; GetTickCount64() < end;) {
            looks++;
            if (WaitNamedPipeW((L"\\\\.\\pipe\\" + name).c_str(), 1) || GetLastError() != ERROR_FILE_NOT_FOUND)
                return true;
            watch.Wait(stop, 10000, rest);
        }
        return false;
    };
    {
        PipeWatch watch(name);
        Check(watch.Works(), "Windows tells of pipes that come");
        HANDLE mine = MakePipe(name);
        unsigned looks = 0;
        Check(until_there(watch, 100, looks), "a pipe made before the wait is found");
        CloseHandle(mine);
        std::thread later([&] {
            Sleep(300);
            mine = MakePipe(name);
        });
        ULONGLONG start = GetTickCount64();
        looks = 0;
        Check(until_there(watch, 200, looks), "a pipe made during the wait is found");
        Check(GetTickCount64() - start < 3000, "within moments of its making");
        later.join();
        CloseHandle(mine);
        SetEvent(stop);
        while (watch.Wait(stop, 5000, 20) == PipeWatch::Said::Came) { }
        Check(watch.Wait(stop, 5000, 20) == PipeWatch::Said::Stop, "the stop event ends the wait");
        ResetEvent(stop);
    }
    {
        // A busy PC: pipes without end, and the watch still rests between its looks
        std::atomic<bool> busy { true };
        std::thread maker([&] {
            for (unsigned i = 0; busy; i++) {
                HANDLE p = MakePipe(name + L".busy." + std::to_wstring(i));
                if (p != INVALID_HANDLE_VALUE)
                    CloseHandle(p);
            }
        });
        PipeWatch watch(name);
        HANDLE mine = nullptr;
        std::thread later([&] {
            Sleep(1000);
            mine = MakePipe(name);
        });
        unsigned looks = 0;
        Check(until_there(watch, 250, looks) && looks >= 2 && looks <= 8, "found among many others, with a rest between the looks");
        later.join();
        busy = false;
        maker.join();
        CloseHandle(mine);
    }
    {
        // The client from start to end: no pipe, a pipe, a report, the pipe gone, back again
        std::atomic<int> told { 0 };
        nova::Client client([&](bool) { told++; }, name.c_str());
        Sleep(100);
        Check(!client.Current(), "no Nova Lite: nothing is known");
        for (int round = 0; round < 2; round++) {
            HANDLE pipe = MakePipe(name);
            BOOL came = ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED;
            Check(came, "the client connects");
            const char line[] = "{\"type\":\"state\",\"active\":true,\"endpointId\":\"x\",\"percent\":40}\n";
            DWORD done = 0;
            WriteFile(pipe, line, sizeof(line) - 1, &done, nullptr);
            Check(Soon([&] { return client.Current() && client.Current()->percent == 40; }, 2000), "and reads its report");
            CloseHandle(pipe);
            Check(Soon([&] { return !client.Current(); }, 2000), "gone with the pipe");
        }
        Check(told >= 4, "each change is told");
        ULONGLONG start = GetTickCount64();
        { nova::Client idle([](bool) {}, (name + L".none").c_str()); }
        Check(GetTickCount64() - start < 1000, "a client that waits ends at once");
    }
    CloseHandle(stop);
    Check(nova::SteelSeries(L"{1}.USB\\VID_1038&PID_12E0&MI_00\\7&1") && nova::SteelSeries(L"{1}.usb\\vid_1038&pid_1"), "a SteelSeries device's path");
    Check(nova::SteelSeries(L"") && !nova::SteelSeries(L"{1}.USB\\VID_046D&PID_0A00&MI_00\\7"), "one that can't be read may be one, others are not");
    return failures;
}
