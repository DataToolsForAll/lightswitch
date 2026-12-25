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
#include <string>
#include <utility>
#include <vector>

namespace update {

/* The release files are not code signed yet. Once they are, this one constant makes every update
 * ask for a valid Authenticode signature by that publisher as well; the window then says so. (A
 * version that asks can't install an unsigned release: switch it on in the first signed version,
 * which people still get by the checksums alone. The name must be the one in the certificate, letter
 * for letter: tools/Build-Release.ps1 compares them.) */
inline constexpr bool signature_required = false;
inline constexpr wchar_t signature_publisher[] = L"Overbuilt Works";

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

/// The SHA-256 of a held file, or of bytes in memory: 64 small hex digits; empty when it can't be read
std::string Sha256(const Held& held, const std::atomic<bool>& cancel);
std::string Sha256(std::string_view bytes);
uint64_t SizeOf(const Held& held);
/// The product version in the file's version information; empty without one or when the product is
/// not Lightswitch
std::string ProductVersion(const std::wstring& path);
/// A valid Authenticode signature by `publisher` (looks nothing up on the internet)
bool SignedBy(const Held& held, const std::wstring& publisher);

/// All that has to be right before a held package is used: its size and SHA-256 as GitHub's answer
/// and as the release's own list have them, its version, and its signature once that is asked for
Problem CheckPackage(const Held& held, const Files& files, const std::string& sums, const Version& version, bool program,
                     const std::atomic<bool>& cancel, bool signed_only = signature_required);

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
 */
class Swap
{
public:
    explicit Swap(std::wstring folder);
    /// `check` judges each new program file (.exe), by its path in the swap folder, before anything is moved
    Problem Do(const std::vector<Unpacked>& files, const std::string& last,
               const std::function<Problem(const std::wstring& path)>& check = {});
    /// Back to the old files (when the new version doesn't start). False when not all went back.
    bool Undo();

private:
    std::wstring folder, fresh, old;
    std::vector<std::wstring> done; ///< in the order they were replaced
    std::vector<std::wstring> kept; ///< those of them that had an old file
};

/// What an update left in `folder`: one that got through leaves old files, which are deleted; one
/// cut off in the middle is taken back. True when nothing is left.
bool Recover(const std::wstring& folder);
/// Whether an update left something in `folder` (one look at the disk)
bool LeftOver(const std::wstring& folder);
/// For the tests: called after each change that Swap and Recover make to the names in the folder
inline void (*swap_step)() = nullptr;

} // namespace update

#endif // UPDATEFILES_HPP_
