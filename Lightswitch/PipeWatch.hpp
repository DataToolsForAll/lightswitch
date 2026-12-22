// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include "WinSdk.h"

#include <cstddef>
#include <string>
#include <utility>

/**
 * Waits for a named pipe to be made, without asking for it over and over: Windows tells when an
 * entry of \\.\pipe\ (a directory, as far as the file calls go) comes or goes. It tells one
 * change per call and, unlike for a folder on a disk, keeps none that comes between two calls. A
 * quiet PC makes no pipes for minutes; a busy one (a compiler run) makes hundreds a second, so
 * after a pipe that is not the one the watch rests and then has its caller look: at most one
 * wake-up per `rest`, as slow as polling at worst.
 *
 * One thread's: made, used and destroyed there.
 */
class PipeWatch
{
public:
    enum class Said
    {
        Stop,  ///< the stop event was set
        Came,  ///< the pipe may be there now
        Timeout,
    };

    /// `name`: without \\.\pipe\ in front
    explicit PipeWatch(std::wstring name_) : name(std::move(name_))
    {
        event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        directory = CreateFileW(L"\\\\.\\pipe\\", FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        Arm();
    }

    ~PipeWatch()
    {
        Disarm();
        if (event)
            CloseHandle(event);
    }
    PipeWatch(const PipeWatch&) = delete;
    PipeWatch& operator=(const PipeWatch&) = delete;

    /// Windows answers. When not, Wait only waits its time out, and the caller has to ask.
    bool Works() const { return armed; }

    /// Until the pipe comes, `stop`, or `timeout_ms`. Another pipe coming or going may have hidden
    /// it (see above), so after one it also says Came, `rest_ms` later: the caller asks for the
    /// pipe, and calls Wait again when it isn't there. What came since the last Wait counts.
    Said Wait(HANDLE stop, DWORD timeout_ms, DWORD rest_ms)
    {
        HANDLE events[2] = { stop, event };
        DWORD which = WaitForMultipleObjects(armed ? 2 : 1, events, FALSE, timeout_ms);
        if (which == WAIT_TIMEOUT)
            return Said::Timeout;
        if (which != WAIT_OBJECT_0 + 1)
            return Said::Stop; // (a wait that failed ends the caller's loop too, rather than spinning)
        bool mine = Read();
        if (!mine && WaitForSingleObject(stop, rest_ms) != WAIT_TIMEOUT)
            return Said::Stop;
        Arm(); // (before the caller asks: one made from here on is told)
        return Said::Came;
    }

private:
    /// Whether the name that came is this one
    bool Read()
    {
        armed = false;
        DWORD bytes = 0;
        constexpr DWORD kHead = offsetof(FILE_NOTIFY_INFORMATION, FileName);
        if (!GetOverlappedResult(directory, &call, &bytes, FALSE) || bytes < kHead)
            return false;
        const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(buffer);
        return info->Action == FILE_ACTION_ADDED && info->FileNameLength <= bytes - kHead
            && Is(info->FileName, info->FileNameLength / sizeof(wchar_t));
    }

    /// (a new pipe is told with a backslash in front of its name, one that went without: seen on
    /// Windows 11, so either form matches)
    bool Is(const wchar_t* text, size_t length) const
    {
        if (length > 0 && *text == L'\\')
            text++, length--;
        return length == name.size() && _wcsnicmp(text, name.c_str(), length) == 0;
    }

    void Arm()
    {
        if (armed || !event || directory == INVALID_HANDLE_VALUE)
            return;
        call = {};
        call.hEvent = event;
        armed = ReadDirectoryChangesW(directory, buffer, sizeof buffer, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, nullptr, &call, nullptr) != FALSE;
    }

    void Disarm()
    {
        if (directory == INVALID_HANDLE_VALUE)
            return;
        if (armed) {
            // (the kernel writes into this object until the call has ended)
            DWORD bytes = 0;
            CancelIoEx(directory, &call);
            GetOverlappedResult(directory, &call, &bytes, TRUE);
        }
        CloseHandle(directory);
    }

    std::wstring name;
    HANDLE directory = INVALID_HANDLE_VALUE;
    HANDLE event = nullptr;
    OVERLAPPED call {};
    bool armed = false;
    alignas(8) BYTE buffer[1024]; // (a pipe's name is up to 256 characters)
};
