// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// "Look for a new version": the window that asks GitHub, says what it found and, on Update now,
// brings the new version in: through the installer for an installed copy (one administrator
// prompt), by replacing the program's files for a portable one. Nothing is asked or downloaded
// before the window is opened, and nothing is installed before Update now is pressed.

#ifndef UPDATEWINDOW_HPP_
#define UPDATEWINDOW_HPP_

#include "InfoWindow.hpp"
#include "UpdateCore.hpp"

#include <functional>
#include <string>

namespace update_window {

/// This copy of the program, as far as an update has to know it
struct ThisCopy
{
    update::Copy copy = update::Copy::Portable;
    std::wstring exe, folder;
    std::wstring scoop_command; ///< for Scoop's copies: what updates it
    bool can_replace = true;    ///< portable: its folder can be changed
    bool is_signed = false;     ///< an update then has to have the same signer
};
ThisCopy LookAtThisCopy();

/// The version running now
const update::Version& OwnVersion();
/// The account's folder for downloads (below the log's)
std::wstring DownloadBase();
/// The window is open (its download must not be cleared away)
bool IsOpen();

/// Opens the window and runs it. `tell_changed`: the "Tell me about new versions" box was ticked or
/// unticked there. True when the new version has been started: the caller quits.
bool Show(const std::function<void()>& tell_changed);

// What the window shows at each step (the pictures for review are drawn from these)
info_window::Page LookingPage();
info_window::Page LookFailedPage(const update::Problem& problem);
info_window::Page UpToDatePage(const update::Version& own, const update::Release& latest, bool tell);
info_window::Page FoundPage(const update::Version& own, const update::Release& release, const ThisCopy& here, bool tell);
info_window::Page DownloadingPage(const update::Release& release, uint64_t size);
info_window::Page InstallingPage(const update::Release& release, const ThisCopy& here);
info_window::Page FailedPage(const update::Version& own, const update::Problem& problem);

} // namespace update_window

#endif // UPDATEWINDOW_HPP_
