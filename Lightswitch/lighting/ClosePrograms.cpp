// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "ClosePrograms.hpp"

#include "WinSdk.h"
#include "Environment.hpp"
#include "Log.hpp"
#include "../Lang.hpp"
#include "../ShellRun.hpp"

#include <shlobj.h>
#include <wtsapi32.h>

#include <algorithm>
#include <set>

namespace close_programs {

using vendor_programs::Kind;
using vendor_programs::Program;

bool Plan::NeedsAdmin() const
{
    for (const auto& i : items)
        if (i.needs_admin)
            return true;
    return false;
}

/// "a", "a and b", "a, b and c"; `english`: for the log
static std::wstring Join(const std::vector<std::wstring>& names, bool english = false)
{
    std::wstring text;
    for (size_t i = 0; i < names.size(); i++) {
        if (i > 0 && i + 1 == names.size()) {
            const wchar_t* two = TLater(L"%1 and %2"); // lang: the end of a list of names: "a and b", "a, b and c"
            text = lang::Fill(english ? two : T(two), { text, names[i] });
        } else {
            text += (i == 0 ? L"" : english ? L", " : T(L", ")) + names[i];
        }
    }
    return text;
}

/// Each name once, in the order first seen
static std::vector<std::wstring> Once(const std::vector<std::wstring>& names)
{
    std::vector<std::wstring> once;
    for (const auto& n : names)
        if (std::find(once.begin(), once.end(), n) == once.end())
            once.push_back(n);
    return once;
}

std::wstring Plan::Programs(bool english) const
{
    std::vector<std::wstring> names;
    for (const auto& i : items)
        names.push_back(vendor_programs::Table()[i.program].name);
    return Join(Once(names), english);
}

namespace {

std::wstring KnownFolder(vendor_programs::Home home)
{
    if (home == vendor_programs::Home::None)
        return {};
    PWSTR base = nullptr;
    const KNOWNFOLDERID& id = home == vendor_programs::Home::ProgramFiles ? FOLDERID_ProgramFiles : FOLDERID_LocalAppData;
    std::wstring folder;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &base)) && base)
        folder = base;
    CoTaskMemFree(base);
    return folder;
}

/// The folder a program is installed in, by this PC's own known folders (empty: not known), or
/// `sub` there
std::wstring HomeFolder(const Host& host, const Program& program, const wchar_t* sub = nullptr)
{
    std::wstring base = program.home ? host.folder(program.home_base) : std::wstring();
    return base.empty() ? base : base + L"\\" + (sub ? sub : program.home);
}

std::wstring FileName(const std::wstring& path)
{
    size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

/// A process's full file path, for checking that a process id still is what was found
std::wstring ImagePath(HANDLE process)
{
    wchar_t path[MAX_PATH * 2] = {};
    DWORD size = DWORD(std::size(path));
    if (!QueryFullProcessImageNameW(process, 0, path, &size))
        return {};
    return std::wstring(path, size);
}

/// The process runs as another account than this one, as far as Windows says without opening
/// it (it gives no account for a process this one may not look into: that is not counted)
bool OtherAccount(DWORD pid)
{
    bool other = false;
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    alignas(TOKEN_USER) BYTE user[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)] = {};
    DWORD size = 0;
    bool have = GetTokenInformation(token, TokenUser, user, sizeof(user), &size);
    CloseHandle(token);
    if (!have)
        return false;
    PSID own = reinterpret_cast<TOKEN_USER*>(user)->User.Sid;
    WTS_PROCESS_INFOW* list = nullptr;
    DWORD count = 0;
    if (WTSEnumerateProcessesW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &list, &count)) {
        for (DWORD i = 0; i < count; i++)
            if (list[i].ProcessId == pid && list[i].pUserSid)
                other = !EqualSid(list[i].pUserSid, own);
        WTSFreeMemory(list);
    }
    return other;
}

