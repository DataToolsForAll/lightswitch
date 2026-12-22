// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Which copy the sign-in entry starts, once the program was both extracted and installed
#include "SignInEntry.hpp"

#include <cstdio>

int SignInTests()
{
    int failures = 0;
    auto check = [&failures](const char* what, bool ok) {
        if (!ok) {
            printf("FAILED: sign-in entry: %s\n", what);
            failures++;
        }
    };
    using settings::TakesOverSignIn;
    check("the installed copy takes over from a portable one", TakesOverSignIn(L"D:\\Tools\\Lightswitch\\Lightswitch.exe", true));
    check("in any case, and with /", TakesOverSignIn(L"d:/tools/LIGHTSWITCH.EXE", true));
    check("a portable copy leaves the installed one's", !TakesOverSignIn(L"C:\\Program Files\\Lightswitch\\Lightswitch.exe", false));
    check("a portable copy leaves another portable one's", !TakesOverSignIn(L"D:\\Old\\Lightswitch.exe", false));
    check("an entry that starts something else stays", !TakesOverSignIn(L"D:\\Tools\\start-lightswitch.cmd", true));
    check("no entry", !TakesOverSignIn(L"", true));
    return failures;
}
