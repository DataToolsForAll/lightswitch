// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "PathTrust.h"

#ifdef _WIN32_WINNT
#undef _WIN32_WINNT
#endif
#define _WIN32_WINNT 0x0A00
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <vector>

namespace pathtrust {

namespace {

struct Handle
{
    HANDLE h = INVALID_HANDLE_VALUE;
    Handle() = default;
    explicit Handle(HANDLE v) : h(v) { }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle()
    {
        if (h != INVALID_HANDLE_VALUE && h != nullptr)
            CloseHandle(h);
    }
    bool Valid() const { return h != INVALID_HANDLE_VALUE && h != nullptr; }
};

/// The well-known accounts that may change what an administrator runs
struct TrustedSids
{
    BYTE system[SECURITY_MAX_SID_SIZE] = {}, admins[SECURITY_MAX_SID_SIZE] = {};
    BYTE creator_owner[SECURITY_MAX_SID_SIZE] = {}, creator_group[SECURITY_MAX_SID_SIZE] = {};
    BYTE owner_rights[SECURITY_MAX_SID_SIZE] = {};
    PSID trusted_installer = nullptr;
    bool ok = false;

    TrustedSids()
    {
        DWORD n = sizeof(system);
        ok = CreateWellKnownSid(WinLocalSystemSid, nullptr, system, &n) != FALSE;
        n = sizeof(admins);
        ok = ok && CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, admins, &n);
        n = sizeof(creator_owner);
        ok = ok && CreateWellKnownSid(WinCreatorOwnerSid, nullptr, creator_owner, &n);
        n = sizeof(creator_group);
        ok = ok && CreateWellKnownSid(WinCreatorGroupSid, nullptr, creator_group, &n);
        n = sizeof(owner_rights);
        ok = ok && CreateWellKnownSid(WinCreatorOwnerRightsSid, nullptr, owner_rights, &n);
        // NT SERVICE\TrustedInstaller (a service SID: the same on every PC)
        ok = ok
            && ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464", &trusted_installer);
    }
    ~TrustedSids()
    {
        if (trusted_installer)
            LocalFree(trusted_installer);
    }

    bool Trusted(PSID sid) const
    {
        return EqualSid(sid, (PSID)system) || EqualSid(sid, (PSID)admins) || (trusted_installer && EqualSid(sid, trusted_installer));
    }
    /// Placeholders that only take effect when an entry is passed on to a new object
    bool Placeholder(PSID sid) const
    {
        return EqualSid(sid, (PSID)creator_owner) || EqualSid(sid, (PSID)creator_group);
    }
    bool OwnerRights(PSID sid) const { return EqualSid(sid, (PSID)owner_rights); }
};

enum class Kind
{
    File,         ///< the file itself
    Holder,       ///< the folder that holds it
    Ancestor,     ///< any folder further up, the drive root included
};

ACCESS_MASK Forbidden(Kind kind)
{
    switch (kind) {
    case Kind::File:
        return FILE_WRITE_DATA | FILE_APPEND_DATA | DELETE | WRITE_DAC | WRITE_OWNER;
    case Kind::Holder:
        return FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER;
    case Kind::Ancestor:
        return FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER;
    }
    return ~ACCESS_MASK(0);
}

std::wstring SidText(PSID sid)
{
    LPWSTR text = nullptr;
    std::wstring result = L"?";
    if (ConvertSidToStringSidW(sid, &text)) {
        result = text;
        LocalFree(text);
    }
    // A readable name for the common cases
    wchar_t name[256] = {}, domain[256] = {};
    DWORD name_len = 256, domain_len = 256;
    SID_NAME_USE use;
    if (LookupAccountSidW(nullptr, sid, name, &name_len, domain, &domain_len, &use))
        result = (domain[0] ? std::wstring(domain) + L"\\" : std::wstring()) + name;
    return result;
}

/// Reads the owner and the access list of an open object and judges them. Empty: fine.
std::wstring Judge(HANDLE h, Kind kind, const TrustedSids& sids)
{
    PSID owner = nullptr;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    DWORD err = GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr,
                                &dacl, nullptr, &sd);
    if (err != ERROR_SUCCESS)
        return L"its permissions could not be read (error " + std::to_wstring(err) + L")";
    std::wstring problem;
    if (!owner || !IsValidSid(owner) || !sids.Trusted(owner)) {
        problem = L"it is owned by " + (owner ? SidText(owner) : std::wstring(L"nobody")) + L", not by the administrators";
    } else if (!dacl) {
        problem = L"it has no access list at all (everyone may change it)";
    } else {
        GENERIC_MAPPING mapping = { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };
        ACCESS_MASK forbidden = Forbidden(kind);
        for (DWORD i = 0; i < dacl->AceCount && problem.empty(); i++) {
            ACE_HEADER* ace = nullptr;
            if (!GetAce(dacl, i, reinterpret_cast<void**>(&ace)) || !ace) {
                problem = L"its access list could not be read";
                break;
            }
            if (ace->AceFlags & INHERIT_ONLY_ACE)
                continue; // applies to new files and folders only (they are judged themselves)
            switch (ace->AceType) {
            case ACCESS_DENIED_ACE_TYPE:
            case ACCESS_DENIED_CALLBACK_ACE_TYPE:
            case ACCESS_DENIED_OBJECT_ACE_TYPE:
            case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
                continue; // can only take rights away
            case ACCESS_ALLOWED_ACE_TYPE:
            case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
                {
                    auto* allowed = reinterpret_cast<ACCESS_ALLOWED_ACE*>(ace);
                    PSID sid = reinterpret_cast<PSID>(&allowed->SidStart);
                    ACCESS_MASK mask = allowed->Mask;
                    MapGenericMask(&mask, &mapping);
                    if (!(mask & forbidden) || !IsValidSid(sid))
                        continue;
                    if (sids.Trusted(sid) || sids.Placeholder(sid))
                        continue;
                    if (sids.OwnerRights(sid))
                        continue; // the owner's own rights: the owner is checked above
                    problem = SidText(sid) + L" may change it";
                }
                break;
            default:
                // Object, compound or unknown allow entries: not read here, so not trusted
                problem = L"it has a permission entry of a kind this check does not read";
                break;
            }
        }
    }
    LocalFree(sd);
    return problem;
}

