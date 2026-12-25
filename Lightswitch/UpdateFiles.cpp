// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// The zip and its compression are read from their published descriptions: PKWARE's APPNOTE.TXT and
// RFC 1951 (DEFLATE). The code is this project's own.
#include "UpdateFiles.hpp"

#include <bcrypt.h>
#include <sddl.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include <algorithm>
#include <memory>
#include <optional>

namespace update {

namespace {

std::wstring Hex(const uint8_t* data, size_t size)
{
    std::wstring text;
    for (size_t i = 0; i < size; i++) {
        text += L"0123456789abcdef"[data[i] >> 4];
        text += L"0123456789abcdef"[data[i] & 15];
    }
    return text;
}

/// This account's SID as text; empty when it can't be told
std::wstring OwnSid()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return {};
    alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE] = {};
    DWORD size = sizeof(buffer);
    std::wstring sid;
    wchar_t* text = nullptr;
    if (GetTokenInformation(token, TokenUser, buffer, size, &size)
        && ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &text)) {
        sid = text;
        LocalFree(text);
    }
    CloseHandle(token);
    return sid;
}

bool IsPlainFolder(const std::wstring& path)
{
    DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

/// The names of what is in a folder (files and folders)
struct Entry
{
    std::wstring name;
    DWORD attributes = 0;
};
std::vector<Entry> Entries(const std::wstring& folder)
{
    std::vector<Entry> entries;
    WIN32_FIND_DATAW found {};
    HANDLE find = FindFirstFileW((folder + L"\\*").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE)
        return entries;
    do {
        if (wcscmp(found.cFileName, L".") != 0 && wcscmp(found.cFileName, L"..") != 0)
            entries.push_back({ found.cFileName, found.dwFileAttributes });
    } while (FindNextFileW(find, &found));
    FindClose(find);
    return entries;
}

/// Deletes the files in a folder, and it. A link or a folder in it is left alone, and with it the
/// folder. False when something is left.
bool RemoveFolder(const std::wstring& folder)
{
    if (GetFileAttributesW(folder.c_str()) == INVALID_FILE_ATTRIBUTES)
        return true;
    if (!IsPlainFolder(folder))
        return false;
    for (const Entry& e : Entries(folder)) {
        if (e.attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
            continue;
        std::wstring path = folder + L"\\" + e.name;
        if (e.attributes & FILE_ATTRIBUTE_READONLY)
            SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(path.c_str());
    }
    return RemoveDirectoryW(folder.c_str()) != 0;
}

/// Something on the disk has changed (the tests stop there)
void Stepped()
{
    if (swap_step)
        swap_step();
}

/// Tried for two seconds: antivirus programs open a new file for a moment
template <typename Try>
bool Retry(Try&& attempt)
{
    for (int tries = 0;; tries++) {
        if (attempt())
            return true;
        DWORD error = GetLastError();
        if ((error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED && error != ERROR_LOCK_VIOLATION) || tries >= 20) {
            SetLastError(error);
            return false;
        }
        Sleep(100);
    }
}

/// A rename within a volume
bool Rename(const std::wstring& from, const std::wstring& to)
{
    if (!Retry([&] { return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH) != 0; }))
        return false;
    Stepped();
    return true;
}

bool Exists(const std::wstring& path)
{
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

/// Two names of one file (hard links)
bool SameFile(const std::wstring& a, const std::wstring& b)
{
    BY_HANDLE_FILE_INFORMATION info[2] = {};
    int n = 0;
    for (const std::wstring* path : { &a, &b }) {
        File file(CreateFileW(path->c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
        if (!file || !GetFileInformationByHandle(file.Get(), &info[n++]))
            return false;
    }
    return info[0].dwVolumeSerialNumber == info[1].dwVolumeSerialNumber && info[0].nFileIndexHigh == info[1].nFileIndexHigh
        && info[0].nFileIndexLow == info[1].nFileIndexLow;
}

/**
 * Puts the file `from` in the place of `here`, whose old file is `keep` from then on. In between
 * there is no moment without a file at `here`: the old file first gets its second name (a hard
 * link), and then one rename puts the new one over the first. Windows does each whole or not at
 * all, a power cut included, and lets a running program's file go from a name as long as it has
 * another. Where there are no hard links (a USB stick with exFAT), the old file is moved away
 * first and the new one after it. When it doesn't work, all is as it was.
 */
bool Replace(const std::wstring& from, const std::wstring& here, const std::wstring& keep)
{
    // (a file that another program holds can't go: seen before it gets a name that couldn't go either)
    if (!Retry([&] {
            return bool(File(CreateFileW(here.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0,
                                         nullptr)));
        }))
        return false;
    if (CreateHardLinkW(keep.c_str(), here.c_str(), nullptr)) {
        Stepped();
        if (Retry([&] { return MoveFileExW(from.c_str(), here.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0; })) {
            Stepped();
            return true;
        }
        DeleteFileW(keep.c_str());
    }
    if (!Rename(here, keep))
        return false;
    if (Rename(from, here))
        return true;
    DWORD error = GetLastError();
    Rename(keep, here);
    SetLastError(error);
    return false;
}

class Hasher
{
public:
    Hasher() { ok = BCRYPT_SUCCESS(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0)); }
    ~Hasher()
    {
        if (hash)
            BCryptDestroyHash(hash);
    }
    Hasher(const Hasher&) = delete;
    Hasher& operator=(const Hasher&) = delete;
    void Add(const void* data, size_t size)
    {
        ok = ok && BCRYPT_SUCCESS(BCryptHashData(hash, static_cast<PUCHAR>(const_cast<void*>(data)), ULONG(size), 0));
    }
    std::string Text()
    {
        uint8_t digest[32] = {};
        if (!ok || !BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0)))
            return {};
        return Utf8(Hex(digest, sizeof(digest)));
    }

private:
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = false;
};

} // namespace

//---------------------------------------------------------------------------------------------
// The download

Problem MakeDownloadFolder(const std::wstring& base, std::wstring& folder)
{
    std::wstring sid = OwnSid();
    if (base.size() < 3 || base[1] != L':' || sid.empty())
        return { Error::Disk, ERROR_PATH_NOT_FOUND };
    // This account, Windows and administrators; nothing passed on from the folder above
    std::wstring access = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;" + sid + L")";
    SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, FALSE };
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(access.c_str(), SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr))
        return { Error::Disk, GetLastError() };
    Problem problem;
    std::wstring parent = base + L"\\Update";
    CreateDirectoryW(base.c_str(), nullptr); // (the program's own folder, with the log)
    uint8_t random[16];
    if (!CreateDirectoryW(parent.c_str(), &sa) && GetLastError() != ERROR_ALREADY_EXISTS) {
        problem = { Error::Disk, GetLastError() };
    } else if (!IsPlainFolder(parent)) {
        problem = { Error::Disk, ERROR_CANT_ACCESS_FILE };
    } else if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, random, sizeof(random), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        problem = { Error::Disk, ERROR_GEN_FAILURE };
    } else {
        folder = parent + L"\\" + Hex(random, sizeof(random));
        if (!CreateDirectoryW(folder.c_str(), &sa))
            problem = { Error::Disk, GetLastError() };
    }
    LocalFree(sa.lpSecurityDescriptor);
    return problem;
}

