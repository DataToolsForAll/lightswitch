// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Updating from inside the program, the part that only thinks: version numbers, GitHub's answer
// about the latest release, the list of checksums, which addresses may be connected to, how this
// copy was installed and when to look again. No file, no connection and no window is touched here
// (tests/update-tests.cpp has it all).
//
// Source of the answer's form: GitHub's public REST documentation, "Get the latest release"
// (https://docs.github.com/rest/releases/releases). Only facts of the protocol are used.

#ifndef UPDATECORE_HPP_
#define UPDATECORE_HPP_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace update {

/// The question asked, and the page people are sent to when it can't be answered here
inline constexpr char latest_release_url[] = "https://api.github.com/repos/DataToolsForAll/lightswitch/releases/latest";

/// What can go wrong, each with its own words (Say)
enum class Error
{
    None,
    Cancelled,
    Offline,      ///< no connection, or the name was not found
    TimedOut,
    Tls,          ///< the server's certificate was refused
    Proxy,        ///< a proxy wants a sign-in
    RateLimited,  ///< GitHub answers only so many questions an hour from one address (`detail`: when again, Unix time)
    Server,       ///< any other answer (`detail`: its status)
    Address,      ///< sent to an address that is not GitHub's
    Malformed,    ///< an answer that is not what GitHub sends
    TooBig,
    Truncated,
    NoFiles,      ///< the release does not have the files yet
    Checksum,     ///< not the file that was published
    OtherVersion, ///< the file says it is another version than the release
    Signature,    ///< not signed by the publisher (while that is asked for)
    Disk,         ///< a file could not be written (`detail`: Windows' error)
    ReadOnly,     ///< the program's folder can't be changed
    InUse,        ///< a program file could not be replaced (`detail`: Windows' error)
    Archive,      ///< the zip is damaged or holds something unexpected
    NotStarted,   ///< the new version, or the installer, could not be started (`detail`: Windows' error)
    Refused,      ///< the administrator prompt was answered with No
    Installer,    ///< the installer ended without success (`detail`: its exit code)
};

struct Problem
{
    Error error = Error::None;
    uint64_t detail = 0;
    explicit operator bool() const { return error != Error::None; }
};

//---------------------------------------------------------------------------------------------
// Version numbers

/**
 * "0.12.1", "v1.0.0-beta.2" and what a build between two releases is called
 * ("0.12.0-34-gabc1234-dirty": 34 commits after 0.12.0). Ordered as Semantic Versioning orders them
 * (a beta comes before its release), with a build after a release above that release.
 */
struct Version
{
    uint32_t number[3] = {};
    std::string beta;   ///< "beta.2"; empty for a release
    uint32_t after = 0; ///< commits after the release (one more when it had changes)

    static std::optional<Version> Parse(std::string_view text);
    /// Below 0, 0 or above 0
    int Compare(const Version& other) const;
    /// The same release, whatever was built after it
    bool SameRelease(const Version& other) const;
    std::string Text() const;
};

//---------------------------------------------------------------------------------------------
// The answer

struct Asset
{
    std::string name;
    std::string url;
    uint64_t size = 0;
    std::string sha256; ///< GitHub's own digest of it, 64 small hex digits; empty when it gave none
};

struct Release
{
    Version version;
    std::string tag;
    bool draft = false, beta = false;
    std::wstring notes; ///< as plain text (PlainNotes)
    std::vector<Asset> assets;
};

/// GitHub's answer about one release; nothing when it isn't one (cut short, another form, too deep)
std::optional<Release> ParseRelease(std::string_view json);

/// Markdown as text to read: no marks, links by their words, dots for lists. Control characters and
/// the ones that turn the writing direction are left out: the text comes from outside.
std::wstring PlainNotes(std::string_view markdown);

/// The lines of a SHA256SUMS.txt ("<64 hex digits>  <file name>"): file name and digest. Nothing
/// when a line has another form or a name is there twice.
std::optional<std::vector<std::pair<std::string, std::string>>> ParseSums(std::string_view text);

/// 64 hex digits, made small; empty when `text` isn't that
std::string CleanDigest(std::string_view text);

//---------------------------------------------------------------------------------------------
// This copy, and which file it needs

enum class Copy
{
    Installed, ///< by the installer: its folder is the one HKLM names
    Portable,
    Scoop, ///< Scoop keeps its own copies and its own record: only Scoop updates them
};

/// The largest file taken: ten times what a release has today
inline constexpr uint64_t max_package = 64ull * 1024 * 1024;
inline constexpr uint64_t max_sums = 64 * 1024;
inline constexpr uint64_t max_answer = 1024 * 1024;

inline constexpr char sums_name[] = "SHA256SUMS.txt";
/// "Lightswitch-0.12.1-Setup.exe" or "Lightswitch-0.12.1-portable.zip"
std::string PackageName(const Release& release, Copy copy);

/// The file this copy needs and the list of checksums
struct Files
{
    Asset package, sums;
};


/// The app's name when `exe` lies as Scoop lays it out ("<root>\apps\<name>\<version>\Lightswitch.exe")
/// and `record_there` (its install.json is beside the program); empty otherwise
std::wstring ScoopApp(std::wstring_view exe, bool record_there);
/// What to type to update it; `global`: installed for all users
std::wstring ScoopCommand(const std::wstring& app, bool global);

//---------------------------------------------------------------------------------------------
// Addresses

struct Url
{
    bool https = false;
    std::string host; ///< small letters
    uint16_t port = 0;
    std::string path; ///< with its query, "/" at least
};

/// Takes only plain web addresses: no user name, no spaces or control characters
std::optional<Url> ParseUrl(std::string_view text);
/// GitHub's own addresses over HTTPS, and nothing else: github.com, api.github.com and
/// *.githubusercontent.com (where its files are kept)
bool AllowedUrl(const Url& url);

/// This copy's files as the release has them; nothing when either is missing, has no digest, an
/// unlikely size, or an address that is not allowed or not this release's
std::optional<Files> PickFiles(const Release& release, Copy copy, bool (*allowed)(const Url&) = AllowedUrl);

//---------------------------------------------------------------------------------------------
// "Tell me about new versions": when to look

/// Seconds from now until the next look. `now` and `last` are Unix times (last 0: never looked);
/// `failures`: looks in a row that failed since; `luck`: any number, spreads the looks of all
/// copies out (a day around the week, so that they don't all ask at the same moment).
uint64_t LookIn(uint64_t now, uint64_t last, unsigned failures, uint32_t luck);
/// Seconds from the start of the program to its first look at the earliest: the desktop has settled
uint64_t FirstLookAfter(uint32_t luck);

/// Whether a version found by itself is worth a notice: newer than this one, not skipped, and not
/// told before
bool WorthTelling(const Version& own, const Version& found, std::string_view skipped, std::string_view told);

std::wstring Wide(std::string_view utf8);
std::string Utf8(std::wstring_view text);

} // namespace update

#endif // UPDATECORE_HPP_
