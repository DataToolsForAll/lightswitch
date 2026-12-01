// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Whether a file can be changed by anyone but the administrators of this PC, decided from the
 * permissions Windows actually enforces, not from where the path seems to be.
 *
 * The file is opened, its final path taken from Windows (so junctions, symbolic links, short
 * names and ".." are resolved), and then the file and every folder above it up to the drive
 * root are opened by that final path, without following links, and their owners and access
 * lists read. The file passes when all of these hold:
 *   - it is on a local fixed drive, has one name (no hard links), and none of the folders on
 *     the way is itself a link or a mount point;
 *   - every owner is SYSTEM, Administrators or TrustedInstaller;
 *   - no other account or group is allowed to: change the file (write, append, delete, change
 *     its permissions or owner); add files or folders to, or delete anything in, the folder
 *     that holds it; delete, rename or change the permissions or owner of any folder above it,
 *     or delete anything inside one (which would let the next folder on the way be replaced).
 * Entries that only pass on to new files (inherit-only) and the CREATOR OWNER / CREATOR GROUP
 * placeholders are skipped; deny entries are ignored (they could only make the answer safer);
 * any allow entry of a kind this check does not read is a refusal.
 *
 * Being able to create a new folder in a folder above (as Authenticated Users may in C:\) is not
 * counted: it cannot replace or change anything on the path. */
#pragma once

#include <string>

namespace pathtrust {

struct Result
{
    bool ok = false;
    /// The final path checked (drive-letter form, "C:\..."), when it could be found
    std::wstring final_path;
    /// Why not, in one sentence a user can act on (empty when ok)
    std::wstring problem;
};

/// Checks the file at `path` (see above)
Result CheckFile(const std::wstring& path);

/// Checks this process's own executable
Result CheckOwnImage();

} // namespace pathtrust