bool RemoveDownloads(const std::wstring& base)
{
    std::wstring parent = base + L"\\Update";
    if (!Exists(parent))
        return true;
    if (!IsPlainFolder(parent))
        return false;
    for (const Entry& e : Entries(parent))
        if ((e.attributes & FILE_ATTRIBUTE_DIRECTORY) && !(e.attributes & FILE_ATTRIBUTE_REPARSE_POINT))
            RemoveFolder(parent + L"\\" + e.name);
    return RemoveDirectoryW(parent.c_str()) != 0;
}

bool RemoveDownload(const std::wstring& folder)
{
    size_t bar = folder.find_last_of(L'\\');
    if (bar == std::wstring::npos)
        return true;
    std::wstring parent = folder.substr(0, bar);
    RemoveFolder(folder);
    return !Exists(parent) || (IsPlainFolder(parent) && RemoveDirectoryW(parent.c_str()));
}

Writer::Writer(const std::wstring& path)
    : file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr))
{
}

bool Writer::Add(const void* data, size_t size)
{
    DWORD written = 0;
    return file && WriteFile(file.Get(), data, DWORD(size), &written, nullptr) && written == size;
}

bool Writer::Finish()
{
    bool ok = file && FlushFileBuffers(file.Get());
    DWORD error = GetLastError();
    file.Close();
    SetLastError(error);
    return ok;
}

