// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef SELFTEST_HPP_
#define SELFTEST_HPP_

#include <string>

/// Write a diagnostics report and flyout previews; `full` adds the write test. The report goes
/// to `requested_dir` when given, else the log folder, else the user's temp folder.
/// `from_switch`: started with --selftest, so it never waits on a message box.
int RunSelfTest(bool full, const std::wstring& requested_dir = {}, bool from_switch = true);
/// Design aid: render the flyout's pages and menus to PNG files in <dir> (flyout-display-*.png,
/// flyout-lighting-*.png, flyout-screen*.png, ...) without showing a window; nothing is sent to devices
int RenderFlyoutPreviews(const std::wstring& dir);

#endif // SELFTEST_HPP_