/// The signed-in account is an administrator: one whose rights UAC holds back (the prompt asks
/// only for a yes), or one already running with them
bool AdminUser()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return true; // (not known: the prompt says what it needs)
    TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
    DWORD size = 0;
    bool known = GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &size);
    CloseHandle(token);
    if (known && type != TokenElevationTypeDefault)
        return true; // (Limited: an administrator with UAC; Full: elevated)
    // Not split by UAC: an administrator only when the Administrators group is in force
    BYTE sid[SECURITY_MAX_SID_SIZE] = {};
    DWORD sid_size = sizeof(sid);
    BOOL member = FALSE;
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, sid, &sid_size) || !CheckTokenMembership(nullptr, sid, &member))
        return true;
    return member != FALSE;
}

/// What a window's process found earlier is now
enum class Now
{
    Gone,     ///< it has ended (or its id belongs to some other program by now)
    Mine,     ///< it is the program's, and this account can end it
    Elevated, ///< it is the program's, and runs with administrator rights
    NotIt,    ///< its id is a process that isn't the program's: another file, folder, session or account
};

/**
 * Looks at the process `f` found: still that pid, the table's file in the program's own install
 * folder, in this session, not another account's. When it is Mine and `handle` is given, a
 * handle that can wait for it and end it is left there.
 */
Now Check(const Host& host, const Program& program, const vendor_programs::Found& f, HANDLE* handle = nullptr)
{
    bool can_end = true;
    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, f.pid);
    if (!h && GetLastError() == ERROR_ACCESS_DENIED) {
        can_end = false; // (a program with more rights than this one: it can only be looked at)
        h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, f.pid);
    }
    if (!h)
        return GetLastError() == ERROR_INVALID_PARAMETER ? Now::Gone : Now::NotIt;
    DWORD code = 0, own = 0, session = ~0u;
    Now now = Now::NotIt;
    if (GetExitCodeProcess(h, &code) && code != STILL_ACTIVE) {
        now = Now::Gone;
    } else {
        std::wstring path = ImagePath(h);
        bool it = !path.empty() && _wcsicmp(FileName(path).c_str(), f.name.c_str()) == 0
            && vendor_programs::InFolder(path, HomeFolder(host, program)) && ProcessIdToSessionId(GetCurrentProcessId(), &own)
            && ProcessIdToSessionId(f.pid, &session) && session == own && !OtherAccount(f.pid);
        now = !it ? Now::NotIt : can_end ? Now::Mine : Now::Elevated;
    }
    if (now == Now::Mine && handle)
        *handle = h;
    else
        CloseHandle(h);
    return now;
}

ServiceNow LookAtService(const wchar_t* name)
{
    ServiceNow now;
    if (SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {
        if (SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_QUERY_STATUS)) {
            SERVICE_STATUS_PROCESS status {};
            DWORD size = 0;
            if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&status), sizeof(status), &size)) {
                now.running = status.dwCurrentState != 0 && status.dwCurrentState != SERVICE_STOPPED;
                now.pid = status.dwProcessId;
            }
            CloseServiceHandle(svc);
        }
        if (SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_QUERY_CONFIG)) {
            DWORD needed = 0;
            QueryServiceConfigW(svc, nullptr, 0, &needed);
            std::vector<BYTE> buf(needed);
            auto* config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buf.data());
            if (needed && QueryServiceConfigW(svc, config, needed, &needed) && config->lpBinaryPathName)
                now.command = config->lpBinaryPathName;
            CloseServiceHandle(svc);
        }
        CloseServiceHandle(scm);
    }
    return now;
}

/// The service is the program's: Windows starts it from the table's file in the program's own
/// install folder (read from the service's configuration)
bool ServiceFits(const Host& host, const Program& program, const vendor_programs::Service& s, const ServiceNow& now)
{
    std::wstring path = now.command;
    if (!s.image || path.empty())
        return false;
    // (the file, without the quotes and any arguments after them)
    if (path.front() == L'"')
        path = path.substr(0, path.find(L'"', 1) + 1);
    std::wstring file = FileName(path);
    if (!file.empty() && file.back() == L'"')
        file.pop_back();
    return vendor_programs::InFolder(path, HomeFolder(host, program, s.home)) && _wcsicmp(file.c_str(), s.image) == 0;
}

/// Asks the process's top-level windows to close (a program in the notification area has a
/// hidden one: it is asked too)
struct Posted
{
    DWORD pid;
    int count = 0;
};

