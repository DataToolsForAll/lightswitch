// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>

/**
 * The time that this program was really given, in milliseconds: on a quiet PC the usual time, but
 * it all but stands still while the PC is too busy to let a waiting thread run. The tests measure
 * with it how long something may take, so that "within three seconds" is as strict as ever on a
 * quiet PC and doesn't fail for what another program does. (A wait for something that has to come
 * uses it for its limit too.)
 */
namespace ran_clock {

inline uint64_t Ms()
{
    // (trivial, so nothing is taken from under the thread when the program ends)
    static std::atomic<uint64_t> ran { 0 };
    static const bool started = [] {
        HANDLE thread = CreateThread(
            nullptr, 0,
            [](void*) -> DWORD {
                // A sleep of 5 ms takes up to 16 with Windows' usual timer: what is beyond 25 is the PC's
                for (uint64_t last = GetTickCount64();;) {
                    Sleep(5);
                    const uint64_t now = GetTickCount64();
                    ran += std::min<uint64_t>(now - last, 25);
                    last = now;
                }
            },
            nullptr, 0, nullptr);
        if (thread)
            CloseHandle(thread);
        return thread != nullptr;
    }();
    return started ? ran.load() : GetTickCount64();
}

} // namespace ran_clock
