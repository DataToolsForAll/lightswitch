// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef SELFTEST_HPP_
#define SELFTEST_HPP_

#include <string>

/// Write a diagnostics report and flyout previews; `full` adds the write test. The report goes
/// to `requested_dir` when given, else the log folder, else the user's temp folder.
/// `from_switch`: started with --selftest, so it never waits on a message box.
/// Returns 0 when the report was written, 2 when it was written to the temp folder, 1 when not.
int RunSelfTest(bool full, const std::wstring& requested_dir = {}, bool from_switch = true);
/// The report's last place, when the others can't be written: Lightswitch in the user's temp
/// folder (empty when Windows gives no temp folder)
std::wstring SelfTestTempFolder();
/// Design aid: render the flyout's pages and menus to PNG files in <dir> (flyout-display-*.png,
/// flyout-lighting-*.png, flyout-screen*.png, ...) without showing a window; nothing is sent to devices
int RenderFlyoutPreviews(const std::wstring& dir);

#endif // SELFTEST_HPP_
