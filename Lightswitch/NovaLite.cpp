// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "NovaLite.hpp"

#include "PipeWatch.hpp"
#include "lighting/Log.hpp"

#include <mutex>
#include <thread>
#include <vector>

#include <windows.h>

namespace nova
{

namespace
{

/// How long to wait before trying the pipe again while it is another account's, or Windows doesn't
/// tell of pipes
constexpr DWORD kRetryMs = 2500;
/// ... and while it is missing: Windows tells when it comes, so this is only in case
constexpr DWORD kMissingMs = 5 * 60 * 1000;
/// ... looked for this often at most while other programs make pipes all the time (see PipeWatch)
constexpr DWORD kRestMs = 1500;
/// The shortest gap between two volumes sent while a slider is dragged
constexpr ULONGLONG kSetGapMs = 40;
/// How long the volume set here is shown in place of Nova Lite's reports after the last Set
constexpr ULONGLONG kHoldMs = 600;
/// A line longer than this is not one of Nova Lite's: what came is thrown away
constexpr size_t kLongestLine = 64 * 1024;

} // namespace

struct Client::Impl
{
    std::function<void(bool)> changed;
    std::wstring name; ///< the pipe's, without \\.\pipe\

    mutable std::mutex mutex;
    bool connected = false;
    std::optional<Report> report;
    std::optional<Headset> headset;
    std::vector<std::string> outbox; ///< other commands to send, in order
    std::optional<int> pending;   ///< a volume to send, the latest one asked for
    ULONGLONG last_sent = 0;      ///< when the last volume went
    int held = -1;                ///< the volume Set last asked for, shown until hold_until
    ULONGLONG hold_until = 0;
    bool hold_ending = false;     ///< the hold's end is still to be told (`changed`)

    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::thread thread;

    Impl(std::function<void(bool)> on_change, const wchar_t* pipe_name) : changed(std::move(on_change)), name(pipe_name)
    {
        thread = std::thread([this] { Run(); });
    }

    ~Impl()
    {
        SetEvent(stop);
        if (thread.joinable())
            thread.join();
        CloseHandle(stop);
        CloseHandle(wake);
    }

    bool Stopping() const
    {
        return WaitForSingleObject(stop, 0) == WAIT_OBJECT_0;
    }

    /// Whether the pipe's other end runs in this sign-in session. Pipe names are shared by the
    /// whole PC: with two accounts signed in, one's program could pose as the other's Nova Lite.
    static bool OwnSession(HANDLE pipe)
    {
        ULONG server = 0;
        DWORD own = 0;
        return GetNamedPipeServerSessionId(pipe, &server) && ProcessIdToSessionId(GetCurrentProcessId(), &own) && server == own;
    }

    void Run()
    {
        bool foreign_logged = false;
        PipeWatch watch(name); // (before the first try: a pipe made in between is told)
        const std::wstring path = L"\\\\.\\pipe\\" + name;
        while (!Stopping()) {
            /* SECURITY_IDENTIFICATION: whatever owns the pipe can't act as this user (only see who
             * it is), in case something else took the name */
            HANDLE pipe = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (pipe == INVALID_HANDLE_VALUE) {
                // Busy: Nova Lite is between two clients, so soon again; missing: not running
                if (GetLastError() == ERROR_PIPE_BUSY)
                    WaitForSingleObject(stop, 250);
                else
                    watch.Wait(stop, watch.Works() ? kMissingMs : kRetryMs, kRestMs);
                continue;
            }
            if (!OwnSession(pipe)) {
                CloseHandle(pipe);
                if (!std::exchange(foreign_logged, true))
                    hdrlog::Write("Nova Lite: the volume pipe belongs to another signed-in account; not used");
                WaitForSingleObject(stop, kRetryMs);
                continue;
            }
            foreign_logged = false;
            hdrlog::Write("Nova Lite: connected to its volume pipe");
            {
                std::lock_guard lock(mutex);
                connected = true;
            }
            Session(pipe);
            CloseHandle(pipe);
            {
                std::lock_guard lock(mutex);
                connected = false;
                report.reset();
                headset.reset();
                outbox.clear();
                pending.reset();
                held = -1;
                hold_ending = false;
            }
            changed(true);
            if (!Stopping()) {
                hdrlog::Write("Nova Lite: its volume pipe closed");
                WaitForSingleObject(stop, kRestMs); // (one that closes at once doesn't make this spin)
            }
        }
    }

    /// Writes a whole line; false when the pipe is gone, stopping, or it takes more than a second
    bool Write(HANDLE pipe, const std::string& line)
    {
        if (Stopping())
            return false;
        OVERLAPPED o {};
        o.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!o.hEvent)
            return false;
        DWORD done = 0;
        bool ok = WriteFile(pipe, line.data(), DWORD(line.size()), nullptr, &o) != FALSE;
        if (!ok) {
            if (GetLastError() != ERROR_IO_PENDING) {
                CloseHandle(o.hEvent);
                return false;
            }
            HANDLE events[2] = { stop, o.hEvent };
            ok = WaitForMultipleObjects(2, events, FALSE, 1000) == WAIT_OBJECT_0 + 1;
            if (!ok)
                CancelIoEx(pipe, &o);
        }
        // (even after CancelIoEx: the kernel keeps using `o` until the overlapped call finishes)
        ok = GetOverlappedResult(pipe, &o, &done, TRUE) && ok && done == line.size();
        CloseHandle(o.hEvent);
        return ok;
    }