BOOL CALLBACK CloseWindowsOf(HWND hwnd, LPARAM lparam)
{
    auto* p = reinterpret_cast<Posted*>(lparam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == p->pid && !GetWindow(hwnd, GW_OWNER) && PostMessageW(hwnd, WM_CLOSE, 0, 0))
        p->count++;
    return TRUE;
}

} // namespace

const Host& ThisPc()
{
    static const Host host {
        [] { return environment::FindVendorApps(); },
        [] { return environment::RunningProcesses(); },
        KnownFolder,
        LookAtService,
        [](const std::wstring& exe, const std::wstring& params, const std::wstring& dir, unsigned long& error) {
            unsigned long code = ~0ul;
            return shell_run::RunElevated(exe, params, dir, true, true, 60000, &code, &error);
        },
    };
    return host;
}

Plan Make(const std::set<size_t>& programs, const Host& host)
{
    Plan plan;
    plan.admin_user = AdminUser();
    const auto& table = vendor_programs::Table();
    for (const auto& app : host.apps()) {
        if (!app.closable || !programs.count(app.program))
            continue;
        const Program& program = table[app.program];
        for (const auto& f : app.found) {
            // (a window found by a part of its name has no table name to check it by)
            if (f.kind == Kind::Window && f.index == SIZE_MAX)
                continue;
            Item item;
            item.program = app.program;
            item.found = f;
            if (f.kind == Kind::Service) {
                const auto& s = program.services[f.index];
                if (!ServiceFits(host, program, s, host.service(s.name))) {
                    hdrlog::Write("Close: the service %ls is not started from %ls's own folder; left alone", s.name,
                                  program.name);
                    continue;
                }
                item.needs_admin = true;
            } else {
                Now now = Check(host, program, f);
                if (now == Now::NotIt)
                    hdrlog::Write("Close: %ls (pid %lu) is not %ls's own file; left alone", f.name.c_str(),
                                  static_cast<unsigned long>(f.pid), program.name);
                if (now == Now::Gone || now == Now::NotIt)
                    continue;
                item.needs_admin = now == Now::Elevated;
            }
            plan.items.push_back(std::move(item));
        }
    }
    return plan;
}

std::wstring ConfirmText(const Plan& plan)
{
    const auto& table = vendor_programs::Table();
    std::wstring list = std::wstring(T(L"Lightswitch will close:")) /* lang: a list follows, one name a line */ + L"\n";
    std::set<size_t> programs;
    std::set<std::wstring> listed;
    int services = 0;
    bool windows = false, elevated_window = false;
    for (const auto& i : plan.items) {
        bool service = i.found.kind == Kind::Service;
        windows |= !service;
        elevated_window |= !service && i.needs_admin;
        programs.insert(i.program);
        // (several processes of one program file are one line)
        if (!listed.insert(i.found.name).second)
            continue;
        services += service;
        list += L"\n    "
            + (service             ? lang::Fill(T(L"%1 (background service)"), { i.found.name })
                   : i.needs_admin ? lang::Fill(T(L"%1 (runs with administrator rights)"), { i.found.name })
                                   : i.found.name);
    }
    std::vector<std::wstring> paragraphs = { list };

    // What else stops, for a program that does more than light
    std::wstring also;
    for (size_t p : programs)
        if (table[p].also)
            also += (also.empty() ? L"" : L"\n") + std::wstring(T(table[p].also));
    if (!also.empty())
        paragraphs.push_back(also);

    std::wstring how;
    if (windows)
        how = T(L"Each program is asked to close and is ended after 5 seconds if it's still open. Unsaved work in it is lost.");
    if (services)
        how += std::wstring(how.empty() ? L"" : L" ")
            + T(L"Each background service is stopped and is ended if it's still running after 3 seconds.");
    paragraphs.push_back(how);

    if (plan.NeedsAdmin()) {
        // (said of what is in the list: services, a program with those rights, or both)
        std::wstring what = !services   ? T(L"Closing a program that runs as administrator needs administrator rights.")
            : elevated_window           ? T(L"Stopping the background services and closing a program that runs as administrator "
                                            L"need administrator rights.")
            : services == 1             ? T(L"Stopping the background service needs administrator rights.")
                                        : T(L"Stopping the background services needs administrator rights.");
        paragraphs.push_back(what + L" "
                             + (plan.admin_user ? T(L"Windows will ask once.") // lang: for administrator rights
                                                : T(L"This account isn't an administrator, so Windows will ask for an "
                                                    L"administrator's password. Without it, what needs those rights "
                                                    L"keeps running; the rest is closed all the same.")));
    }

    std::wstring back = T(L"Nothing is uninstalled or permanently disabled.");
    if (services)
        // lang: "Startup type" and "Manual" are Windows' own words in its Services window
        back += std::wstring(L" ") + T(L"Services start again when Windows restarts. To stop one starting, set its Startup type to Manual in "
                                       L"Windows Services.");
    if (windows)
        back += std::wstring(L" ") + T(L"Closed programs stay closed until you open them again.");
    paragraphs.push_back(back);

    std::wstring text;
    for (const auto& p : paragraphs)
        text += (text.empty() ? L"" : L"\n\n") + p;
    return text;
}

