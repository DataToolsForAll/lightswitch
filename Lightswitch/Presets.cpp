// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Presets.hpp"

#include "Modal.hpp"
#include "Hotkeys.hpp"
#include "SceneTimes.hpp"
#include "WindowParts.hpp"

#include <commctrl.h>

#include <string>
#include <vector>

namespace presets_ui {

namespace {

// Offsets inside the id range
constexpr UINT apply_base = first_id;           // + preset index
constexpr UINT update_base = first_id + 0x100;  // + preset index: save the current lighting into it
constexpr UINT rename_base = first_id + 0x200;  // + preset index
constexpr UINT delete_base = first_id + 0x300;  // + preset index
constexpr UINT save_new = first_id + 0x400;
constexpr size_t max_listed = 0x100;

/// The names as the menu was built: the command comes back after the menu has closed
std::vector<std::wstring> listed;

//---------------------------------------------------------------------------
// A one-line name prompt, from an in-memory dialog template (no resource needed)

struct Prompt
{
    std::wstring text, value;
};

constexpr int id_edit = 1001, id_text = 1002;

INT_PTR CALLBACK PromptProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_INITDIALOG:
        {
            SetWindowLongPtrW(dlg, DWLP_USER, lParam);
            window_parts::ShowProgramIcon(dlg);
            auto* p = reinterpret_cast<Prompt*>(lParam);
            SetDlgItemTextW(dlg, id_text, p->text.c_str());
            SetDlgItemTextW(dlg, id_edit, p->value.c_str());
            SendDlgItemMessageW(dlg, id_edit, EM_LIMITTEXT, 60, 0);
            SendDlgItemMessageW(dlg, id_edit, EM_SETSEL, 0, -1);
            SetForegroundWindow(dlg);
            SetFocus(GetDlgItem(dlg, id_edit));
        }
        return FALSE; // focus set above
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK) {
            auto* p = reinterpret_cast<Prompt*>(GetWindowLongPtrW(dlg, DWLP_USER));
            wchar_t buf[128] = {};
            GetDlgItemTextW(dlg, id_edit, buf, 128);
            p->value = buf;
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wParam) == IDCANCEL) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/// Appends to a dialog template: WORD-aligned strings, DWORD-aligned items
struct TemplateWriter
{
    std::vector<WORD> words;
    void Align() { if (words.size() % 2) words.push_back(0); }
    void Word(WORD w) { words.push_back(w); }
    void Dword(DWORD d) { words.push_back(LOWORD(d)), words.push_back(HIWORD(d)); }
    void String(const wchar_t* s)
    {
        for (; *s; s++)
            words.push_back(WORD(*s));
        words.push_back(0);
    }
    void Item(DWORD style, short x, short y, short cx, short cy, WORD id, WORD cls_atom, const wchar_t* text)
    {
        Align();
        Dword(style | WS_CHILD | WS_VISIBLE);
        Dword(0); // ex style
        Word(WORD(x)), Word(WORD(y)), Word(WORD(cx)), Word(WORD(cy));
        Word(id);
        Word(0xFFFF), Word(cls_atom);
        String(text);
        Word(0); // no creation data
    }
};

bool AskName(HWND owner, const std::wstring& title, const std::wstring& text, std::wstring& value)
{
    TemplateWriter t;
    // DLGTEMPLATE
    // (no modal frame: the title bar shows the program's icon, as the settings windows' do)
    t.Dword(DS_SETFONT | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU);
    t.Dword(0);
    t.Word(4); // items
    t.Word(0), t.Word(0), t.Word(240), t.Word(78);
    t.Word(0); // no menu
    t.Word(0); // default class
    t.String(title.c_str());
    t.Word(9);
    t.String(lang::DialogFace());
    t.Item(SS_LEFT, 8, 8, 224, 20, id_text, 0x0082, L"");
    t.Item(ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 8, 32, 224, 14, id_edit, 0x0081, L"");
    t.Item(BS_DEFPUSHBUTTON | WS_TABSTOP, 128, 56, 50, 14, IDOK, 0x0080, L"OK");
    t.Item(BS_PUSHBUTTON | WS_TABSTOP, 182, 56, 50, 14, IDCANCEL, 0x0080, L"Cancel");
    t.Align();
    Prompt p { text, value };
    INT_PTR r;
    {
        modal::Scope scope;
        r = DialogBoxIndirectParamW(g_module, reinterpret_cast<LPCDLGTEMPLATEW>(t.words.data()), owner, PromptProc,
                                    reinterpret_cast<LPARAM>(&p));
    }
    if (r != IDOK)
        return false;
    value = lighting::Engine::CleanPresetName(p.value);
    return !value.empty();
}

