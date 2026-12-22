// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// "Tell me about new versions": while it is switched on (it is off at first), GitHub is asked once a
// week for the latest version, and one notice says so when there is a newer one. Nothing is
// downloaded by itself. Switched off, there is no timer, no thread and no connection.
// It also finishes an update at the next start: says how it went and clears its files away.

#ifndef UPDATEWATCH_HPP_
#define UPDATEWATCH_HPP_

#include "WinSdk.h"

#include <cstdint>
#include <optional>
#include <string>

namespace update_watch {

struct Notice
{
    std::wstring title, text;
    bool warning = false;
    bool opens_window = false; ///< a click on it opens "Look for a new version"
};

/// The newest version known to be out, when it is newer than this one and not skipped; empty for none.
/// (For the menu; read from this PC only.)
std::wstring KnownVersion();

/// UI thread only. The window passes on its timer and the message of the look's worker.
class Watcher
{
public:
    struct Wiring
    {
        HWND window = nullptr;
        UINT_PTR timer = 0;
        UINT message = 0;
    };
    explicit Watcher(const Wiring& wiring);

    /// The setting was switched
    void SettingChanged();
    /// Something to say, or not
    std::optional<Notice> OnTimer();
    std::optional<Notice> OnMessage(LPARAM answer);

private:
    Wiring wiring;
    uint64_t started = 0;   ///< GetTickCount64 at the program's start
    uint32_t luck = 0;      ///< spreads the looks out (another number at each start)
    unsigned failures = 0;  ///< looks in a row that failed
    uint64_t failed_at = 0; ///< Unix time of the last of them
    bool looking = false;
    int finishing = 0;      ///< tries left to clear an update away
    bool said = false;      ///< how it went has been said

    void Arm();
    std::optional<Notice> Finish();
};

} // namespace update_watch

#endif // UPDATEWATCH_HPP_
