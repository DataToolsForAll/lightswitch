// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "AlienwareKey.hpp"

#include "WinSdk.h"
#include "KnownPaths.hpp"
#include "Log.hpp"
#include "PathTrust.h"
#include "../Lang.hpp"

#include <algorithm>
#include <cwctype>

namespace alienware {

namespace {

const wchar_t awcc_file_name[] = L"AW2725QF_ODMKey.bin";

std::wstring Lower(std::wstring s)
{
    for (auto& c : s)
        c = wchar_t(towlower(c));
    return s;
}

/// The path Windows ends up at for an open handle ("C:\..." form), lower case
std::wstring FinalPath(HANDLE h)
{
    wchar_t buf[MAX_PATH * 4] = {};
    DWORD n = GetFinalPathNameByHandleW(h, buf, DWORD(std::size(buf)), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (n == 0 || n >= std::size(buf))
        return {};
    std::wstring p(buf, n);
    if (p.rfind(L"\\\\?\\UNC\\", 0) == 0)
        return {}; // never a network path
    if (p.rfind(L"\\\\?\\", 0) == 0)
        p.erase(0, 4);
    return Lower(p);
}

/// The folder's own final path (links resolved), lower case, with a trailing backslash
std::wstring FinalFolder(const std::wstring& folder)
{
    HANDLE h = CreateFileW(folder.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return {};
    std::wstring p = FinalPath(h);
    CloseHandle(h);
    if (!p.empty() && p.back() != L'\\')
        p += L'\\';
    return p;
}

enum class Read
{
    Ok,
    Missing,
    WrongSize,
    Refused, ///< a link, or outside where it may be
};

/* Reads exactly the key's length. The file itself must not be a link; `trusted` (final folder
 * paths) limits where it may really be, after every link on the way is resolved. */
Read ReadKey(const std::wstring& path, const std::vector<std::wstring>& trusted, std::vector<unsigned char>& out,
             unsigned long long& size)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return Read::Missing;
    Read result = Read::Ok;
    BY_HANDLE_FILE_INFORMATION info = {};
    if (!GetFileInformationByHandle(h, &info)
        || (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)))
        result = Read::Refused;
    size = (static_cast<unsigned long long>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    if (result == Read::Ok && !trusted.empty()) {
        std::wstring final_path = FinalPath(h);
        bool inside = false;
        for (const auto& t : trusted)
            inside |= !t.empty() && final_path.rfind(t, 0) == 0;
        if (!inside)
            result = Read::Refused;
    }
    if (result == Read::Ok && size != aw2725qf_key_length)
        result = Read::WrongSize;
    if (result == Read::Ok) {
        out.assign(aw2725qf_key_length, 0);
        DWORD got = 0;
        if (!ReadFile(h, out.data(), DWORD(out.size()), &got, nullptr) || got != out.size()) {
            SecureZeroMemory(out.data(), out.size());
            out.clear();
            result = Read::Missing;
        }
    }
    CloseHandle(h);
    return result;
}

/// Every file of that name below `folder` (links to other folders aren't followed)
void Find(const std::wstring& folder, int depth, int& budget, std::vector<std::wstring>& found)
{
    if (depth < 0 || budget <= 0 || found.size() >= 8)
        return;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr,
                                FIND_FIRST_EX_LARGE_FETCH);
    if (f == INVALID_HANDLE_VALUE)
        return;
    std::vector<std::wstring> subfolders;
    do {
        if (--budget <= 0)
            break;
        std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..")
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            subfolders.push_back(folder + L"\\" + name);
        else if (_wcsicmp(name.c_str(), awcc_file_name) == 0)
            found.push_back(folder + L"\\" + name);
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    for (const auto& s : subfolders)
        Find(s, depth - 1, budget, found);
}

/// Installed app packages (Alienware Command Center comes from the Microsoft Store as one):
/// names from the registry, folders from Windows itself
std::vector<std::wstring> AlienwarePackageFolders()
{
    std::vector<std::wstring> names;
    auto collect = [&](HKEY root, const wchar_t* path) {
        HKEY key;
        if (RegOpenKeyExW(root, path, 0, KEY_READ, &key) != ERROR_SUCCESS)
            return;
        wchar_t name[512];
        for (DWORD i = 0;; i++) {
            DWORD len = DWORD(std::size(name));
            if (RegEnumKeyExW(key, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                break;
            std::wstring n(name, len), l = Lower(n);
            if ((l.find(L"alienware") != std::wstring::npos || l.find(L"awcc") != std::wstring::npos)
                && std::find(names.begin(), names.end(), n) == names.end())
                names.push_back(n);
        }
        RegCloseKey(key);
    };
    collect(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Appx\\AppxAllUserStore\\Applications");
    collect(HKEY_CURRENT_USER,
            L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Packages");
    std::vector<std::wstring> folders;
    using GetPathFn = LONG(WINAPI*)(PCWSTR, UINT32*, PWSTR);
    auto get_path = reinterpret_cast<GetPathFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetPackagePathByFullName")));
    if (!get_path)
        return folders;
    for (const auto& n : names) {
        UINT32 len = 0;
        if (get_path(n.c_str(), &len, nullptr) != ERROR_INSUFFICIENT_BUFFER || len == 0 || len > 4096)
            continue;
        std::wstring p(len, L'\0');
        if (get_path(n.c_str(), &len, p.data()) != ERROR_SUCCESS)
            continue;
        p.resize(wcsnlen(p.c_str(), p.size()));
        if (!p.empty())
            folders.push_back(p);
    }
    return folders;
}

} // namespace

std::wstring UserKeyPath()
{
    std::wstring appdata = paths::KnownFolder(FOLDERID_RoamingAppData);
    return appdata.empty() ? std::wstring() : appdata + L"\\Lightswitch\\keys\\AW2725QF.bin";
}

KeyLookup FindAw2725qfKey()
{
    KeyLookup result;
    // 1. Alienware Command Center's own file, machine-wide (only administrators can write there)
    std::vector<std::wstring> trusted;
    for (const auto& root : { paths::ProgramFiles(), paths::ProgramFilesX86() })
        if (!root.empty())
            if (auto t = FinalFolder(root); !t.empty())
                trusted.push_back(t);
    std::vector<std::wstring> roots, packages;
    for (const auto& root : { paths::ProgramFiles(), paths::ProgramFilesX86() })
        if (!root.empty())
            roots.push_back(root + L"\\Alienware");
    for (const auto& p : AlienwarePackageFolders()) {
        roots.push_back(p);
        if (auto t = FinalFolder(p); !t.empty())
            packages.push_back(t);
    }
    std::vector<std::wstring> found;
    for (const auto& r : roots) {
        int budget = 200000; // files and folders looked at per root
        Find(r, 10, budget, found);
    }
    for (const auto& path : found) {
        unsigned long long size = 0;
        Read r = ReadKey(path, trusted, result.key, size);
        /* Outside Program Files (Store apps installed on another drive): a file in the app's
         * package folder counts too, when the permission check finds that nobody but the
         * administrators can change it or any folder above it, the drive's root included. On a
         * drive formatted with Windows' usual permissions the root passes (signed-in users' Modify
         * there passes on to new files and folders only); a root whose permissions were changed to
         * let users change it keeps the file refused. */
        if (r == Read::Refused && !packages.empty()) {
            pathtrust::Result check = pathtrust::CheckFile(path);
            std::vector<std::wstring> inside;
            for (const auto& t : packages)
                if (check.ok && Lower(check.final_path).rfind(t, 0) == 0)
                    inside.push_back(t);
            if (!inside.empty())
                r = ReadKey(path, inside, result.key, size);
        }
        if (r == Read::Ok) {
            result.source = L"Alienware Command Center";
            hdrlog::Write("Alienware: AW2725QF key read from Alienware Command Center's installation");
            return result;
        }
        if (r == Read::WrongSize)
            result.problem = TN(L"Alienware Command Center's key file has %1 byte, expected %2.|"
                                L"Alienware Command Center's key file has %1 bytes, expected %2.",
                                static_cast<long long>(size), std::to_wstring(aw2725qf_key_length));
        hdrlog::Write("Alienware: an AW2725QF key file in Alienware Command Center's installation wasn't used (%s)",
                      r == Read::WrongSize ? "unexpected size" : r == Read::Refused ? "a link, or outside Program Files and not in a package folder that only administrators can change, up to the drive's root"
                                                                  : "unreadable");
    }
    // 2. A copy the user put in the settings folder
    ReadUserKey(result, true);
    return result;
}

/* A copy the user put in the settings folder (this program runs as the user, who could send
 * those bytes to the monitor anyway). `log_problems`: also log why one there isn't used. */
void ReadUserKey(KeyLookup& result, bool log_problems)
{
    std::wstring user = UserKeyPath();
    if (user.empty())
        return;
    unsigned long long size = 0;
    Read r = ReadKey(user, {}, result.key, size);
    if (r == Read::Ok) {
        result.source = L"your key file";
        hdrlog::Write("Alienware: AW2725QF key read from the settings folder");
    } else if (r == Read::WrongSize) {
        result.problem = TN(L"The key file has %1 byte, expected %2.|The key file has %1 bytes, expected %2.",
                            static_cast<long long>(size), std::to_wstring(aw2725qf_key_length));
        if (log_problems)
            hdrlog::Write("Alienware: the AW2725QF key file in the settings folder has an unexpected size; not used");
    } else if (r == Read::Refused) {
        result.problem = T(L"The key file is a link. Copy the actual file there instead."); // lang: there: into the settings folder
        if (log_problems)
            hdrlog::Write("Alienware: the AW2725QF key file in the settings folder is a link; not used");
    }
}

} // namespace alienware
