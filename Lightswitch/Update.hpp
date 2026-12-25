// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Updating from inside the program, step by step: ask GitHub which version is the latest, get this
// copy's file of it, check it, and (the portable copy) put it in place. Each step runs on a thread
// of the caller's and shows nothing; UpdateWindow.cpp has the window, UpdateWatch.cpp the weekly look.

#ifndef UPDATE_HPP_
#define UPDATE_HPP_

#include "UpdateFiles.hpp"
#include "UpdateNet.hpp"

#include <memory>

namespace update {

/// Who is asked: GitHub, or the tests' own server
struct Source
{
    std::string latest = latest_release_url;
    Rules rules;
};
/// What the window and the weekly look ask: GitHub (and nobody else, outside the tests)
Source& TheSource();

/// The latest release. Never a draft; one marked as a beta is given as it is.
Problem LookUp(const Source& source, const std::atomic<bool>& cancel, Release& release);

/// How far a download is, for the window
struct Progress
{
    std::atomic<uint64_t> done { 0 }, total { 0 };
};

/**
 * Downloads this copy's file of `release` into a new folder below `base` and checks it (see
 * CheckPackage). On success `held` keeps the file as it was checked until it is let go. Refuses a
 * release that is not newer than `own`, and an installer not signed by `own_signer` (see SignedAlike).
 * What a failure leaves is deleted.
 */
Problem Download(const Source& source, const Release& release, const Version& own, Copy copy, const std::wstring& base,
                 const std::atomic<bool>& cancel, Progress& progress, Held& held, const Signer& own_signer = OwnSigner(Revocation::Ask));

/// The portable copy: the held zip's files in place of those beside `exe`, the program that runs. The new
/// program takes that very name, also when someone gave it another one. Each program and library has to be
/// signed by `own_signer` (see SignedAlike). `check_program` false: only for tests, whose files are no programs.
Problem ReplaceFiles(const Held& zip, const Release& release, const std::wstring& exe, Swap& swap, bool check_program = true,
                     const Signer& own_signer = OwnSigner(Revocation::Ask));

/// Whether the libraries a zip brings (name, digest) are exactly those its program names (LibrariesOf).
/// `strict`: a program that names none may not bring any
bool LibrariesFit(std::string_view libraries, const std::vector<std::pair<std::string, std::string>>& brought, bool strict);

/// Starts the new version's program, which waits for this one (`--updated <process id>`). It has to be
/// alive a moment later: one that Windows can't load, or that gives up at once, counts as not started.
Problem StartNewCopy(const std::wstring& exe, const std::wstring& arguments, unsigned long moment_ms = 1500);

} // namespace update

#endif // UPDATE_HPP_
