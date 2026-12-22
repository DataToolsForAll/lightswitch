// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The start without administrator rights (Lightswitch/LimitedStart.hpp): the decision, and the
 * token Windows makes out of this test's own. The process started is Windows' own command
 * prompt, told to leave at once. */

#include "LimitedStart.hpp"

#include <cstdio>
#include <string>

using namespace limited_start;

static int failures = 0;

static void Check(bool ok, const char* what)
{
    if (!ok) {
        failures++;
        std::printf("FAIL: %s\n", what);
    }
}

int LimitedStartTests()
{
    // Tokens as they are met: an ordinary program's; "Run as administrator", UAC off or the
    // built-in Administrator; what LUA_TOKEN leaves of that one; one that can't be read
    const Rights plain { true, false, false, SECURITY_MANDATORY_MEDIUM_RID };
    const Rights full { true, true, true, SECURITY_MANDATORY_HIGH_RID };
    const Rights taken_out { true, true, false, SECURITY_MANDATORY_MEDIUM_RID };
    const Rights group_left { true, true, true, SECURITY_MANDATORY_MEDIUM_RID };
    const Rights level_left { true, true, false, SECURITY_MANDATORY_HIGH_RID };
    const Rights unknown {};
    // A task or service of SYSTEM's: as it starts, and with everything that can be taken out taken out
    const Rights system_full { true, true, true, SECURITY_MANDATORY_SYSTEM_RID, true };
    const Rights system_left { true, true, false, SECURITY_MANDATORY_MEDIUM_RID, true };

    Check(!HasAdministratorRights(plain) && !HasAdministratorRights(taken_out), "no administrator rights");
    Check(HasAdministratorRights(full) && HasAdministratorRights(group_left) && HasAdministratorRights(level_left)
              && HasAdministratorRights(unknown),
          "administrator rights, or none that could be ruled out");

    for (bool limited : { false, true })
        for (bool shell_plain : { false, true })
            for (bool diagnostic : { false, true }) {
                Check(Decide(plain, limited, shell_plain, diagnostic) == Way::Run, "an ordinary start runs");
                Check(Decide(taken_out, limited, shell_plain, diagnostic) == Way::Run, "one with the rights taken out runs");
            }
    Check(Decide(full, false, true, false) == Way::ThroughShell, "\"Run as administrator\": through the desktop");
    Check(Decide(full, false, true, true) == Way::Refuse, "... a self-test: says so");
    Check(Decide(full, false, false, false) == Way::Limited, "UAC off: the rights are taken out");
    Check(Decide(full, false, false, true) == Way::Limited, "... for a self-test too");

    Check(HasAdministratorRights(system_full) && HasAdministratorRights(system_left), "Windows' own accounts keep their rights");
    for (const Rights& r : { system_full, system_left })
        for (bool diagnostic : { false, true })
            Check(Decide(r, false, false, diagnostic) == Way::Refuse, "SYSTEM with no ordinary desktop: not started as SYSTEM");
    Check(Decide(system_full, false, true, false) == Way::ThroughShell, "SYSTEM on a person's desktop: started as that person");

    // No way of starting again ever leads to a third process: whatever comes out of the second,
    // it runs or it stops
    for (const Rights& came_out : { plain, full, taken_out, group_left, level_left, unknown, system_full, system_left })
        for (bool shell_plain : { false, true })
            for (bool diagnostic : { false, true }) {
                Way way = Decide(came_out, true, shell_plain, diagnostic);
                Check(way == Way::Run || way == Way::Refuse, "never a third start");
            }

    // Windows' own answers
    Rights own = OwnRights();
    Check(own.known && !own.system, "this process's rights can be read");
    DWORD error = 0;
    HANDLE token = MakeLimitedToken(error);
    Check(token != nullptr, "a token without the rights can be made");
    if (token) {
        Rights made = Of(token);
        Check(made.known && !made.administrator && made.integrity <= SECURITY_MANDATORY_MEDIUM_RID, "it has none");
        TOKEN_TYPE type {};
        DWORD size = 0;
        Check(GetTokenInformation(token, TokenType, &type, sizeof(type), &size) && type == TokenPrimary, "a process can start with it");
        PRIVILEGE_SET debug { 1, PRIVILEGE_SET_ALL_NECESSARY, { {} } };
        BOOL has = FALSE;
        HANDLE to_ask = nullptr;
        LookupPrivilegeValueW(nullptr, L"SeDebugPrivilege", &debug.Privilege[0].Luid);
        if (DuplicateTokenEx(token, TOKEN_QUERY, nullptr, SecurityIdentification, TokenImpersonation, &to_ask)) {
            Check(PrivilegeCheck(to_ask, &debug, &has) && !has, "an administrator's privileges are gone");
            CloseHandle(to_ask);
        }
        CloseHandle(token);
    }

    wchar_t system[MAX_PATH] = L"";
    GetSystemDirectoryW(system, MAX_PATH);
    HANDLE process = nullptr;
    bool started = Start(std::wstring(system) + L"\\cmd.exe", L"/d /c exit 7", system, &process);
    Check(started && process, "a program starts with it");
    if (process) {
        DWORD code = 0;
        Check(WaitForSingleObject(process, 20000) == WAIT_OBJECT_0 && GetExitCodeProcess(process, &code) && code == 7,
              "... and runs to its end");
        CloseHandle(process);
    }
    Check(!Start(std::wstring(system) + L"\\no such program.exe", L"", system), "a program that isn't there: said, nothing left behind");
    return failures;
}
