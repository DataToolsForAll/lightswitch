// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "ClosePrograms.hpp"

#include "WinSdk.h"
#include "Environment.hpp"
#include "Log.hpp"
#include "../ShellRun.hpp"

#include <algorithm>
#include <set>

namespace close_programs {

using vendor_programs::Kind;

bool Plan::NeedsAdmin() const
{
    for (const auto& i : items)
        if (i.needs_admin)
            return true;
    return false;
}

std::wstring Plan::Programs() const
{
    std::vector<std::wstring> names;
    for (const auto& i : items) {
        std::wstring n = vendor_programs::Table()[i.program].name;
        if (std::find(names.begin(), names.end(), n) == names.end())
            names.push_back(n);
    }
    std::wstring text;
    for (size_t i = 0; i < names.size(); i++)
        text += (i == 0 ? L"" : i + 1 == names.size() ? L" and " : L", ") + names[i];
    return text;
}

/// The user can end this process (it does not run with administrator rights)
static bool UserCanEnd(uint32_t pid)
{
    HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (!h)
        return false;
    CloseHandle(h);
    return true;
}

Plan Make()
{
    Plan plan;
    for (const auto& app : environment::FindVendorApps()) {
        if (!app.closable)
            continue;
        for (const auto& f : app.found) {
            // (a window found by a part of its name has no table name to give the elevated step)
            if (f.kind == Kind::Window && f.index == SIZE_MAX)
                continue;
            Item item;
            item.program = app.program;
            item.found = f;
            item.needs_admin = f.kind == Kind::Service || !UserCanEnd(f.pid);
            plan.items.push_back(std::move(item));
        }
    }
    return plan;
}

std::wstring ConfirmText(const Plan& plan)
{
    std::wstring text = L"Lightswitch closes:\n";
    std::set<size_t> programs;
    std::set<std::wstring> listed;
    for (const auto& i : plan.items) {
        // (several processes of one program file are one line)
        if (!listed.insert(i.found.name).second)
            continue;
        text += L"\n    " + i.found.name
            + (i.found.kind == Kind::Service ? L" (background service)"
                   : i.needs_admin           ? L" (runs with administrator rights)"
                                             : L"");
        programs.insert(i.program);
    }
    text += L"\n";
    for (size_t p : programs)
        if (const wchar_t* also = vendor_programs::Table()[p].also)
            text += L"\n" + std::wstring(also);
    text += L"\n\nA program is asked to close and is ended if it has not within 5 seconds.";
    if (plan.NeedsAdmin())
        text += L" Closing the background services needs administrator rights: Windows asks once.";
    text += L"\n\nNothing is uninstalled or turned off for good: they start again when Windows restarts. To keep a service from "
            L"starting, set its Startup type to Manual in Windows' Services.";
    return text;
}

namespace {

/// A service's state, by its short name (0: unknown)
DWORD ServiceState(const wchar_t* name)
{
    DWORD state = 0;
    if (SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {
        if (SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_QUERY_STATUS)) {
            SERVICE_STATUS s {};
            if (QueryServiceStatus(svc, &s))
                state = s.dwCurrentState;
            CloseServiceHandle(svc);
        }
        CloseServiceHandle(scm);
    }
    return state;
}

bool Running(DWORD state)
{
    return state != 0 && state != SERVICE_STOPPED;
}

/// The file name of a process, for checking that a process id still is what was found
std::wstring ImageName(HANDLE process)
{
    wchar_t path[MAX_PATH * 2] = {};
    DWORD size = DWORD(std::size(path));
    if (!QueryFullProcessImageNameW(process, 0, path, &size))
        return {};
    std::wstring p(path, size);
    size_t slash = p.find_last_of(L'\\');
    return slash == std::wstring::npos ? p : p.substr(slash + 1);
}

struct Posted
{
    DWORD pid;
    int count = 0;
    bool denied = false;
};

/// Asks the process's top-level windows to close (a program in the notification area has a
/// hidden one: it is asked too)
BOOL CALLBACK CloseWindowsOf(HWND hwnd, LPARAM lparam)
{
    auto* p = reinterpret_cast<Posted*>(lparam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == p->pid && !GetWindow(hwnd, GW_OWNER)) {
        if (PostMessageW(hwnd, WM_CLOSE, 0, 0))
            p->count++;
        else if (GetLastError() == ERROR_ACCESS_DENIED)
            p->denied = true; // (a window of a program with more rights than this one)
    }
    return TRUE;
}

std::wstring List(std::vector<std::wstring> names)
{
    // (several processes of one program file are named once)
    for (size_t i = 0; i < names.size(); i++)
        for (size_t j = names.size(); j-- > i + 1;)
            if (names[j] == names[i])
                names.erase(names.begin() + std::ptrdiff_t(j));
    std::wstring text;
    for (size_t i = 0; i < names.size(); i++)
        text += (i == 0 ? L"" : i + 1 == names.size() ? L" and " : L", ") + names[i];
    return text;
}

} // namespace

std::wstring Run(const Plan& plan, const std::function<bool(unsigned ms)>& wait)
{
    const auto& table = vendor_programs::Table();
    std::vector<std::wstring> closed, refused, not_stopped, came_back;
    std::vector<vendor_programs::Ref> elevated_windows, services;
    std::vector<const Item*> elevated_items;

    // 1. Windows the user can end: asked to close, ended after 5 s
    struct Open
    {
        const Item* item;
        HANDLE process;
    };
    std::vector<Open> open;
    for (const auto& i : plan.items) {
        if (i.found.kind != Kind::Window)
            continue;
        if (!i.needs_admin) {
            HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, i.found.pid);
            if (h && _wcsicmp(ImageName(h).c_str(), i.found.name.c_str()) != 0) {
                CloseHandle(h); // (the id belongs to another program by now: the one found has gone)
                closed.push_back(i.found.name);
                continue;
            }
            if (h) {
                Posted posted { i.found.pid };
                EnumWindows(CloseWindowsOf, reinterpret_cast<LPARAM>(&posted));
                hdrlog::Write("Close: asked %ls (pid %lu) to close (%d windows)", i.found.name.c_str(),
                              static_cast<unsigned long>(i.found.pid), posted.count);
                open.push_back({ &i, h });
                continue;
            }
            if (GetLastError() == ERROR_INVALID_PARAMETER) {
                closed.push_back(i.found.name); // (gone already)
                continue;
            }
        }
        // It runs with administrator rights: the elevated step closes it
        elevated_windows.push_back({ i.program, i.found.index });
        elevated_items.push_back(&i);
    }
    for (unsigned waited = 0; waited < 5000 && !open.empty(); waited += 100) {
        bool all = true;
        for (const auto& o : open)
            all &= WaitForSingleObject(o.process, 0) == WAIT_OBJECT_0;
        if (all || !wait(100))
            break;
    }
    for (const auto& o : open) {
        if (WaitForSingleObject(o.process, 0) == WAIT_OBJECT_0) {
            hdrlog::Write("Close: %ls closed", o.item->found.name.c_str());
        } else {
            bool ended = TerminateProcess(o.process, 1) != FALSE;
            hdrlog::Write("Close: %ls did not close in 5 s; %s", o.item->found.name.c_str(), ended ? "ended" : "could not be ended");
            if (!ended) {
                refused.push_back(o.item->found.name);
                CloseHandle(o.process);
                continue;
            }
        }
        closed.push_back(o.item->found.name);
        CloseHandle(o.process);
    }

