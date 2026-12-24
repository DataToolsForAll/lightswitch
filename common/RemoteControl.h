// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// What lsw asks the running Lightswitch to do with the lights: one WM_COPYDATA message with a
// Request of a fixed size, answered with a number (Answer), and for the list of scenes with a
// second WM_COPYDATA to lsw's own window while lsw waits.
//
// What can use it: programs of the same user, on the same desktop, at the same or a higher
// integrity level. Windows keeps WM_COPYDATA from a program of a lower one (a browser's page
// process, a sandboxed app) from the window, and Lightswitch never asks it not to. All that can be
// asked for is what a click in the flyout does: a scene, the lights on or off, their brightness, the
// monitors off (which asks on the screen, as the click does) or on.
// Nothing in a request is a path, a command or a number of a menu item.
#pragma once

#include "WinSdk.h"

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace remote {

/// COPYDATASTRUCT::dwData of a request and of the text that answers one
inline constexpr ULONG_PTR kRequestMark = 0x5157534C; // "LSWQ"
inline constexpr ULONG_PTR kTextMark = 0x5457534C;    // "LSWT"
inline constexpr uint32_t kVersion = 1;

enum class Verb : uint32_t
{
    ApplyScene = 1, ///< `name`
    ListScenes,     ///< the names come back as text, one a line
    LightsOn,
    LightsOff,
    LightsToggle,
    LightsStatus,
    Brightness, ///< `value`, 0-100
    MonitorsOn,
    MonitorsOff,
    MonitorsToggle,
    MonitorsStatus,
    Last = MonitorsStatus,
};

constexpr bool AboutMonitors(Verb verb) { return verb >= Verb::MonitorsOn && verb <= Verb::MonitorsStatus; }

struct Request
{
    uint32_t version = kVersion;
    Verb verb = Verb::LightsStatus;
    int32_t value = 0;
    wchar_t name[64] = {}; ///< a scene's name has 60 characters at most
};
static_assert(sizeof(Request) == 12 + 64 * sizeof(wchar_t));

/// The message's result. Zero is what a window that doesn't know the message gives: an earlier version.
enum class Answer : int
{
    NotUnderstood = 0,
    Done = 1,
    NothingOn = 2, ///< done, but no device is switched on to show it
    NoSuchScene = 3,
    NoLighting = 4, ///< the lighting isn't running
    Refused = 5,    ///< the asker isn't this user's, or the scene couldn't be applied
    NoVirtualDisplay = 6, ///< the monitors: no virtual display is used
    MonitorsAreOn = 7,
    MonitorsAreOff = 8,
    MonitorsSwitchedOff = 10, ///< the experimental option for it isn't switched on
    NoMonitor = 9, ///< off at their own buttons, or not connected: Windows sees none
    Status = 0x1000 ///< plus 0x100 while the lights are on, plus their brightness
};

/// The most text a list of scenes may have, in characters
inline constexpr size_t kMostText = 64 * 1024;

/// A request as it came in, checked whole: anything that isn't exactly one is refused
inline std::optional<Request> Read(const COPYDATASTRUCT* data)
{
    if (!data || data->dwData != kRequestMark || data->cbData != sizeof(Request) || !data->lpData)
        return std::nullopt;
    Request r;
    std::memcpy(&r, data->lpData, sizeof(r));
    if (r.version != kVersion || uint32_t(r.verb) < uint32_t(Verb::ApplyScene) || uint32_t(r.verb) > uint32_t(Verb::Last))
        return std::nullopt;
    size_t length = 0;
    while (length < std::size(r.name) && r.name[length])
        length++;
    if (length == std::size(r.name))
        return std::nullopt; // no end
    for (size_t i = 0; i < length; i++)
        if (r.name[i] < 0x20 || r.name[i] == 0x7F)
            return std::nullopt;
    if ((r.verb == Verb::ApplyScene) != (length > 0))
        return std::nullopt;
    if (r.verb == Verb::Brightness ? r.value < 0 || r.value > 100 : r.value != 0)
        return std::nullopt;
    return r;
}

/// The text of an answer, or nothing when it isn't one
inline std::optional<std::wstring> ReadText(const COPYDATASTRUCT* data)
{
    if (!data || data->dwData != kTextMark || data->cbData % sizeof(wchar_t) || data->cbData > kMostText * sizeof(wchar_t)
        || (data->cbData && !data->lpData))
        return std::nullopt;
    std::wstring text(data->cbData / sizeof(wchar_t), L'\0');
    std::memcpy(text.data(), data->lpData, data->cbData);
    return text;
}

constexpr int StatusOf(bool on, int brightness)
{
    return int(Answer::Status) | (on ? 0x100 : 0) | (brightness < 0 ? 0 : brightness > 100 ? 100 : brightness);
}

/// The user a process runs as, as the bytes of its SID; empty when Windows doesn't say
inline std::vector<BYTE> UserOf(HANDLE process)
{
    std::vector<BYTE> user;
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token))
        return user;
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> data(size);
    if (size && GetTokenInformation(token, TokenUser, data.data(), size, &size)) {
        PSID sid = reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid;
        const BYTE* start = static_cast<const BYTE*>(sid);
        user.assign(start, start + GetLengthSid(sid));
    }
    CloseHandle(token);
    return user;
}

/// Whether the program a window belongs to runs as the same user as this one. It keeps the lsw of
/// another user (runas, a shared desktop) from a mix-up. It isn't a lock: the asker names its own
/// window. What keeps others out is Windows' own check of the integrity level, and that nothing but
/// lights can be asked for.
inline bool OfThisUser(HWND window)
{
    DWORD pid = 0;
    if (!window || !GetWindowThreadProcessId(window, &pid) || !pid)
        return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return false;
    const std::vector<BYTE> theirs = UserOf(process);
    CloseHandle(process);
    return !theirs.empty() && theirs == UserOf(GetCurrentProcess());
}

} // namespace remote
