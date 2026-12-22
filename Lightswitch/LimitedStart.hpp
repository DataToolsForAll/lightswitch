// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include "WinSdk.h"

#include <cstdint>
#include <string>

/**
 * Where User Account Control is off, or in the built-in Administrator account, every program
 * gets administrator rights, the desktop included. Lightswitch never runs with them, so there it
 * starts itself again with a token of its own that Windows has taken the rights out of, checks
 * what came out, and leaves. The new process checks itself once more before it does anything.
 */
namespace limited_start {

/// The switch the new process gets: one that still has the rights says so, instead of trying again
inline constexpr wchar_t kSwitch[] = L"--limited";

/// What matters of a process's token
struct Rights
{
    bool known = false;         ///< Windows said all of it
    bool elevated = false;      ///< TokenElevation
    bool administrator = false; ///< the Administrators group is enabled in it (not: deny only)
    uint32_t integrity = 0;     ///< SECURITY_MANDATORY_MEDIUM_RID for an ordinary program
    bool system = false;        ///< one of Windows' own accounts (SYSTEM and the service accounts), not a person's
};

/// Administrator rights in any form. A token with its administrators group taken out and medium
/// integrity has none, whatever TokenElevation says of where it came from; one that can't be
/// read counts as having them, and so does one of Windows' own accounts, whose rights come from
/// the account itself and stay whatever is taken out.
constexpr bool HasAdministratorRights(const Rights& r)
{
    if (!r.known)
        return true;
    return r.system || r.administrator || r.integrity > SECURITY_MANDATORY_MEDIUM_PLUS_RID;
}

enum class Way
{
    Run,          ///< an ordinary start
    ThroughShell, ///< again through the desktop, which has no such rights
    Limited,      ///< again with the rights taken out
    Refuse,       ///< say why, and leave
};

/// `limited`: this is the process started with the rights taken out; `shell_plain`: the desktop
/// runs without such rights; `diagnostic`: a mode that makes a report or pictures. The desktop is
/// only asked for an ordinary start, so with administrator rights a diagnostic mode says to
/// start it without them, where that is possible.
constexpr Way Decide(const Rights& own, bool limited, bool shell_plain, bool diagnostic)
{
    if (!HasAdministratorRights(own))
        return Way::Run;
    if (limited)
        return Way::Refuse; // (never a second try: that could go on for ever)
    if (!shell_plain)
        return own.system ? Way::Refuse : Way::Limited; // (nothing would come of taking rights out)
    return diagnostic ? Way::Refuse : Way::ThroughShell;
}

/// The rights in a token (opened with TOKEN_QUERY), and in this process's own
Rights Of(HANDLE token);
Rights OwnRights();

/// This process's token without the rights: a primary token for CreateProcessAsUser; null when
/// Windows refuses (`error`)
HANDLE MakeLimitedToken(DWORD& error);

/// Starts `exe` with that token and looks at what came out before a line of it runs. False when
/// it couldn't be started, or would have had administrator rights (then it is ended again).
/// `process`: gets its handle, for the caller to close.
bool Start(const std::wstring& exe, const std::wstring& args, const std::wstring& dir, HANDLE* process = nullptr);

} // namespace limited_start