Problem Hold(const std::wstring& path, Held& held)
{
    // (an antivirus program may have the new file open for a moment)
    File file;
    for (int tries = 0; !file; tries++) {
        file = File(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!file) {
            DWORD error = GetLastError();
            if (error != ERROR_SHARING_VIOLATION || tries >= 50)
                return { Error::Disk, error };
            Sleep(100);
        }
    }
    BY_HANDLE_FILE_INFORMATION info {};
    if (!GetFileInformationByHandle(file.Get(), &info))
        return { Error::Disk, GetLastError() };
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) || info.nNumberOfLinks != 1)
        return { Error::Disk, ERROR_CANT_ACCESS_FILE };
    std::wstring final_path(1024, L'\0');
    DWORD length = GetFinalPathNameByHandleW(file.Get(), final_path.data(), DWORD(final_path.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!length || length >= final_path.size())
        return { Error::Disk, length ? ERROR_FILENAME_EXCED_RANGE : GetLastError() };
    final_path.resize(length);
    // "\\?\C:\..." only: a share ("\\?\UNC\") could be changed by the computer that holds it
    if (final_path.rfind(L"\\\\?\\", 0) != 0 || final_path.size() < 7 || final_path[5] != L':')
        return { Error::Disk, ERROR_BAD_PATHNAME };
    held.file = std::move(file);
    held.path = final_path.substr(4);
    return {};
}

uint64_t SizeOf(const Held& held)
{
    LARGE_INTEGER size {};
    return held.file && GetFileSizeEx(held.file.Get(), &size) ? uint64_t(size.QuadPart) : 0;
}

std::vector<uint8_t> ReadHeld(const Held& held)
{
    uint64_t size = SizeOf(held);
    if (!size || size > max_package)
        return {};
    std::vector<uint8_t> data(static_cast<size_t>(size));
    LARGE_INTEGER start {};
    if (!SetFilePointerEx(held.file.Get(), start, nullptr, FILE_BEGIN))
        return {};
    size_t got = 0;
    while (got < data.size()) {
        DWORD read = 0;
        if (!ReadFile(held.file.Get(), data.data() + got, DWORD(data.size() - got), &read, nullptr) || !read)
            return {};
        got += read;
    }
    return data;
}

std::string Sha256(const Held& held, const std::atomic<bool>& cancel)
{
    LARGE_INTEGER start {};
    if (!held.file || !SetFilePointerEx(held.file.Get(), start, nullptr, FILE_BEGIN))
        return {};
    Hasher hash;
    std::vector<uint8_t> part(256 * 1024);
    for (;;) {
        DWORD read = 0;
        if (cancel || !ReadFile(held.file.Get(), part.data(), DWORD(part.size()), &read, nullptr))
            return {};
        if (!read)
            return hash.Text();
        hash.Add(part.data(), read);
    }
}

std::string Sha256(std::string_view bytes)
{
    Hasher hash;
    hash.Add(bytes.data(), bytes.size());
    return hash.Text();
}

std::string ProductVersion(const std::wstring& path)
{
    DWORD none = 0, size = GetFileVersionInfoSizeW(path.c_str(), &none);
    if (!size || size > 1024 * 1024)
        return {};
    std::vector<uint8_t> info(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, info.data()))
        return {};
    struct Language
    {
        WORD language, codepage;
    }* language = nullptr;
    UINT bytes = 0;
    if (!VerQueryValueW(info.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&language), &bytes) || bytes < sizeof(Language))
        return {};
    auto text = [&](const wchar_t* name) {
        wchar_t block[80];
        swprintf(block, 80, L"\\StringFileInfo\\%04x%04x\\%ls", language->language, language->codepage, name);
        wchar_t* value = nullptr;
        UINT length = 0;
        return VerQueryValueW(info.data(), block, reinterpret_cast<void**>(&value), &length) && value && length
            ? std::wstring(value, wcsnlen(value, length))
            : std::wstring();
    };
    return text(L"ProductName") == L"Lightswitch" ? Utf8(text(L"ProductVersion")) : std::string();
}

