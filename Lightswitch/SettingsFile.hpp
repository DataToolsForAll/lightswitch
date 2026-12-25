// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef SETTINGSFILE_HPP_
#define SETTINGSFILE_HPP_

#include "WinSdk.h"

#include <string>

/**
 * Export and import of the stored settings (HKCU\Software\<product> and all below it), for a
 * reinstall or a second PC. The file format is described at the top of SettingsFile.cpp.
 *
 * An import is done by a new copy of this program, not by the running one: the running copy
 * checks the file, starts a new copy with --import-settings and quits. The new copy waits for
 * the old one to end, so nothing the old copy still saves while it hands the lights back can
 * land on top of the imported values, and only then writes them, before anything reads them.
 */
namespace settings_file {

/// Says something, or (`question`) asks whether to go on: true for yes. The program sets it to its own
/// windows; without it (the settings test) Windows' message box is used.
extern bool (*say)(HWND owner, const std::wstring& caption, const std::wstring& text, bool question);

/// "Export settings…": asks where to, writes the file and says so
void Export(HWND owner);

/// "Import settings…": asks for a file, checks it, asks whether to replace the settings and
/// starts the copy that imports it. True when that copy has been started: the caller quits.
bool Import(HWND owner);

/// In the copy started by Import: waits (a few seconds at most) for the copy with this process
/// id to end, if it is this same program
void WaitForOldCopy(DWORD pid);

/// In the copy started by Import, once it is the only copy and before anything reads the
/// settings: checks the file again and replaces the settings with it. A file that fails the
/// check changes nothing; the user is told why. The settings it replaces are first written to
/// "Settings before import.txt" in the log's folder, and put back when the file's could not all
/// be stored; the user is told which happened.
void ImportAtStart(const std::wstring& file);

/// At every start, once this is the only copy and before anything reads the settings: an import that was cut
/// off (a power cut, the program ended by force) is taken back, and the user is told
void FinishImport();

/// In the copy started by Import, when another copy is running after all: says that nothing
/// was imported
void ImportNotDone();

} // namespace settings_file

#endif // SETTINGSFILE_HPP_
