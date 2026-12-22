// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "LimitedStart.hpp"

#include "lighting/Log.hpp"

#include <utility>
#include <vector>

#include <aclapi.h>
#include <sddl.h>

namespace limited_start {

namespace {

struct Handle
{
    HANDLE h = nullptr;
    ~Handle()
    {
        if (h)
            CloseHandle(h);
    }
};

std::vector<BYTE> Information(HANDLE token, TOKEN_INFORMATION_CLASS what)
{
    DWORD size = 0;
    GetTokenInformation(token, what, nullptr, 0, &size);
    std::vector<BYTE> data(size);
    if (!size || !GetTokenInformation(token, what, data.data(), size, &size))
        data.clear();
    return data;
}

} // namespace

Rights Of(HANDLE token)
{
    Rights r;
    TOKEN_ELEVATION elevation {};
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size))
        return r;
    r.elevated = elevation.TokenIsElevated != 0;

    std::vector<BYTE> label = Information(token, TokenIntegrityLevel);
    if (label.empty())
        return r;
    PSID level = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(label.data())->Label.Sid;
    r.integrity = *GetSidSubAuthority(level, DWORD(*GetSidSubAuthorityCount(level) - 1));

    std::vector<BYTE> user = Information(token, TokenUser);
    if (user.empty())
        return r;
    PSID account = reinterpret_cast<const TOKEN_USER*>(user.data())->User.Sid;
    for (WELL_KNOWN_SID_TYPE own : { WinLocalSystemSid, WinLocalServiceSid, WinNetworkServiceSid })
        r.system |= IsWellKnownSid(account, own) != FALSE;

    BYTE administrators[SECURITY_MAX_SID_SIZE];
    size = sizeof(administrators);
    std::vector<BYTE> groups = Information(token, TokenGroups);
    if (groups.empty() || !CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, administrators, &size))
        return r;
    const auto* list = reinterpret_cast<const TOKEN_GROUPS*>(groups.data());
    for (DWORD i = 0; i < list->GroupCount; i++)
        if (EqualSid(list->Groups[i].Sid, administrators) && (list->Groups[i].Attributes & SE_GROUP_ENABLED))
            r.administrator = true;
    r.known = true;
    return r;
}

Rights OwnRights()
{
    Handle token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.h))
        return {};
    return Of(token.h);
}

HANDLE MakeLimitedToken(DWORD& error)
{
    error = 0;
    Handle own, limited;
    auto failed = [&error] {
        error = GetLastError();
        return HANDLE(nullptr);
    };
    // (TOKEN_ADJUST_DEFAULT is what the integrity, owner and default DACL below are set with)
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &own.h))
        return failed();
    // LUA_TOKEN: what User Account Control itself makes for an administrator's ordinary programs:
    // the administrators group only counts where something is denied to it, and the privileges
    // that go with it are gone
    if (!CreateRestrictedToken(own.h, LUA_TOKEN, 0, nullptr, 0, nullptr, 0, nullptr, &limited.h))
        return failed();
    if (Of(limited.h).integrity > SECURITY_MANDATORY_MEDIUM_RID) {
        BYTE medium[SECURITY_MAX_SID_SIZE];
        DWORD size = sizeof(medium);
        TOKEN_MANDATORY_LABEL label {};
        label.Label.Attributes = SE_GROUP_INTEGRITY;
        label.Label.Sid = medium;
        if (!CreateWellKnownSid(WinMediumLabelSid, nullptr, medium, &size)
            || !SetTokenInformation(limited.h, TokenIntegrityLevel, &label, DWORD(sizeof(label) + GetLengthSid(medium))))
            return failed();
    }
    /* What the process makes belongs to the user, and the user may use it: an administrator's
     * token gives both to the administrators group, which the process couldn't open its own
     * objects with now. */
    std::vector<BYTE> user = Information(limited.h, TokenUser);
    if (user.empty())
        return failed();
    PSID user_sid = reinterpret_cast<const TOKEN_USER*>(user.data())->User.Sid;
    TOKEN_OWNER owner { user_sid };
    if (!SetTokenInformation(limited.h, TokenOwner, &owner, sizeof(owner)))
        return failed();
    BYTE system[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof(system);
    if (!CreateWellKnownSid(WinLocalSystemSid, nullptr, system, &size))
        return failed();
    EXPLICIT_ACCESSW entries[2] {};
    for (int i = 0; i < 2; i++) {
        entries[i].grfAccessPermissions = GENERIC_ALL;
        entries[i].grfAccessMode = SET_ACCESS;
        entries[i].Trustee.TrusteeForm = TRUSTEE_IS_SID;
        entries[i].Trustee.ptstrName = reinterpret_cast<LPWSTR>(i == 0 ? user_sid : PSID(system));
    }
    PACL dacl = nullptr;
    if (DWORD e = SetEntriesInAclW(2, entries, nullptr, &dacl)) {
        error = e;
        return nullptr;
    }
    TOKEN_DEFAULT_DACL by_default { dacl };
    bool ok = SetTokenInformation(limited.h, TokenDefaultDacl, &by_default, DWORD(sizeof(by_default) + dacl->AclSize)) != FALSE;
    if (!ok)
        error = GetLastError();
    LocalFree(dacl);
    return ok ? std::exchange(limited.h, nullptr) : nullptr;
}

bool Start(const std::wstring& exe, const std::wstring& args, const std::wstring& dir, HANDLE* started)
{
    DWORD error = 0;
    Handle token;
    token.h = MakeLimitedToken(error);
    if (!token.h) {
        hdrlog::Write("Start: a token without administrator rights couldn't be made (error %lu)", error);
        return false;
    }
    std::wstring line = L"\"" + exe + L"\"" + (args.empty() ? L"" : L" " + args);
    STARTUPINFOW si {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi {};
    if (!CreateProcessAsUserW(token.h, exe.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, dir.c_str(), &si,
                              &pi)) {
        hdrlog::Write("Start: Windows refused a start without administrator rights (error %lu)", GetLastError());
        return false;
    }
    Handle process { pi.hProcess }, thread { pi.hThread };
    // What it really got, before it runs
    Handle got;
    Rights rights;
    if (OpenProcessToken(process.h, TOKEN_QUERY, &got.h))
        rights = Of(got.h);
    if (HasAdministratorRights(rights) || ResumeThread(thread.h) == DWORD(-1)) {
        hdrlog::Write("Start: the start without administrator rights %s; ended again",
                      HasAdministratorRights(rights) ? "still had them" : "couldn't go on");
        TerminateProcess(process.h, 1); // (our own, and it hasn't run)
        return false;
    }
    hdrlog::Write("Start: started again without administrator rights (pid %lu)", pi.dwProcessId);
    if (started)
        *started = std::exchange(process.h, nullptr);
    return true;
}

} // namespace limited_start
