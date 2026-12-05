// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_ALIENWAREKEY_HPP_
#define LIGHTING_ALIENWAREKEY_HPP_

#include <string>
#include <vector>

/**
 * The AW2725QF's USB bridge wants a login whose response is derived from a per-model key that
 * Dell ships with Alienware Command Center (AW2725QF_ODMKey.bin). Lightswitch doesn't ship that
 * key: it reads it at run time from the user's own Alienware Command Center installation, or from
 * a copy the user puts at %APPDATA%\Lightswitch\keys\AW2725QF.bin.
 *
 * The file is used only as key material for that monitor's login; its length is checked and
 * nothing else, and its bytes are never logged or stored. (This program never runs with
 * administrator rights, so reading the user's own copy gives nothing to anyone.)
 */
namespace alienware {

constexpr size_t aw2725qf_key_length = 13;

struct KeyLookup
{
    std::vector<unsigned char> key; ///< empty: not found
    std::wstring source;            ///< "Alienware Command Center" or "your key file" (for the log and the UI)
    std::wstring problem;           ///< why a file found wasn't used ("has 40 bytes, expected 13")
};

KeyLookup FindAw2725qfKey();

/// Only the user's copy (one file, cheap enough for every scan): into `result` when it is
/// there; `log_problems` also logs why one there isn't used
void ReadUserKey(KeyLookup& result, bool log_problems);

/// Where the user may put the key file (for the explanation on the Lighting page)
std::wstring UserKeyPath();

} // namespace alienware

#endif // LIGHTING_ALIENWAREKEY_HPP_