    /// Sends what is due; sets `wait` to when to look again. False when the pipe is gone.
    bool Send(HANDLE pipe, DWORD& wait)
    {
        wait = INFINITE;
        ULONGLONG now = GetTickCount64();
        std::optional<int> send;
        std::vector<std::string> lines;
        bool tell = false;
        {
            std::lock_guard lock(mutex);
            lines.swap(outbox);
            if (pending) {
                if (now - last_sent >= kSetGapMs) {
                    send = pending;
                    pending.reset();
                    last_sent = now;
                } else {
                    wait = DWORD(kSetGapMs - (now - last_sent));
                }
            }
            if (hold_ending) {
                if (now >= hold_until) {
                    hold_ending = false;
                    tell = true;
                } else {
                    wait = std::min<DWORD>(wait, DWORD(hold_until - now));
                }
            }
        }
        for (const std::string& line : lines)
            if (!Write(pipe, line))
                return false;
        if (send && !Write(pipe, SetLine(*send)))
            return false;
        if (tell)
            changed(false);
        return true;
    }

    /// Takes in each whole line that came
    void Lines(std::string& text)
    {
        size_t start = 0;
        for (size_t end; (end = text.find('\n', start)) != std::string::npos; start = end + 1) {
            std::string line = text.substr(start, end - start);
            if (auto h = ParseHeadset(line)) {
                bool news;
                {
                    std::lock_guard lock(mutex);
                    news = headset != h;
                    if (!headset)
                        hdrlog::Write("Nova Lite: reports the headset's battery and controls");
                    headset = std::move(*h);
                }
                if (news)
                    changed(true);
                continue;
            }
            auto r = ParseState(line);
            if (!r)
                continue;
            bool was_active = false;
            bool layout_changed = false;
            {
                std::lock_guard lock(mutex);
                was_active = report && report->active;
                std::string was_endpoint = report ? report->endpoint : std::string();
                report = std::move(*r);
                // (logged only when it changes: a report comes with every step of the volume)
                if (report->active != was_active)
                    hdrlog::Write(report->active ? "Nova Lite: sets the volume of an endpoint" : "Nova Lite: sets no volume now");
                layout_changed = report->active != was_active || (report->active && !SameEndpoint(was_endpoint, report->endpoint));
            }
            changed(layout_changed);
        }
        text.erase(0, start);
        if (text.size() > kLongestLine)
            text.clear();
    }

    /// Reads reports and sends volumes until the pipe goes or the client stops
    void Session(HANDLE pipe)
    {
        OVERLAPPED read {};
        read.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!read.hEvent)
            return;
        char buffer[4096];
        std::string text;
        bool reading = false;
        // (Nova Lite reports when a client comes; asked too, in case)
        bool alive = Write(pipe, GetLine());
        while (alive) {
            if (!reading) {
                ResetEvent(read.hEvent);
                if (!ReadFile(pipe, buffer, sizeof buffer, nullptr, &read) && GetLastError() != ERROR_IO_PENDING &&
                    GetLastError() != ERROR_MORE_DATA)
                    break;
                reading = true;
            }
            DWORD wait = INFINITE;
            if (!Send(pipe, wait))
                break;
            HANDLE events[3] = { stop, read.hEvent, wake };
            DWORD which = WaitForMultipleObjects(3, events, FALSE, wait);
            if (which == WAIT_OBJECT_0)
                break;
            if (which == WAIT_OBJECT_0 + 1) {
                DWORD got = 0;
                reading = false;
                // (a pipe of messages: a part of one came, the rest at the next read)
                if (!GetOverlappedResult(pipe, &read, &got, FALSE) && GetLastError() != ERROR_MORE_DATA)
                    break;
                text.append(buffer, got);
                Lines(text);
            }
        }
        if (reading) {
            DWORD got = 0;
            CancelIoEx(pipe, &read);
            GetOverlappedResult(pipe, &read, &got, TRUE);
        }
        CloseHandle(read.hEvent);
    }
};

Client::Client(std::function<void(bool)> changed, const wchar_t* pipe) : impl(std::make_unique<Impl>(std::move(changed), pipe)) {}

Client::~Client() = default;

std::optional<Report> Client::Current() const
{
    std::lock_guard lock(impl->mutex);
    if (!impl->connected || !impl->report)
        return std::nullopt;
    Report r = *impl->report;
    if (impl->held >= 0 && GetTickCount64() < impl->hold_until)
        r.percent = impl->held;
    return r;
}

std::optional<Headset> Client::CurrentHeadset() const
{
    std::lock_guard lock(impl->mutex);
    if (!impl->connected)
        return std::nullopt;
    return impl->headset;
}

void Client::SetAnc(const std::string& mode)
{
    std::string line = SetAncLine(mode);
    {
        std::lock_guard lock(impl->mutex);
        if (!impl->connected || line.empty())
            return;
        impl->outbox.push_back(std::move(line));
        // (shown at once; Nova Lite's answer confirms it)
        if (impl->headset)
            impl->headset->anc = mode;
    }
    SetEvent(impl->wake);
}

void Client::SetSidetone(int level)
{
    {
        std::lock_guard lock(impl->mutex);
        if (!impl->connected)
            return;
        impl->outbox.push_back(SetSidetoneLine(level));
        if (impl->headset)
            impl->headset->sidetone = std::clamp(level, 0, 3);
    }
    SetEvent(impl->wake);
}

void Client::Set(int percent)
{
    {
        std::lock_guard lock(impl->mutex);
        if (!impl->connected)
            return;
        percent = std::clamp(percent, 0, 100);
        impl->pending = percent;
        impl->held = percent;
        impl->hold_until = GetTickCount64() + kHoldMs;
        impl->hold_ending = true;
    }
    SetEvent(impl->wake);
}

} // namespace nova