namespace {

/// Whether a program file has a signature in it, by its own headers; none when they can't be read
std::optional<bool> HasSignature(HANDLE file)
{
    auto read = [&](uint64_t at, void* to, DWORD size) {
        LARGE_INTEGER where;
        where.QuadPart = LONGLONG(at);
        DWORD got = 0;
        return SetFilePointerEx(file, where, nullptr, FILE_BEGIN) && ReadFile(file, to, size, &got, nullptr) && got == size;
    };
    IMAGE_DOS_HEADER dos {};
    if (!read(0, &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0)
        return {};
    const uint64_t at = uint32_t(dos.e_lfanew);
    IMAGE_NT_HEADERS64 wide {};
    IMAGE_NT_HEADERS32 narrow {};
    auto table = [](const auto& headers) -> std::optional<bool> {
        if (headers.OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_SECURITY)
            return false;
        const IMAGE_DATA_DIRECTORY& d = headers.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY];
        return d.VirtualAddress != 0 || d.Size != 0;
    };
    if (!read(at, &narrow, sizeof(narrow)) || narrow.Signature != IMAGE_NT_SIGNATURE)
        return {};
    if (narrow.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        return table(narrow);
    if (narrow.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC || !read(at, &wide, sizeof(wide)))
        return {};
    return table(wide);
}

/// The program that runs now, open for reading (it may be renamed meanwhile: the portable update does that)
Held OwnProgram()
{
    Held own;
    std::wstring path(32768, L'\0');
    const DWORD size = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    if (!size || size >= path.size())
        return own;
    path.resize(size);
    own.file = File(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    own.path = path;
    return own;
}

} // namespace

Signer SignerOf(const Held& held)
{
    Signer signer;
    const std::optional<bool> signature = held.file ? HasSignature(held.file.Get()) : std::nullopt;
    if (!signature)
        return signer;
    if (!*signature) {
        signer.state = Signer::State::Unsigned;
        return signer;
    }
    // (loaded only when a signature is looked at, and from System32: the delayed imports find these)
    static const HMODULE wintrust = LoadLibraryExW(L"wintrust.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static const HMODULE crypt = LoadLibraryExW(L"crypt32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!wintrust || !crypt)
        return signer;
    WINTRUST_FILE_INFO file {};
    file.cbStruct = sizeof(file);
    file.pcwszFilePath = held.path.c_str();
    file.hFile = held.file.Get();
    WINTRUST_DATA data {};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_DISABLE_MD2_MD4;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    LARGE_INTEGER start {};
    SetFilePointerEx(held.file.Get(), start, nullptr, FILE_BEGIN);
    if (WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data) == ERROR_SUCCESS) {
        CRYPT_PROVIDER_DATA* provider = WTHelperProvDataFromStateData(data.hWVTStateData);
        CRYPT_PROVIDER_SGNR* by = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
        CRYPT_PROVIDER_CERT* certificate = by ? WTHelperGetProvCertFromChain(by, 0) : nullptr;
        if (certificate && certificate->pCert) {
            CERT_NAME_BLOB& subject = certificate->pCert->pCertInfo->Subject;
            const DWORD size = CertNameToStrW(X509_ASN_ENCODING, &subject, CERT_X500_NAME_STR, nullptr, 0);
            std::wstring text(size, L'\0');
            if (size > 1 && CertNameToStrW(X509_ASN_ENCODING, &subject, CERT_X500_NAME_STR, text.data(), size) == size) {
                text.resize(size - 1);
                signer.subject = std::move(text);
                signer.state = Signer::State::Valid;
            }
        }
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    return signer;
}

Signer OwnSigner() { return SignerOf(OwnProgram()); }

bool OwnCopyIsSigned()
{
    const Held own = OwnProgram();
    return !own.file || HasSignature(own.file.Get()).value_or(true);
}

bool SignedAlike(const Signer& own, const Signer& other)
{
    if (own.state == Signer::State::Unsigned)
        return true;
    return own.state == Signer::State::Valid && other.state == Signer::State::Valid && !own.subject.empty() && own.subject == other.subject;
}

Problem CheckPackage(const Held& held, const Files& files, const std::string& sums, const Version& version, bool program,
                     const Signer& own_signer, const std::atomic<bool>& cancel)
{
    // The list itself first: as GitHub has it
    if (Sha256(sums) != files.sums.sha256 || files.sums.sha256.empty())
        return { Error::Checksum };
    auto listed = ParseSums(sums);
    if (!listed)
        return { Error::Malformed };
    std::string from_list;
    for (const auto& [name, digest] : *listed)
        if (name == files.package.name)
            from_list = digest;
    if (SizeOf(held) != files.package.size)
        return { Error::Checksum };
    std::string digest = Sha256(held, cancel);
    if (cancel)
        return { Error::Cancelled };
    if (digest.empty())
        return { Error::Disk, GetLastError() };
    if (digest != from_list || digest != files.package.sha256)
        return { Error::Checksum };
    if (program) {
        if (own_signer.state != Signer::State::Unsigned && !SignedAlike(own_signer, SignerOf(held)))
            return { Error::Signature };
        // The installer says itself which version it brings: an old one under a new name stops here
        std::optional<Version> own = Version::Parse(ProductVersion(held.path));
        if (!own || !own->SameRelease(version))
            return { Error::OtherVersion };
    }
    return {};
}

//---------------------------------------------------------------------------------------------
// The zip

uint32_t Crc32(const uint8_t* data, size_t size)
{
    static const auto table = [] {
        std::vector<uint32_t> t(256);
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int bit = 0; bit < 8; bit++)
                c = (c >> 1) ^ ((c & 1) ? 0xEDB88320u : 0u);
            t[i] = c;
        }
        return t;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; i++)
        crc = (crc >> 8) ^ table[(crc ^ data[i]) & 255];
    return ~crc;
}