std::wstring Run(const Plan& plan, const std::function<bool(unsigned ms)>& wait, const Host& host)
{
    const auto& table = vendor_programs::Table();
    // Named as the user knows them: a window by its program's name, a service by the name
    // Windows' Services list shows
    auto label = [&table](const Item& i) {
        return i.found.kind == Kind::Service ? i.found.name : std::wstring(table[i.program].name);
    };
    // (kept: the elevated step did not close it; failed: it could not be closed otherwise)
    std::vector<const Item*> closed, kept, failed, not_stopped, came_back;

    // 1. Windows this account can end: asked to close, ended after 5 s
    struct Open
    {
        const Item* item;
        HANDLE process;
    };
    std::vector<Open> open;
    std::vector<const Item*> elevated;
    for (const auto& i : plan.items) {
        if (i.found.kind != Kind::Window)
            continue;
        HANDLE h = nullptr;
        Now now = Check(host, table[i.program], i.found, &h);
        if (now == Now::Gone || now == Now::NotIt) {
            closed.push_back(&i); // (the one found has gone: its id may belong to another program by now)
        } else if (now == Now::Elevated) {
            elevated.push_back(&i);
        } else {
            Posted posted { i.found.pid };
            EnumWindows(CloseWindowsOf, reinterpret_cast<LPARAM>(&posted));
            hdrlog::Write("Close: asked %ls (pid %lu) to close (%d windows)", i.found.name.c_str(),
                          static_cast<unsigned long>(i.found.pid), posted.count);
            open.push_back({ &i, h });
        }
    }
    bool quitting = false;
    for (unsigned waited = 0; waited < 5000 && !open.empty(); waited += 100) {
        bool all = true;
        for (const auto& o : open)
            all &= WaitForSingleObject(o.process, 0) == WAIT_OBJECT_0;
        if (all)
            break;
        if (!wait(100)) {
            quitting = true;
            break;
        }
    }
    for (const auto& o : open) {
        const auto& name = o.item->found.name;
        if (WaitForSingleObject(o.process, 0) == WAIT_OBJECT_0) {
            hdrlog::Write("Close: %ls closed", name.c_str());
            closed.push_back(o.item);
        } else if (quitting) {
            // (asked to close, perhaps showing a question about unsaved work: not ended for that)
            hdrlog::Write("Close: %ls has not closed yet; left as it is, as Lightswitch is quitting", name.c_str());
        } else if (TerminateProcess(o.process, 1)) {
            hdrlog::Write("Close: %ls did not close in 5 s; ended", name.c_str());
            closed.push_back(o.item);
        } else {
            hdrlog::Write("Close: %ls did not close in 5 s and could not be ended", name.c_str());
            failed.push_back(o.item);
        }
        CloseHandle(o.process);
    }
    if (quitting) {
        const wchar_t* said = TLater(L"Lightswitch quit before the programs were closed.");
        hdrlog::Write("Close: %ls", said);
        return T(said);
    }

    // 2. Services, and windows with administrator rights: one prompt, Windows' own tools. Only
    //    what still runs, and still is what was found, is handed to it.
    std::vector<vendor_programs::Ref> elevated_windows, services;
    std::vector<const Item*> elevated_items;
    for (const Item* i : elevated)
        elevated_items.push_back(i);
    for (const auto& i : plan.items) {
        if (i.found.kind != Kind::Service)
            continue;
        const Program& program = table[i.program];
        const auto& s = program.services[i.found.index];
        ServiceNow now = host.service(s.name);
        if (!now.running) {
            closed.push_back(&i); // (stopped since it was listed)
        } else if (!ServiceFits(host, program, s, now)) {
            hdrlog::Write("Close: the service %ls is not started from %ls's own folder any more; left alone", s.name, program.name);
            failed.push_back(&i);
        } else {
            services.push_back({ i.program, i.found.index, now.pid });
            elevated_items.push_back(&i);
        }
    }
    enum class Asked
    {
        Nothing, Done, Refused, Failed, TimedOut, NoCommand
    } asked = Asked::Nothing;
    unsigned long start_error = 0;
    if (!elevated_items.empty()) {
        for (const Item* i : elevated)
            elevated_windows.push_back({ i->program, i->found.index, i->found.pid });
        wchar_t sys[MAX_PATH] = {};
        UINT n = GetSystemDirectoryW(sys, MAX_PATH);
        std::wstring dir = n && n < MAX_PATH ? std::wstring(sys, n) : std::wstring();
        DWORD session = 0;
        ProcessIdToSessionId(GetCurrentProcessId(), &session);
        std::wstring params = vendor_programs::StopCommand(dir, elevated_windows, services, session);
        if (params.empty()) {
            asked = Asked::NoCommand;
        } else {
            hdrlog::Write("Close: asking for administrator rights to stop %zu services and close %zu programs", services.size(),
                          elevated_windows.size());
            bool finished = host.elevated(dir + L"\\cmd.exe", params, dir, start_error);
            asked = finished               ? Asked::Done
                : start_error == ERROR_CANCELLED ? Asked::Refused
                : start_error                ? Asked::Failed
                                             : Asked::TimedOut;
            hdrlog::Write("Close: the elevated step %s (error %lu)",
                          asked == Asked::Done      ? "finished"
                          : asked == Asked::Refused ? "was refused at Windows' prompt"
                          : asked == Asked::Failed  ? "could not be started"
                                                    : "did not finish within a minute",
                          start_error);
        }
        for (const Item* i : elevated_items) {
            bool gone;
            if (i->found.kind == Kind::Window) {
                Now now = Check(host, table[i->program], i->found);
                gone = now == Now::Gone || now == Now::NotIt;
            } else {
                const wchar_t* name = table[i->program].services[i->found.index].name;
                gone = !host.service(name).running;
                hdrlog::Write("Close: %ls is %s", name, gone ? "stopped" : "still running");
            }
            if (gone)
                closed.push_back(i);
            else if (asked == Asked::Done && i->found.kind == Kind::Service)
                not_stopped.push_back(i);
            else if (asked == Asked::NoCommand || asked == Asked::Done)
                failed.push_back(i);
            else
                kept.push_back(i);
        }
    }

    // 3. Whether anything starts again by itself (a watcher, Windows' recovery, a program's own
    //    restarter): looked at for 10 s when something was closed, and said, not fought
    for (unsigned waited = 0; !closed.empty() && waited < 10000 && wait(1000); waited += 1000) {}
    std::vector<vendor_programs::Process> processes = host.processes();
    for (auto it = closed.begin(); it != closed.end();) {
        const Item& i = **it;
        bool back = false;
        if (i.found.kind == Kind::Service) {
            back = host.service(table[i.program].services[i.found.index].name).running;
        } else {
            // (the program's own file: another program's of the same name is none of this)
            for (const auto& p : processes)
                if (p.own_session && _wcsicmp(p.exe.c_str(), i.found.name.c_str()) == 0) {
                    vendor_programs::Found same = i.found;
                    same.pid = p.pid;
                    Now now = Check(host, table[i.program], same);
                    back |= now == Now::Mine || now == Now::Elevated;
                }
        }
        if (back) {
            hdrlog::Write("Close: %ls started again by itself", i.found.name.c_str());
            came_back.push_back(&i);
            it = closed.erase(it);
        } else {
            ++it;
        }
    }

    // The status line: each thing once, by the name the user knows; one or several decided after that
    auto names = [&label](const std::vector<const Item*>& items) {
        std::vector<std::wstring> n;
        for (const Item* i : items)
            n.push_back(label(*i));
        return Once(n);
    };
    auto names_of = [&label](const std::vector<const Item*>& items, Kind kind) {
        std::vector<std::wstring> n;
        for (const Item* i : items)
            if (i->found.kind == kind)
                n.push_back(label(*i));
        return Once(n);
    };
    std::vector<std::wstring> kept_names = names(kept), failed_names = names(failed), back_names = names(came_back),
                              stuck_names = names(not_stopped);
    std::vector<std::wstring> closed_windows = names_of(closed, Kind::Window), stopped = names_of(closed, Kind::Service);
    // (a program counts as closed only when none of its windows came back or kept running)
    for (const auto* other : { &kept_names, &failed_names, &back_names })
        for (const auto& n : *other)
            closed_windows.erase(std::remove(closed_windows.begin(), closed_windows.end(), n), closed_windows.end());
    // (made twice: in English for the log, and as it is shown)
    auto tell = [&](bool english) {
        std::wstring text;
        auto say = [&text](const std::wstring& sentence) { text += (text.empty() ? L"" : L" ") + sentence; };
        // (%1 is how many names, %2 the names, %3 the error)
        auto add = [&](const wchar_t* forms, const std::vector<std::wstring>& who) {
            const long long n = static_cast<long long>(who.size());
            say(lang::Fill((english ? lang::Form(forms, n == 1 ? 0 : 1) : lang::Counted(forms, n)).c_str(),
                           { std::to_wstring(n), Join(who, english), std::to_wstring(start_error) }));
        };
        if (!closed_windows.empty())
            // lang: %2: one or several programs
            add(TLater(L"Closed: %2. It stays closed until you open it again.|Closed: %2. They stay closed until you open them again."),
                closed_windows);
        if (!stopped.empty())
            // lang: %2: one or several Windows services
            add(TLater(L"Stopped until Windows restarts: %2.|Stopped until Windows restarts: %2."), stopped);
        if (!kept_names.empty()) {
            if (asked == Asked::Refused)
                // lang: %2: one or several programs or services
                add(TLater(L"The administrator prompt was declined, so %2 keeps running.|"
                           L"The administrator prompt was declined, so %2 keep running."),
                    kept_names);
            else if (asked == Asked::Failed)
                // lang: %2: one or several programs or services; %3: a number
                add(TLater(L"Couldn't get administrator rights (error %3), so %2 keeps running.|"
                           L"Couldn't get administrator rights (error %3), so %2 keep running."),
                    kept_names);
            else
                // lang: %2: one or several programs or services
                add(TLater(L"The administrator step didn't finish within a minute, and %2 is still running.|"
                           L"The administrator step didn't finish within a minute, and %2 are still running."),
                    kept_names);
        }
        if (!failed_names.empty())
            // lang: %2: one or several programs
            add(TLater(L"%2 could not be closed. See the log for details.|%2 could not be closed. See the log for details."), failed_names);
        if (!stuck_names.empty())
            // lang: %2: one or several Windows services
            add(TLater(L"%2 did not stop. Restart Windows, or stop it in Windows Services.|"
                       L"%2 did not stop. Restart Windows, or stop them in Windows Services."),
                stuck_names);
        if (!back_names.empty())
            // lang: %2: one or several programs or services
            add(TLater(L"%2 started again by itself.|%2 started again by themselves."), back_names);
        if (text.empty()) {
            const wchar_t* nothing = TLater(L"Nothing was left to close.");
            text = english ? nothing : T(nothing);
        }
        return text;
    };
    hdrlog::Write("Close: %ls", tell(true).c_str());
    return tell(false);
}

} // namespace close_programs