int Ask(HWND owner, const std::wstring& text, UINT flags)
{
    modal::Scope scope;
    return MessageBoxW(owner, text.c_str(), L"Lightswitch — Scenes", flags | MB_SETFOREGROUND);
}

/// The name of an existing preset that matches without case, or empty
std::wstring Existing(lighting::Engine& engine, const std::wstring& name)
{
    for (const auto& n : engine.ListPresets())
        if (_wcsicmp(n.c_str(), name.c_str()) == 0)
            return n;
    return {};
}

} // namespace

bool OpensDialog(UINT id)
{
    return id == save_new || (id >= rename_base && id < delete_base + max_listed);
}

HMENU BuildMenu(lighting::Engine& engine)
{
    listed = engine.ListPresets();
    if (listed.size() > max_listed)
        listed.resize(max_listed);
    HMENU menu = CreatePopupMenu();
    // An ampersand in a name would underline the next letter: doubled for the menu
    auto label = [](const std::wstring& name) {
        std::wstring s;
        for (wchar_t c : name)
            s += c == L'&' ? std::wstring(L"&&") : std::wstring(1, c);
        return s;
    };
    if (listed.empty())
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"No scenes saved yet");
    for (size_t i = 0; i < listed.size(); i++)
        AppendMenuW(menu, MF_STRING, apply_base + UINT(i), label(listed[i]).c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, save_new, L"&Save the current lighting as a scene…");
    if (!listed.empty()) {
        HMENU update = CreatePopupMenu(), rename = CreatePopupMenu(), remove = CreatePopupMenu();
        for (size_t i = 0; i < listed.size(); i++) {
            AppendMenuW(update, MF_STRING, update_base + UINT(i), label(listed[i]).c_str());
            AppendMenuW(rename, MF_STRING, rename_base + UINT(i), label(listed[i]).c_str());
            AppendMenuW(remove, MF_STRING, delete_base + UINT(i), label(listed[i]).c_str());
        }
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(update), L"&Update with the current lighting");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(rename), L"&Rename");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(remove), L"&Delete");
    }
    return menu;
}

bool Handle(UINT id, HWND owner, lighting::Engine& engine, const std::function<void()>& rules_changed)
{
    if (id < first_id || id > last_id)
        return false;
    auto pick = [&](UINT base) -> const std::wstring* {
        size_t i = id - base;
        return i < listed.size() ? &listed[i] : nullptr;
    };
    if (id == save_new) {
        std::wstring name;
        if (!AskName(owner, L"Save scene",
                     L"Scene name (saves the current colors, effects and which devices are on):", name))
            return true;
        if (std::wstring old = Existing(engine, name); !old.empty()
            && Ask(owner, L"Replace the scene “" + old + L"” with the current lighting?", MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
            return true;
        engine.SavePreset(name);
    } else if (id >= delete_base && id < delete_base + max_listed) {
        // (a copy of the name: a menu opened while the question is open lists the scenes anew)
        if (const auto* listed_name = pick(delete_base)) {
            const std::wstring name = *listed_name;
            if (Ask(owner, L"Delete the scene “" + name + L"”? The current lighting won’t change.",
                    MB_OKCANCEL | MB_ICONQUESTION) == IDOK)
                engine.DeletePreset(name);
        }
    } else if (id >= rename_base && id < rename_base + max_listed) {
        if (const auto* listed_name = pick(rename_base)) {
            const std::wstring name = *listed_name; // (a copy, as above)
            std::wstring to = name;
            if (!AskName(owner, L"Rename scene", L"New name for “" + name + L"”:", to) || to == name)
                return true;
            if (std::wstring other = Existing(engine, to); !other.empty() && _wcsicmp(other.c_str(), name.c_str()) != 0
                && Ask(owner, L"A scene named “" + other + L"” already exists. Replace it?", MB_OKCANCEL | MB_ICONQUESTION)
                    != IDOK)
                return true;
            if (!engine.RenamePreset(name, to))
                return true;
            const std::wstring now = lighting::Engine::CleanPresetName(to);
            hotkeys::SceneRenamed(name, now);
            if (scene_times::RenameScene(name, now) && rules_changed)
                rules_changed();
        }
    } else if (id >= update_base && id < update_base + max_listed) {
        if (const auto* name = pick(update_base))
            engine.SavePreset(*name);
    } else if (id >= apply_base && id < apply_base + max_listed) {
        if (const auto* name = pick(apply_base))
            engine.ApplyPreset(*name);
    }
    return true;
}

} // namespace presets_ui
