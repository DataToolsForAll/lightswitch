// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Texts the lighting engine makes, in another language: put together from whole sentences, names
 * joined the language's way, and the tables made once translated only where they are shown. */

#include "Lang.hpp"
#include "lighting/ClosePrograms.hpp"
#include "lighting/Environment.hpp"

#include <cstdio>
#include <string>

namespace {

int failures = 0;

void Check(bool ok, const std::string& what)
{
    if (!ok) {
        failures++;
        std::printf("FAIL: shown texts: %s\n", what.c_str());
    }
}

bool Has(const std::wstring& text, const wchar_t* part) { return text.find(part) != std::wstring::npos; }

close_programs::Plan PlanFor(const std::vector<const wchar_t*>& names)
{
    close_programs::Plan plan;
    const auto& table = vendor_programs::Table();
    for (const wchar_t* name : names)
        for (size_t p = 0; p < table.size(); p++)
            if (table[p].closable && std::wstring(table[p].name) == name) {
                close_programs::Item item;
                item.program = p;
                item.found.name = std::wstring(name) + L".exe";
                item.needs_admin = plan.items.empty();
                plan.items.push_back(item);
                break;
            }
    return plan;
}

} // namespace

int ShownTextsTests()
{
    failures = 0;
    using environment::WithMaker;
    Check(WithMaker(L"Razer", L"Basilisk V3 Pro") == L"Razer Basilisk V3 Pro", "a maker before a device's name");
    Check(WithMaker(L"Alienware", L"Alienware monitor") == L"Alienware monitor", "a maker that the name has already");
    Check(WithMaker(L"Razer", L"razer Device 0A2B") == L"razer Device 0A2B", "a maker that the name has already, in other letters");
    Check(WithMaker(L"Razer", L"Razerblade") == L"Razer Razerblade" && WithMaker(L"Razer", L"") == L"Razer ", "a name that only starts like it, and none");
    auto plan = PlanFor({ L"Lian Li L-Connect", L"SignalRGB" });
    Check(plan.items.size() == 2, "two programs it closes");
    Check(plan.Programs() == L"Lian Li L-Connect and SignalRGB", "their names in English");
    const std::wstring english = close_programs::ConfirmText(plan);
    Check(Has(english, L"\n    Lian Li L-Connect.exe (runs with administrator rights)\n    SignalRGB.exe\n\nClosing L-Connect also stops")
              && Has(english, L" needs administrator rights. Windows will ask once.\n\nNothing is uninstalled or permanently disabled. Closed "),
          "the question in English");

    static lang::Table table;
    table.code = "de";
    auto add = [](const wchar_t* from, const wchar_t* to) { table.entries.push_back({ lang::Hash(from), to }); };
    add(L"%1 and %2", L"%1 und %2");
    add(L"%1 (runs with administrator rights)", L"Admin: %1");
    add(L"Closing L-Connect also stops its fan and pump curves until it runs again.", L"L\u00FCfter.");
    add(L"Nothing was left to close.", L"Nichts.");
    table.Sort();
    lang::current.store(&table);
    Check(plan.Programs() == L"Lian Li L-Connect und SignalRGB", "the names joined in the language in use");
    Check(plan.Programs(true) == L"Lian Li L-Connect and SignalRGB", "and in English for the log");
    const std::wstring text = close_programs::ConfirmText(plan);
    Check(Has(text, L"\n    Admin: Lian Li L-Connect.exe\n    SignalRGB.exe\n\nL\u00FCfter.\n\n"), "the question, a text of the table of programs in it");
    // Nothing to close: nothing is asked of this PC but its processes, which are none here
    close_programs::Host host;
    host.processes = [] { return std::vector<vendor_programs::Process>(); };
    host.apps = [] { return std::vector<environment::VendorApp>(); };
    Check(close_programs::Run({}, [](unsigned) { return true; }, host) == L"Nichts.", "what it did, in the language in use");
    lang::current.store(nullptr);
    Check(close_programs::Run({}, [](unsigned) { return true; }, host) == L"Nothing was left to close.", "and in English");
    return failures;
}