namespace {

/// The bits of a DEFLATE stream, lowest first. Past the end `bad` is set and zeros come.
struct Bits
{
    const uint8_t* at;
    const uint8_t* end;
    uint32_t held = 0;
    int count = 0;
    bool bad = false;

    uint32_t Take(int n)
    {
        while (count < n) {
            if (at == end) {
                bad = true;
                return 0;
            }
            held |= uint32_t(*at++) << count;
            count += 8;
        }
        uint32_t value = held & ((1u << n) - 1);
        held >>= n;
        count -= n;
        return value;
    }
};

/// A Huffman code by its lengths: how many codes of each length, and the symbols in order
struct Codes
{
    uint16_t count[16] = {};
    uint16_t symbol[288] = {};

    /// False when the lengths ask for more codes than there are. `whole`: none may be left over
    bool Make(const uint8_t* lengths, int n, bool whole)
    {
        std::fill(std::begin(count), std::end(count), uint16_t(0));
        for (int i = 0; i < n; i++)
            count[lengths[i]]++;
        int left = 1, used = n - count[0];
        for (int length = 1; length < 16; length++) {
            left = left * 2 - count[length];
            if (left < 0)
                return false;
        }
        // (a single code of one bit is allowed to stand alone)
        if (left > 0 && (whole || used > 1 || (used == 1 && count[1] != 1)))
            return false;
        uint16_t first[16] = {};
        for (int length = 1; length < 15; length++)
            first[length + 1] = uint16_t(first[length] + count[length]);
        for (int i = 0; i < n; i++)
            if (lengths[i])
                symbol[first[lengths[i]]++] = uint16_t(i);
        count[0] = 0;
        return true;
    }

    int Next(Bits& bits) const
    {
        int code = 0, start = 0, index = 0;
        for (int length = 1; length < 16; length++) {
            code |= int(bits.Take(1));
            if (bits.bad)
                return -1;
            int here = count[length];
            if (code - here < start)
                return symbol[index + code - start];
            index += here;
            start = (start + here) * 2;
            code *= 2;
        }
        return -1;
    }
};

} // namespace

