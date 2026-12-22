// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Log.hpp"

#include "../Scrub.hpp"
#include "WinSdk.h"

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <locale.h>
#include <mutex>
#include <vector>

namespace hdrlog {

static std::mutex log_mutex;

// Guarded by log_mutex
static FILE* file = nullptr;
static bool tried = false;
static unsigned lines = 0;
static int day = 0; ///< the date of the last line, as yyyymmdd (0: none written yet)
static bool tray = false; ///< this copy is the tray program (BeginTray)

static std::wstring EnvPath(const wchar_t* name)
{
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH);
    return (n > 0 && n < MAX_PATH) ? std::wstring(buf) : std::wstring();
}

std::wstring Folder()
{
    std::wstring dir = EnvPath(L"LOCALAPPDATA");
    return (dir.empty() ? std::wstring(L".") : dir) + L"\\Lightswitch";
}

std::wstring Path()
{
    return Folder() + L"\\Lightswitch.log";
}

FILE* OpenUserFile(const std::wstring& base, const std::wstring& relative_path, bool truncate)
{
    if (base.empty() || relative_path.empty())
        return nullptr;
    DWORD base_attr = GetFileAttributesW(base.c_str());
    if (base_attr == INVALID_FILE_ATTRIBUTES || !(base_attr & FILE_ATTRIBUTE_DIRECTORY))
        return nullptr;
    // Each folder below the base: made if missing, and none of them a junction or link
    std::wstring path = base;
    size_t start = 0;
    for (;;) {
        size_t slash = relative_path.find(L'\\', start);
        if (slash == std::wstring::npos)
            break;
        std::wstring part = relative_path.substr(start, slash - start);
        start = slash + 1;
        if (part.empty() || part == L"." || part == L"..")
            return nullptr;
        path += L"\\" + part;
        DWORD attr = GetFileAttributesW(path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) {
            CreateDirectoryW(path.c_str(), nullptr);
            attr = GetFileAttributesW(path.c_str());
        }
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT))
            return nullptr;
    }
    std::wstring name = relative_path.substr(start);
    if (name.empty() || name == L"." || name == L"..")
        return nullptr;
    path += L"\\" + name;
    // Opened without following a link; checked before anything is written or truncated
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return nullptr;
    BY_HANDLE_FILE_INFORMATION fi {};
    bool ok = GetFileInformationByHandle(h, &fi) && !(fi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))
        && fi.nNumberOfLinks == 1;
    // Where the file really ends up is not compared with the path asked for: Windows redirects
    // a packaged program's (and its children's) writes under AppData into the package's own
    // folder, and this program holds no more rights than the user whose folder this is
    if (!ok) {
        CloseHandle(h);
        return nullptr;
    }
    if (truncate) {
        LARGE_INTEGER zero {};
        SetFilePointerEx(h, zero, nullptr, FILE_BEGIN);
        SetEndOfFile(h);
    }
    int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h), _O_APPEND | _O_TEXT);
    if (fd < 0) {
        CloseHandle(h);
        return nullptr;
    }
    FILE* f = _wfdopen(fd, L"a");
    if (!f)
        _close(fd);
    return f;
}

/// Bigger than this and a log starts over (checked at the start and every 1000 lines)
static constexpr long long max_log_bytes = 2 * 1024 * 1024;

static bool TooBig(FILE* f)
{
    if (!f)
        return false;
    fflush(f);
    return _filelengthi64(_fileno(f)) > max_log_bytes;
}

static void StartOver(FILE* f)
{
    fflush(f);
    _chsize_s(_fileno(f), 0);
    rewind(f);
}

/// Opens the file the first time it is needed (under log_mutex)
static void Open()
{
    if (tried)
        return;
    tried = true;
    file = OpenUserFile(EnvPath(L"LOCALAPPDATA"), L"Lightswitch\\Lightswitch.log", false);
}

void BeginTray()
{
    std::lock_guard lock(log_mutex);
    Open();
    tray = true;
    if (TooBig(file))
        StartOver(file);
    if (file) {
        fprintf(file, "\n===== Lightswitch started (pid %lu) =====\n", GetCurrentProcessId());
        fflush(file);
    }
}

void BeginRun(const char* what)
{
    std::lock_guard lock(log_mutex);
    Open();
    if (file) {
        fprintf(file, "\n===== Lightswitch %s (pid %lu) =====\n", what, GetCurrentProcessId());
        fflush(file);
    }
}

/// A UTF-8 locale for formatting log lines only: the process's own locale stays "C", which
/// would put a wide string's characters out as single bytes or refuse them. Made once, kept.
static _locale_t Utf8()
{
    static const _locale_t utf8 = _create_locale(LC_CTYPE, ".UTF8");
    return utf8;
}

int VFormat(char* buf, size_t size, const char* format, va_list args)
{
    if (!buf || size == 0)
        return -1;
    // errno tells a character that can't be written (EILSEQ) from a line that was only cut
    errno = 0;
    int n = Utf8() ? _vsnprintf_s_l(buf, size, _TRUNCATE, format, Utf8(), args) : vsnprintf(buf, size, format, args);
    if (n < 0 && errno == EILSEQ)
        snprintf(buf, size, "(this line could not be formatted)");
    return n;
}

void Write(const char* format, ...)
{
    // A line written from inside Write (the scrubber, or anything it calls, logging one day)
    // would wait on the mutex this thread already holds: such a line is dropped instead
    static thread_local bool writing = false;
    if (writing)
        return;
    writing = true;
    struct Done
    {
        ~Done() { writing = false; }
    } done;
    std::lock_guard lock(log_mutex);
    Open();
    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[2048];
    int len = snprintf(line, sizeof(line), "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    if (!tray)
        len += snprintf(line + len, sizeof(line) - len, "[pid %lu] ", GetCurrentProcessId());
    va_list args;
    va_start(args, format);
    VFormat(line + len, sizeof(line) - len, format, args);
    va_end(args);
    // One line per entry, whatever a device or a server put in a name: control characters
    // (line breaks among them) become '?'
    for (char* c = line; *c; c++)
        if ((static_cast<unsigned char>(*c) < 0x20 && *c != '\t') || *c == 0x7F)
            *c = '?';
    // Users are asked to attach this log to public issues: every line goes through the same
    // filter as the self-test report (account SID, MACs, serials, user, PC and profile paths),
    // so nothing has to be remembered at each Write
    // (never destroyed: a thread left behind may still write while the program ends)
    static const scrub::Context& context = *new scrub::Context(scrub::FromSystem());
    std::string clean = scrub::Line(line, context);
    // A tray program runs for weeks: the size is checked as it goes, not only at the start.
    // Only the tray starts the file over: another copy could cut it while the tray writes.
    bool check = tray && ++lines % 1000 == 0;
    if (file) {
        if (check && TooBig(file)) {
            StartOver(file);
            fputs("(log started over: it had grown past 2 MB)\n", file);
            day = 0;
        }
        // The lines carry the time only: the date goes on a line of its own before the first
        // line, and again whenever the day has changed (a tray program runs for weeks)
        if (int today = t.wYear * 10000 + t.wMonth * 100 + t.wDay; today != day) {
            day = today;
            fprintf(file, "----- %04d-%02d-%02d -----\n", t.wYear, t.wMonth, t.wDay);
        }
        fputs(clean.c_str(), file);
        fputc('\n', file);
        fflush(file);
    }
}

} // namespace hdrlog
