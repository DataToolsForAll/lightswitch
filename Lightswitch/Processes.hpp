// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include "WinSdk.h"

#include <cwchar>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <tlhelp32.h>
#include <wtsapi32.h>

namespace processes {

/// Calls `each` with the id and file name of every running process, until it returns false
template <typename F>
void ForEach(F each)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return;
    PROCESSENTRY32W entry {};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
        if (!each(entry.th32ProcessID, entry.szExeFile))
            break;
    CloseHandle(snapshot);
}

/// Calls `each` with the file name of every running process in this program's own Windows
/// session, until it returns false: another signed-in user's programs do not count. Windows says
/// each process's session without opening it, so one run as administrator or by the system in
/// this session counts too. When it does not say, every process counts.
template <typename F>
void ForEachOwn(F each)
{
    DWORD own = 0;
    WTS_PROCESS_INFOW* list = nullptr;
    DWORD count = 0;
    if (ProcessIdToSessionId(GetCurrentProcessId(), &own) && WTSEnumerateProcessesW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &list, &count)) {
        for (DWORD i = 0; i < count; i++)
            if (list[i].SessionId == own && list[i].pProcessName && !each(static_cast<const wchar_t*>(list[i].pProcessName)))
                break;
        WTSFreeMemory(list);
        return;
    }
    ForEach([&each](DWORD, const wchar_t* file) { return each(file); });
}

/// Windows' own frame around the window of every Store app: never the program itself
inline bool IsAppFrame(const std::wstring& file)
{
    return _wcsicmp(file.c_str(), L"ApplicationFrameHost.exe") == 0;
}

/// The program a window belongs to: the process of the window (`pid`), or for Windows' frame
/// around a Store app, the process of the app's own window inside it (`inside`, the processes of
/// the frame's child windows of the app kind). Empty when it can't be told.
inline std::wstring ProgramOf(DWORD pid, const std::vector<DWORD>& inside, const std::map<DWORD, std::wstring>& files)
{
    auto file = files.find(pid);
    if (file == files.end())
        return {};
    if (!IsAppFrame(file->second))
        return file->second;
    for (DWORD child : inside)
        if (auto app = files.find(child); child != pid && app != files.end())
            return app->second;
    return {};
}

} // namespace processes