bool Inflate(const uint8_t* in, size_t in_size, std::vector<uint8_t>& out)
{
    static constexpr uint16_t length_base[29] = { 3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                  31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static constexpr uint8_t length_extra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static constexpr uint16_t distance_base[30] = { 1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                                    193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static constexpr uint8_t distance_extra[30] = { 0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                                    6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
    static constexpr uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

    Bits bits { in, in + in_size };
    size_t written = 0;
    for (bool last = false; !last;) {
        last = bits.Take(1) != 0;
        uint32_t kind = bits.Take(2);
        if (bits.bad || kind == 3)
            return false;
        if (kind == 0) {
            bits.held = 0;
            bits.count = 0;
            if (bits.end - bits.at < 4)
                return false;
            size_t size = size_t(bits.at[0] | (bits.at[1] << 8)), check = size_t(bits.at[2] | (bits.at[3] << 8));
            bits.at += 4;
            if (size != (~check & 0xFFFF) || size_t(bits.end - bits.at) < size || out.size() - written < size)
                return false;
            std::copy(bits.at, bits.at + size, out.begin() + ptrdiff_t(written));
            bits.at += size;
            written += size;
            continue;
        }
        Codes literals, distances;
        uint8_t lengths[320] = {};
        if (kind == 1) {
            std::fill(lengths, lengths + 144, uint8_t(8));
            std::fill(lengths + 144, lengths + 256, uint8_t(9));
            std::fill(lengths + 256, lengths + 280, uint8_t(7));
            std::fill(lengths + 280, lengths + 288, uint8_t(8));
            literals.Make(lengths, 288, true);
            std::fill(lengths, lengths + 32, uint8_t(5));
            distances.Make(lengths, 32, true);
        } else {
            int n_literals = int(bits.Take(5)) + 257, n_distances = int(bits.Take(5)) + 1, n_codes = int(bits.Take(4)) + 4;
            if (n_literals > 286 || n_distances > 30)
                return false;
            for (int i = 0; i < n_codes; i++)
                lengths[order[i]] = uint8_t(bits.Take(3));
            Codes codes;
            if (bits.bad || !codes.Make(lengths, 19, true))
                return false;
            std::fill(std::begin(lengths), std::end(lengths), uint8_t(0));
            for (int i = 0; i < n_literals + n_distances;) {
                int symbol = codes.Next(bits);
                if (symbol < 0)
                    return false;
                if (symbol < 16) {
                    lengths[i++] = uint8_t(symbol);
                    continue;
                }
                uint8_t value = 0;
                int times = 0;
                if (symbol == 16) {
                    if (i == 0)
                        return false;
                    value = lengths[i - 1];
                    times = 3 + int(bits.Take(2));
                } else {
                    times = symbol == 17 ? 3 + int(bits.Take(3)) : 11 + int(bits.Take(7));
                }
                if (bits.bad || i + times > n_literals + n_distances)
                    return false;
                while (times--)
                    lengths[i++] = value;
            }
            if (!lengths[256] || !literals.Make(lengths, n_literals, false) || !distances.Make(lengths + n_literals, n_distances, false))
                return false;
        }
        for (;;) {
            int symbol = literals.Next(bits);
            if (symbol < 0)
                return false;
            if (symbol < 256) {
                if (written == out.size())
                    return false;
                out[written++] = uint8_t(symbol);
                continue;
            }
            if (symbol == 256)
                break;
            symbol -= 257;
            if (symbol >= 29)
                return false;
            size_t length = length_base[symbol] + bits.Take(length_extra[symbol]);
            int reach = distances.Next(bits);
            if (reach < 0 || reach >= 30)
                return false;
            size_t distance = distance_base[reach] + bits.Take(distance_extra[reach]);
            if (bits.bad || distance > written || out.size() - written < length)
                return false;
            for (size_t i = 0; i < length; i++, written++)
                out[written] = out[written - distance];
        }
    }
    return written == out.size();
}

namespace {

/// A file name that means the same everywhere and only a file in this folder: letters, digits,
/// spaces and ".-_", not starting or ending with a dot or space, and none of DOS's devices
bool SafeName(const std::string& name)
{
    if (name.empty() || name.size() > 100 || name.front() == '.' || name.front() == ' ' || name.back() == '.' || name.back() == ' ')
        return false;
    for (char c : name)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_' || c == ' '))
            return false;
    std::string stem = name.substr(0, name.find('.'));
    stem.erase(stem.find_last_not_of(' ') + 1);
    for (const char* device : { "CON", "PRN", "AUX", "NUL" })
        if (_stricmp(stem.c_str(), device) == 0)
            return false;
    return !(stem.size() == 4 && (_strnicmp(stem.c_str(), "COM", 3) == 0 || _strnicmp(stem.c_str(), "LPT", 3) == 0) && stem[3] >= '0'
             && stem[3] <= '9');
}

} // namespace

std::vector<Unpacked> ReadZip(const std::vector<uint8_t>& zip)
{
    auto u16 = [&](size_t at) { return uint32_t(zip[at] | (zip[at + 1] << 8)); };
    auto u32 = [&](size_t at) { return u16(at) | (u16(at + 2) << 16); };
    constexpr size_t end_size = 22, entry_size = 46, local_size = 30;
    constexpr uint64_t most_data = 4 * max_package;
    if (zip.size() < end_size || zip.size() > max_package)
        return {};
    // The end record: the last one whose comment ends the file
    size_t end = 0;
    for (size_t back = 0; back <= std::min<size_t>(zip.size() - end_size, 0xFFFF) && !end; back++) {
        size_t at = zip.size() - end_size - back;
        if (u32(at) == 0x06054B50 && u16(at + 20) == back)
            end = at;
    }
    if (!end || u16(end + 4) || u16(end + 6) || u16(end + 8) != u16(end + 10))
        return {};
    size_t count = u16(end + 10), size = u32(end + 12), at = u32(end + 16);
    if (!count || count > 200 || size > end || at > end - size)
        return {};
    size_t directory_end = at + size;

    std::vector<Unpacked> files;
    uint64_t all = 0;
    for (size_t i = 0; i < count; i++) {
        if (directory_end - at < entry_size || u32(at) != 0x02014B50)
            return {};
        uint32_t flags = u16(at + 8), method = u16(at + 10), crc = u32(at + 16), packed = u32(at + 20), full = u32(at + 24);
        size_t name_size = u16(at + 28), extra = u16(at + 30), comment = u16(at + 32), local = u32(at + 42);
        // A symbolic link, as Unix tools store it (the high half of the outside attributes)
        bool link = (u32(at + 38) >> 28) == 0xA && u16(at + 4) >> 8 == 3;
        if (directory_end - at - entry_size < name_size + extra + comment)
            return {};
        Unpacked file;
        file.name.assign(zip.begin() + ptrdiff_t(at + entry_size), zip.begin() + ptrdiff_t(at + entry_size + name_size));
        at += entry_size + name_size + extra + comment;
        if ((flags & 0x2041) || (method != 0 && method != 8) || link || !SafeName(file.name)) // (encrypted, in one way or another)
            return {};
        for (const auto& other : files)
            if (_stricmp(other.name.c_str(), file.name.c_str()) == 0)
                return {};
        all += full;
        if (all > most_data)
            return {};
        // The file's own header in front of its data: the same name, or the two disagree on what it is
        size_t data_end = end;
        if (local > data_end || data_end - local < local_size || u32(local) != 0x04034B50 || u16(local + 26) != name_size)
            return {};
        size_t data = local + local_size;
        size_t skip = name_size + u16(local + 28);
        if (data_end - data < skip || !std::equal(file.name.begin(), file.name.end(), zip.begin() + ptrdiff_t(data)))
            return {};
        data += skip;
        if (data_end - data < packed || (method == 0 && packed != full))
            return {};
        // DEFLATE makes a file at most about 1032 times smaller: anything beyond is a lie about its size
        if (method == 8 && uint64_t(full) > uint64_t(packed) * 1040 + 64)
            return {};
        file.data.resize(full);
        if (method == 0)
            std::copy_n(zip.begin() + ptrdiff_t(data), full, file.data.begin());
        else if (!Inflate(zip.data() + data, packed, file.data))
            return {};
        if (Crc32(file.data.data(), file.data.size()) != crc)
            return {};
        files.push_back(std::move(file));
    }
    if (at != directory_end)
        return {};
    return files;
}

//---------------------------------------------------------------------------------------------
// Putting the files in place

Problem CanReplaceIn(const std::wstring& folder)
{
    std::wstring trial = folder + L"\\Lightswitch-update-test";
    if (!CreateDirectoryW(trial.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return { Error::ReadOnly, GetLastError() };
    bool removed = RemoveDirectoryW(trial.c_str()) != 0;
    return removed ? Problem {} : Problem { Error::ReadOnly, GetLastError() };
}

Swap::Swap(std::wstring folder_)
    : folder(std::move(folder_))
    , fresh(folder + L"\\" + swap_folder + L"\\new")
    , old(folder + L"\\" + swap_folder + L"\\old")
{
}

Problem Swap::Do(const std::vector<Unpacked>& files, const std::string& last,
                 const std::function<Problem(const std::wstring& path)>& check)
{
    if (std::none_of(files.begin(), files.end(), [&](const Unpacked& f) { return f.name == last; }))
        return { Error::Archive };
    if (!Recover(folder))
        return { Error::InUse, ERROR_SHARING_VIOLATION };
    std::wstring both = folder + L"\\" + swap_folder;
    for (const std::wstring& make : { both, old, fresh })
        if (!CreateDirectoryW(make.c_str(), nullptr)) {
            DWORD error = GetLastError();
            Recover(folder);
            return { Error::ReadOnly, error };
        }

    // All of the new files are on the disk before anything changes
    std::vector<std::wstring> names;
    for (const Unpacked& f : files) {
        Writer writer(fresh + L"\\" + Wide(f.name));
        if (!writer.Add(f.data.data(), f.data.size()) || !writer.Finish()) {
            DWORD error = GetLastError();
            Recover(folder);
            return { Error::Disk, error };
        }
        if (f.name != last)
            names.push_back(Wide(f.name));
    }
    names.push_back(Wide(last));
    for (const std::wstring& name : names) {
        const wchar_t* end = name.size() > 4 ? name.c_str() + name.size() - 4 : L"";
        const bool code = name == names.back() || _wcsicmp(end, L".exe") == 0 || _wcsicmp(end, L".dll") == 0;
        if (!check || !code)
            continue;
        if (Problem refused = check(fresh + L"\\" + name)) {
            Recover(folder);
            return refused;
        }
    }

    for (const std::wstring& name : names) {
        std::wstring here = folder + L"\\" + name, waiting = fresh + L"\\" + name;
        bool there = Exists(here);
        if (there ? !Replace(waiting, here, old + L"\\" + name) : !Rename(waiting, here)) {
            DWORD error = GetLastError();
            Undo();
            return { Error::InUse, error };
        }
        if (there)
            kept.push_back(name);
        done.push_back(name);
    }
    return {};
}

bool Swap::Undo()
{
    bool whole = true;
    // The old files back in the place of the new ones, the program first; what had none goes
    for (auto name = done.rbegin(); name != done.rend(); ++name) {
        std::wstring here = folder + L"\\" + *name, waiting = fresh + L"\\" + *name;
        bool had = std::find(kept.begin(), kept.end(), *name) != kept.end();
        whole &= had ? Replace(old + L"\\" + *name, here, waiting) : Rename(here, waiting);
    }
    done.clear();
    kept.clear();
    if (whole)
        Recover(folder);
    return whole;
}

bool LeftOver(const std::wstring& folder) { return Exists(folder + L"\\" + swap_folder); }

bool Recover(const std::wstring& folder)
{
    std::wstring both = folder + L"\\" + swap_folder, fresh = both + L"\\new", old = both + L"\\old";
    if (!Exists(both))
        return true;
    if (!IsPlainFolder(both) || (Exists(fresh) && !IsPlainFolder(fresh)) || (Exists(old) && !IsPlainFolder(old)))
        return false;
    // Files still waiting: the update was cut off, and what it had moved away goes back. The program
    // goes last there, so with none waiting it got through, and the old files have had their use.
    if (!Entries(fresh).empty()) {
        bool whole = true;
        for (const Entry& e : Entries(old)) {
            std::wstring here = folder + L"\\" + e.name, waiting = fresh + L"\\" + e.name, kept = old + L"\\" + e.name;
            if (!Exists(here)) {
                whole &= Rename(kept, here);
                continue;
            }
            // (cut off between a file's second name and its replacing: the two are one file. Either
            // the old one hasn't been replaced yet, or the new one was about to be)
            if (SameFile(here, kept))
                continue;
            if (Exists(waiting) && SameFile(here, waiting))
                DeleteFileW(waiting.c_str());
            if (!Exists(waiting))
                whole &= Replace(kept, here, waiting);
        }
        if (!whole)
            return false;
    }
    bool gone = RemoveFolder(fresh);
    gone &= RemoveFolder(old);
    return RemoveDirectoryW(both.c_str()) && gone;
}

} // namespace update