std::wstring FinalPathOf(HANDLE h)
{
    std::vector<wchar_t> buf(1024);
    DWORD n = GetFinalPathNameByHandleW(h, buf.data(), DWORD(buf.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (n >= buf.size()) {
        buf.resize(n + 1);
        n = GetFinalPathNameByHandleW(h, buf.data(), DWORD(buf.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    }
    if (!n || n >= buf.size())
        return {};
    return std::wstring(buf.data(), n);
}

bool SameText(const std::wstring& a, const std::wstring& b)
{
    return CompareStringOrdinal(a.c_str(), int(a.size()), b.c_str(), int(b.size()), TRUE) == CSTR_EQUAL;
}

HANDLE OpenNoFollow(const std::wstring& long_path, bool directory)
{
    return CreateFileW(long_path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr);
}

} // namespace

Result CheckFile(const std::wstring& path)
{
    Result r;
    TrustedSids sids;
    if (!sids.ok) {
        r.problem = L"the accounts to compare with could not be set up";
        return r;
    }
    // The file as Windows finds it (links on the way followed), then its real path
    Handle file(CreateFileW(path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, 0, nullptr));
    if (!file.Valid()) {
        r.problem = L"the file could not be opened (error " + std::to_wstring(GetLastError()) + L")";
        return r;
    }
    std::wstring final_long = FinalPathOf(file.h); // "\\?\C:\..."
    const std::wstring prefix = L"\\\\?\\";
    if (final_long.size() < prefix.size() + 3 || final_long.compare(0, prefix.size(), prefix) != 0
        || final_long.compare(prefix.size(), 4, L"UNC\\") == 0 || final_long[prefix.size() + 1] != L':'
        || final_long[prefix.size() + 2] != L'\\') {
        r.problem = L"it is not on a local drive";
        return r;
    }
    r.final_path = final_long.substr(prefix.size());
    wchar_t root[4] = { r.final_path[0], L':', L'\\', 0 };
    if (GetDriveTypeW(root) != DRIVE_FIXED) {
        r.problem = L"it is not on a fixed local drive";
        return r;
    }
    BY_HANDLE_FILE_INFORMATION first {};
    if (!GetFileInformationByHandle(file.h, &first) || (first.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        r.problem = L"it is not a file";
        return r;
    }
    if (first.nNumberOfLinks != 1) {
        r.problem = L"the file has more than one name (a hard link)";
        return r;
    }

    // The file itself, opened again by its final path without following anything: the same file
    {
        Handle again(OpenNoFollow(final_long, false));
        BY_HANDLE_FILE_INFORMATION info {};
        if (!again.Valid() || !GetFileInformationByHandle(again.h, &info) || info.dwVolumeSerialNumber != first.dwVolumeSerialNumber
            || info.nFileIndexHigh != first.nFileIndexHigh || info.nFileIndexLow != first.nFileIndexLow
            || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            r.problem = L"the file changed while it was being checked";
            return r;
        }
        std::wstring why = Judge(again.h, Kind::File, sids);
        if (!why.empty()) {
            r.problem = r.final_path + L": " + why;
            return r;
        }
    }

    // Every folder above it, nearest first, up to the drive root
    std::wstring dir = final_long;
    bool holder = true;
    for (;;) {
        size_t slash = dir.find_last_of(L'\\');
        if (slash == std::wstring::npos || slash < prefix.size() + 2)
            break;
        bool is_root = slash == prefix.size() + 2; // "\\?\C:\"
        dir = is_root ? dir.substr(0, slash + 1) : dir.substr(0, slash);
        Handle h(OpenNoFollow(dir, true));
        std::wstring shown = dir.substr(prefix.size());
        if (!h.Valid()) {
            r.problem = shown + L": could not be opened (error " + std::to_wstring(GetLastError()) + L")";
            return r;
        }
        BY_HANDLE_FILE_INFORMATION info {};
        if (!GetFileInformationByHandle(h.h, &info) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            r.problem = shown + L": not a folder";
            return r;
        }
        if (!is_root) {
            if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                r.problem = shown + L": a link or mount point";
                return r;
            }
            std::wstring real = FinalPathOf(h.h);
            if (!SameText(real, dir)) {
                r.problem = shown + L": leads somewhere else";
                return r;
            }
        }
        std::wstring why = Judge(h.h, holder ? Kind::Holder : Kind::Ancestor, sids);
        if (!why.empty()) {
            r.problem = shown + L": " + why;
            return r;
        }
        holder = false;
        if (is_root)
            break;
    }
    r.ok = true;
    return r;
}

Result CheckOwnImage()
{
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), DWORD(buf.size()));
        if (!n) {
            Result r;
            r.problem = L"this program's own path could not be read";
            return r;
        }
        if (n < buf.size())
            return CheckFile(std::wstring(buf.data(), n));
        if (buf.size() > 32768) {
            Result r;
            r.problem = L"this program's own path is too long";
            return r;
        }
        buf.resize(buf.size() * 2);
    }
}

} // namespace pathtrust
