// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Updating from inside the program, the part that handles files: a folder of its own for the
// download, a download nobody can swap between its check and its start, reading the zip of the
// portable copy, and putting its files in place of the old ones, with the way back.

#ifndef UPDATEFILES_HPP_
#define UPDATEFILES_HPP_

#include "UpdateCore.hpp"

#include "WinSdk.h"

#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace update {

/// A handle that is closed again
class File
{
public:
    File() = default;
    explicit File(HANDLE handle)
        : h(handle == INVALID_HANDLE_VALUE ? nullptr : handle)
    {
    }
    File(File&& other) noexcept
        : h(std::exchange(other.h, nullptr))
    {
    }
    File& operator=(File&& other) noexcept
    {
        std::swap(h, other.h);
        return *this;
    }
    ~File() { Close(); }
    void Close()
    {
        if (h)
            CloseHandle(std::exchange(h, nullptr));
    }
    explicit operator bool() const { return h != nullptr; }
    HANDLE Get() const { return h; }

private:
    HANDLE h = nullptr;
};

//---------------------------------------------------------------------------------------------
// The download

/// Makes a new folder with a name nobody can know beforehand in `base`\Update, which only this
/// account, administrators and Windows may open. Refused when "Update" is a link to elsewhere.
Problem MakeDownloadFolder(const std::wstring& base, std::wstring& folder);
/// Deletes what downloads left in `base`\Update; false while something is still in use
bool RemoveDownloads(const std::wstring& base);
/// Deletes one download's `folder` (as MakeDownloadFolder made it) and nothing of another one that has
/// begun meanwhile. True when no download is left at all.
bool RemoveDownload(const std::wstring& folder);

/// Writes a download into a new file; what is written is on the disk when Finish returns true
class Writer
{
public:
    /// Fails when the file is there already
    explicit Writer(const std::wstring& path);
    bool Open() const { return bool(file); }
    bool Add(const void* data, size_t size);
    bool Finish();

private:
    File file;
};

/**
 * A finished download, held: while this exists nobody can write to the file, delete it, rename it
 * or any folder above it (it is open for reading, and shared for reading only). Everything that is
 * checked is read through this very handle, and the file is started by the path Windows gives for
 * the handle, so what was checked is what runs.
 */
struct Held
{
    File file;
    std::wstring path;
};
Problem Hold(const std::wstring& path, Held& held);
/// The same for a file that may lie on a network share, as the program beside it does then. (An update takes
/// nothing from there: the computer that holds the share could change it all the same.) A path of any length.
Problem HoldBeside(const std::wstring& path, Held& held);

/// The SHA-256 of a held file, or of bytes in memory: 64 small hex digits; empty when it can't be read
std::string Sha256(const Held& held, const std::atomic<bool>& cancel);
std::string Sha256(std::string_view bytes);
uint64_t SizeOf(const Held& held);
/// The product version in the file's version information; empty without one or when the product is
/// not Lightswitch
std::string ProductVersion(const std::wstring& path);
/// The libraries that belong to a Lightswitch.exe, from its version information (the build writes them
/// there, and the program's signature covers it): "libusb-1.0.dll=<digest>;...". Empty without any
std::string LibrariesOf(const std::wstring& path);
/// The digest of `name` in such a list; empty when it isn't in it
std::string DigestIn(std::string_view libraries, std::string_view name);
/// A program file's Authenticode SHA-256: the same before it is signed and after (common/PeDigest.hpp).
/// Empty for what is no program file
std::string ProgramDigest(const std::vector<uint8_t>& file);
/**
 * Who signed a program file (Authenticode). An update has to have the same signer as the copy that
 * runs, so no name is written down here: the first signed version ties all later ones to its signer.
 *
 * Not the certificate or its key is compared: Azure Artifact Signing makes a new one every day, from
 * one of several issuing authorities, so an update would never match. What stays the same is
 * compared, all of it: the whole subject (name, place, country), the public key of the authority at the
 * top of the chain, and the number that Azure gives to one certificate profile and puts into each of its
 * certificates. A certificate without such a number is an ordinary one, and its own key has to match.
 */