    // 2. Services, and windows with administrator rights: one prompt, Windows' own tools
    for (const auto& i : plan.items)
        if (i.found.kind == Kind::Service) {
            services.push_back({ i.program, i.found.index });
            elevated_items.push_back(&i);
        }
    if (!elevated_items.empty()) {
        wchar_t sys[MAX_PATH] = {};
        UINT n = GetSystemDirectoryW(sys, MAX_PATH);
        std::wstring dir = n && n < MAX_PATH ? std::wstring(sys, n) : std::wstring();
        std::wstring params = vendor_programs::StopCommand(dir, elevated_windows, services);
        bool ok = false;
        if (!params.empty()) {
            hdrlog::Write("Close: asking for administrator rights to stop %zu services and close %zu programs", services.size(),
                          elevated_windows.size());
            unsigned long code = ~0ul;
            ok = shell_run::RunElevated(dir + L"\\cmd.exe", params, dir, true, true, 60000, &code);
            hdrlog::Write("Close: the elevated step %s", ok ? "finished" : "was refused or did not finish");
        }
        for (const Item* i : elevated_items) {
            if (i->found.kind == Kind::Window) {
                if (ok)
                    closed.push_back(i->found.name);
                else
                    refused.push_back(i->found.name);
                continue;
            }
            const wchar_t* name = table[i->program].services[i->found.index].name;
            DWORD state = ServiceState(name);
            hdrlog::Write("Close: %ls is %s", name, Running(state) ? "still running" : "stopped");
            if (!Running(state))
                closed.push_back(i->found.name);
            else if (ok)
                not_stopped.push_back(i->found.name);
            else
                refused.push_back(i->found.name);
        }
    }

    // 3. Whether anything starts again by itself (a watcher, Windows' recovery, a program's own
    //    restarter): looked at for 10 s, and said, not fought
    for (unsigned waited = 0; waited < 10000 && wait(1000); waited += 1000) {}
    for (const auto& i : plan.items) {
        if (std::find(closed.begin(), closed.end(), i.found.name) == closed.end())
            continue;
        bool back = false;
        if (i.found.kind == Kind::Service) {
            back = Running(ServiceState(table[i.program].services[i.found.index].name));
        } else {
            for (const auto& p : environment::RunningProcesses())
                back |= p.own_session && _wcsicmp(p.exe.c_str(), i.found.name.c_str()) == 0;
        }
        if (back) {
            hdrlog::Write("Close: %ls started again by itself", i.found.name.c_str());
            came_back.push_back(i.found.name);
            closed.erase(std::find(closed.begin(), closed.end(), i.found.name));
        }
    }

    std::wstring text;
    auto add = [&text](const std::wstring& sentence) { text += (text.empty() ? L"" : L" ") + sentence; };
    if (!closed.empty())
        add(L"Closed until Windows restarts: " + List(closed) + L".");
    if (!refused.empty())
        add(L"Windows' prompt was not answered with Yes, so " + List(refused) + (refused.size() == 1 ? L" runs on." : L" run on."));
    if (!not_stopped.empty())
        add(List(not_stopped) + L" did not stop: restart Windows, or stop " + (not_stopped.size() == 1 ? L"it" : L"them")
            + L" in Windows' Services.");
    if (!came_back.empty())
        add(List(came_back) + (came_back.size() == 1 ? L" started again by itself." : L" started again by themselves."));
    if (text.empty())
        text = L"Nothing was left to close.";
    return text;
}

} // namespace close_programs
