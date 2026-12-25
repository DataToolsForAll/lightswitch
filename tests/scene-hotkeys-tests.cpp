// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The scenes with a shortcut of their own, as they are stored and followed (Lightswitch/SceneHotkeys.hpp) */

#include "SceneHotkeys.hpp"

#include <cstdio>

int SceneHotkeysTests()
{
    using namespace scene_hotkeys;
    namespace ready = lighting::ready_scenes;
    int failed = 0;
    auto check = [&failed](bool ok, const char* what) {
        if (!ok) {
            failed++;
            std::printf("FAIL: scene hotkeys: %s\n", what);
        }
    };
    // (as the engine cleans a name: no control characters)
    auto clean = [](const std::wstring& s) {
        std::wstring out;
        for (wchar_t c : s)
            if (c >= L' ')
                out += c;
        return out;
    };
    const std::wstring ocean = ready::Reference(ready::All()[4]);

    std::vector<Entry> all = { { 0x0631, L"Evening \u6E2C, 7 = 8" }, { 0x0772, ocean }, { 0x007C, L"A" } };
    check(FromStored(ToStored(all), clean) == all, "stored and read again, a ready-made one too");
    check(ToStored(all)[0] == L"0631 Evening \u6E2C, 7 = 8", "readable in the registry");
    check(ToStored({ { 0, L"No key" }, { 0x0631, L"" }, { 0x0600, L"Only Ctrl" } }).empty(), "a row without a scene or a key is not stored");
    check(FromStored({ L"", L"0631", L"0631 ", L"063 Day", L"06311Day", L"0x31 Day", L"0600 Day", L"zzzz Day", L"\u0660\u0661\u0662\u0663 Day" }, clean).empty(),
          "anything else in its place is left out");
    std::vector<Entry> many(12, Entry { 0x0631, L"Day" });
    check(ToStored(many).size() == most && FromStored(std::vector<std::wstring>(12, L"0631 Day"), clean).size() == most, "eight at most");

    check(Rename(all, L"a", L"B") && all[2] == Entry { 0x007C, L"B" } && !Rename(all, L"a", L"C"), "a renamed scene keeps its key");
    check(Rename(all, L"b", L"b") && all[2].scene == L"b" && !Rename(all, L"b", L"b"), "its case alone changed too");
    check(!Forget(all, L"other") && Forget(all, L"B") && all.size() == 2 && all[1].scene == ocean, "a deleted one frees it, the others stay");
    // As Windows compares the names they are stored under, in every alphabet
    using scene_names::Same;
    check(Same(L"\u00C9t\u00E9", L"\u00E9T\u00C9") && Same(L"\u041D\u043E\u0447\u044C", L"\u043D\u041E\u0427\u042C") && Same(L"Day", L"dAY") && Same(L"", L""), "without case, with accents too");
    check(!Same(L"\u00C9t\u00E9", L"Ete") && !Same(L"Day", L"Days") && !Same(L"Stra\u00DFe", L"STRASSE") && !Same(L"", L"a"), "but not other letters");
    check(ready::Resolve({ L"\u00DCber Nacht" }, L"\u00FCber nacht") == L"\u00DCber Nacht" && ready::ByName({ L"\u00C9t\u00E9" }, L"\u00E9t\u00E9") == L"\u00C9t\u00E9", "a scene is found by such a name");
    // What a stored scene is now: gone, or there in another spelling
    check(ready::Resolve({ L"Day" }, L"DAY") == L"Day" && ready::Resolve({ L"Day" }, L"Night").empty() && ready::Resolve({}, ocean) == ocean,
          "found again when its key is pressed");
    return failed;
}
