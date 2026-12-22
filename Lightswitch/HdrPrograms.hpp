// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// HDR for programs: a list of programs (games, players) kept by the user. While one of them
// runs, HDR is on; when the last one has ended, HDR goes back to what it was.

#ifndef HDRPROGRAMS_HPP_
#define HDRPROGRAMS_HPP_

#include "WinSdk.h"

#include "DisplayHdr.h"
#include "HdrProgramsCore.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace hdr_programs {

/// The list: executable file names ("game.exe"), each once whatever its case
std::vector<std::wstring> Load();
void Save(const std::vector<std::wstring>& names);

/**
 * Looks at the running processes while the list has something in it, and says when HDR is to
 * be switched. It only ever undoes a switch it asked for itself: HDR that was on already, or
 * that the user switched meanwhile, is left as it is.
 */
class Watcher
{
public:
    /// The window that owns the timer
    struct Wiring
    {
        HWND window = nullptr;
        UINT_PTR timer = 0;
    };

    /// Reads the list and, when it isn't empty, starts looking
    explicit Watcher(const Wiring& wiring);
    ~Watcher();
    Watcher(const Watcher&) = delete;
    Watcher& operator=(const Watcher&) = delete;

    /// The list was changed: reads it again
    void ListChanged();

    /**
     * The timer. The state HDR is to be switched to now (true: on), judged from the state
     * given; the caller then starts the switch and reports how it went to SwitchFinished.
     */
    std::optional<bool> OnTimer(hdrctl::State hdr, bool switching);

    /// A switch has ended (any switch: only one this asked for counts). `moved` false: no
    /// display changed, whether Windows refused or every display was there already; `refused`:
    /// Windows refused at least one.
    void SwitchFinished(bool moved, bool refused);

    /// The user used the HDR switch: what it does now is the user's choice
    void UserSwitched();

    /// The session was locked or unlocked
    void SessionLocked(bool locked);

private:
    Wiring wiring;
    std::vector<std::wstring> names;
    Core core;
    bool locked = false;       ///< the session is locked
    bool ticking = false;
    bool owes_stored = false;  ///< what settings::GetHdrOwed says

    void UpdateTimer();
};

/// The desktop shows on the displays: no screen saver, no lock screen and no administrator prompt.
/// Windows refuses to switch HDR while one of them does.
bool DesktopShows();

/// The "HDR for programs" window, owned by `owner`. Every change is stored at once and then
/// reported through `changed`. Returns when the window is closed.
void Show(HWND owner, const std::function<void()>& changed);

} // namespace hdr_programs

#endif // HDRPROGRAMS_HPP_