struct Signer
{
    enum class State
    {
        Unsigned, ///< no signature in the file
        Valid,    ///< one that Windows trusts
        Broken,   ///< there is one, but it can't be shown to be right (or the file can't be read)
    };
    State state = State::Broken;
    // Of the signer's certificate, while Valid
    std::wstring subject;
    std::string root;      ///< SHA-256 of the top authority's public key
    std::string identity;  ///< "profile:<number>", or "key:<SHA-256 of its public key>"
    bool for_code = false; ///< it says itself that it is for signing code
    bool revocation_known = false; ///< whether it was revoked could be looked up (and it wasn't)
};
/// Whether a certificate was revoked
enum class Revocation
{
    Cached, ///< by what this PC knows already: nothing goes over the network
    Ask,    ///< its authority is asked where that isn't known, and Windows Update for the authority's own
            ///< certificate where this PC hasn't needed it before (10 seconds at most)
};
Signer SignerOf(const Held& held, Revocation revocation = Revocation::Cached);
/// What Windows' answer says, when it looked at the revocation of a signature that is right otherwise:
/// true: not revoked; false: revoked, or worse; nothing: it couldn't find out
std::optional<bool> NotRevoked(long answer);
/// The profile's number among the uses a certificate names (see Signer); empty without one
std::string ProfileIn(const std::vector<std::string>& uses);
/// The program that runs now
Signer OwnSigner(Revocation revocation = Revocation::Cached);
/// Whether that one has a signature at all, right or not (only reads its headers)
bool OwnCopyIsSigned();
/// Whether a file may take the place of a copy signed by `own`. An unsigned copy asks for nothing here;
/// one with a broken signature takes nothing.
bool SignedAlike(const Signer& own, const Signer& other);

/**
 * Loads `name` from `folder`, the program's own, never through Windows' search for it. What it needs
 * itself comes from System32 only, whatever lies beside it. A copy that is signed (`own`) loads only the
 * library that belongs to it: with its own signer and with the digest in `libraries`. (A Windows that
 * can't confirm the program's own signature, because it doesn't know the authority yet and nothing is
 * asked here, can't confirm the library's either: then the digest alone decides, and nothing else passes.)
 * The file is held from before the look at it until it is loaded. Null when it can't or may not be
 * loaded: `why` for the log.
 * A copy without a signature, such as one built by yourself, loads whatever build of the library is there.
 */
HMODULE LoadBeside(const std::wstring& folder, const std::wstring& name, const Signer& own, std::string_view libraries, std::string& why);
/// The same for the copy that runs
HMODULE LoadBeside(const std::wstring& name, std::string& why);

/// All that has to be right before a held package is used: its size and SHA-256 as GitHub's answer
/// and as the release's own list have them, and of a program its signer and its version
Problem CheckPackage(const Held& held, const Files& files, const std::string& sums, const Version& version, bool program,
                     const Signer& own, const std::atomic<bool>& cancel);

//---------------------------------------------------------------------------------------------
// The portable copy

struct Unpacked
{
    std::string name;
    std::vector<uint8_t> data;
};

/// Reads a zip whole: files with plain names only, no folders, no links, nothing encrypted; every
/// size and checksum has to be right. An empty list is a refusal.
std::vector<Unpacked> ReadZip(const std::vector<uint8_t>& zip);
/// RFC 1951. `out` has the size the data must have; true only when it fills it exactly
bool Inflate(const uint8_t* in, size_t in_size, std::vector<uint8_t>& out);
uint32_t Crc32(const uint8_t* data, size_t size);
std::vector<uint8_t> ReadHeld(const Held& held);

/// The folder beside the program where the new files wait and the old ones are kept meanwhile
inline constexpr wchar_t swap_folder[] = L"Lightswitch-update";

/// Whether the files in `folder` can be replaced by this account (tried out, nothing is left)
Problem CanReplaceIn(const std::wstring& folder);

/**
 * Puts the files of a new version in place of those in `folder`. Windows lets a running program's
 * file be renamed, not written, so each old file gets a name in the swap folder and the new one takes
 * its place; `last` (the program itself) goes last. When one can't be replaced, all go back.
 * Each step happens or doesn't, and between any two there is a whole file under every name
 * (on NTFS), so a power cut leaves a program that starts; that start puts things right (Recover).
 *
 * The swap folder is open to this account, administrators and Windows only. Each new file is held and
 * compared with `files` before it is judged, and again in its place, where it stays held until this goes:
 * nobody can put another file there before the new version has started.
 */
class Swap
{
public:
    explicit Swap(std::wstring folder);
    /// `check` judges each new program and library (.exe, .dll) in the swap folder, before anything is moved
    Problem Do(const std::vector<Unpacked>& files, const std::string& last, const std::function<Problem(const Held& file)>& check = {});
    /// Back to the old files (when the new version doesn't start). False when not all went back.
    bool Undo();

private:
    std::wstring folder, fresh, old;
    std::vector<std::wstring> done; ///< in the order they were replaced
    std::vector<std::wstring> kept; ///< those of them that had an old file
    std::vector<Held> placed;       ///< the new files, in their places
};

/// What an update left in `folder`: one that got through leaves old files, which are deleted; one
/// cut off in the middle is taken back. True when nothing is left.
bool Recover(const std::wstring& folder);
/// Whether an update left something in `folder` (one look at the disk)
bool LeftOver(const std::wstring& folder);
/// For the tests: called after each change that Swap and Recover make to the names in the folder
inline void (*swap_step)() = nullptr;
/// For the tests: called with each new file's place, after it has got there and before it is held again
inline void (*swap_placed)(const std::wstring& path) = nullptr;

} // namespace update

#endif // UPDATEFILES_HPP_
