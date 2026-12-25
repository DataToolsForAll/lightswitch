// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Presets.hpp"

#include "DarkWindow.hpp"
#include "Hotkeys.hpp"
#include "InfoWindow.hpp"
#include "Modal.hpp"
#include "Lang.hpp"
#include "SceneTimes.hpp"
#include "WindowParts.hpp"
#include "lighting/ReadyScenes.hpp"
#include "lighting/SceneNames.hpp"

#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <map>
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
constexpr UINT undo = first_id + 0x401;
constexpr UINT ready_base = first_id + 0x410;      // + ready scene index
constexpr UINT ready_copy_base = first_id + 0x430; // + ready scene index: save a copy of it
constexpr UINT copy_base = first_id + 0x500;       // + preset index: the same
constexpr size_t max_listed = 0x100, max_ready = 0x20;
/// With more saved scenes than this, the ready ones go into a submenu: the menu stays on the screen
constexpr size_t many_saved = 10;

/// The names as the menu was built: the command comes back after the menu has closed
std::vector<std::wstring> listed;

//---------------------------------------------------------------------------
// Swatches: a disc in a ready scene's colors, in the tick's column of its item

/// Kept once made, by their size (one for each scale the menu has opened at): a menu that is still
/// open shows them
std::map<int, std::vector<HBITMAP>> swatches;

/// The scene's color at x (0-1 across the disc)
uint32_t SwatchColor(const lighting::Look& look, float x)
{
    auto part = [](uint32_t c, int shift) { return float((c >> shift) & 0xFF); };
    float r, g, b;
    if (look.effect == lighting::Effect::Rainbow) {
        auto wave = [x](float at) { return 255.f * std::clamp(std::fabs(std::fmod(x * 6.f + at, 6.f) - 3.f) - 1.f, 0.f, 1.f); };
        r = wave(0.f), g = wave(4.f), b = wave(2.f);
    } else {
        float t = look.effect == lighting::Effect::Gradient ? x : 0.f;
        r = part(look.color, 16) + (part(look.color2, 16) - part(look.color, 16)) * t;
        g = part(look.color, 8) + (part(look.color2, 8) - part(look.color, 8)) * t;
        b = part(look.color, 0) + (part(look.color2, 0) - part(look.color, 0)) * t;
    }
    // A dim scene looks dimmer, and still has its color
    float level = 0.45f + 0.55f * float(look.brightness) / 100.f;
    return (uint32_t(r * level) << 16) | (uint32_t(g * level) << 8) | uint32_t(b * level);
}

/// A 32-bit bitmap with its transparency (premultiplied, as menus want it), `size` pixels square
HBITMAP Swatch(const lighting::Look& look, int size)
{
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!bitmap)
        return nullptr;
    auto* out = static_cast<uint32_t*>(pixels);
    const float middle = float(size) / 2.f, radius = middle - 1.f;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float from_middle = std::hypot(float(x) + 0.5f - middle, float(y) + 0.5f - middle);
            float cover = std::clamp(radius - from_middle + 0.5f, 0.f, 1.f);
            uint32_t c = SwatchColor(look, std::clamp((float(x) + 0.5f - middle + radius) / (2.f * radius), 0.f, 1.f));
            // (a slightly darker edge: white is seen on a white menu too)
            float edge = from_middle > radius - 1.f ? 0.7f : 1.f;
            auto premultiplied = [&](int shift) { return uint32_t(float((c >> shift) & 0xFF) * cover * edge) << shift; };
            out[y * size + x] = (uint32_t(255.f * cover) << 24) | premultiplied(16) | premultiplied(8) | premultiplied(0);
        }
    return bitmap;
}

//---------------------------------------------------------------------------
// A one-line name prompt, from an in-memory dialog template (no resource needed)

struct Prompt
{
    std::wstring text, value;
    bool* checked = nullptr; ///< the box under the name, when there is one
};

constexpr int id_edit = 1001, id_text = 1002, id_check = 1003;

INT_PTR CALLBACK PromptProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_INITDIALOG:
        {
            SetWindowLongPtrW(dlg, DWLP_USER, lParam);
            window_parts::ShowProgramIcon(dlg);
            dark_window::Follow(dlg);
            auto* p = reinterpret_cast<Prompt*>(lParam);
            SetDlgItemTextW(dlg, id_text, p->text.c_str());
            SetDlgItemTextW(dlg, id_edit, p->value.c_str());
            // The question has room for two lines; when it needs one, what is under it moves up
            {
                RECT rc;
                GetClientRect(GetDlgItem(dlg, id_text), &rc);
                if (int spare = int(rc.bottom) - window_parts::HeightFor(dlg, id_text, int(rc.right), 0); spare > 0) {
                    SetWindowPos(GetDlgItem(dlg, id_text), nullptr, 0, 0, int(rc.right), int(rc.bottom) - spare,
                                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                    for (int id : { id_edit, id_check, int(IDOK), int(IDCANCEL) })
                        if (HWND child = GetDlgItem(dlg, id)) {
                            RECT at;
                            GetWindowRect(child, &at);
                            MapWindowPoints(nullptr, dlg, reinterpret_cast<POINT*>(&at), 2);
                            SetWindowPos(child, nullptr, at.left, at.top - spare, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                        }
                    RECT frame;
                    GetWindowRect(dlg, &frame);
                    SetWindowPos(dlg, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top - spare,
                                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                }
            }
            SendDlgItemMessageW(dlg, id_edit, EM_LIMITTEXT, 60, 0);
            SendDlgItemMessageW(dlg, id_edit, EM_SETSEL, 0, -1);
            if (p->checked)
                CheckDlgButton(dlg, id_check, *p->checked ? BST_CHECKED : BST_UNCHECKED);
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
            if (p->checked)
                *p->checked = IsDlgButtonChecked(dlg, id_check) == BST_CHECKED;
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

/// Asks for a name; with `check_text` there is a box to tick under it, `checked` before and after
bool AskName(HWND owner, const std::wstring& title, const std::wstring& text, std::wstring& value,
             const wchar_t* check_text = nullptr, bool* checked = nullptr)
{
    TemplateWriter t;
    const short lower = check_text ? 18 : 0; // the box's row
    // DLGTEMPLATE
    // (no modal frame: the title bar shows the program's icon, as the settings windows' do)
    t.Dword(DS_SETFONT | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU);
    t.Dword(0);
    t.Word(check_text ? 5 : 4); // items
    t.Word(0), t.Word(0), t.Word(240), t.Word(WORD(78 + lower));
    t.Word(0); // no menu
    t.Word(0); // default class
    t.String((L"Lightswitch — " + title).c_str());
    t.Word(9);
    t.String(lang::DialogFace());
    t.Item(SS_LEFT, 8, 8, 224, 20, id_text, 0x0082, L"");
    t.Item(ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 8, 32, 224, 14, id_edit, 0x0081, L"");
    if (check_text)
        t.Item(BS_AUTOCHECKBOX | WS_TABSTOP, 8, 53, 224, 12, id_check, 0x0080, check_text);
    t.Item(BS_DEFPUSHBUTTON | WS_TABSTOP, 128, short(56 + lower), 50, 14, IDOK, 0x0080, T(L"OK")); // lang: a button; max 10
    t.Item(BS_PUSHBUTTON | WS_TABSTOP, 182, short(56 + lower), 50, 14, IDCANCEL, 0x0080, T(L"Cancel")); // lang: a button; max 12
    t.Align();
    Prompt p { text, value, check_text ? checked : nullptr };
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

/// `yes`: what the button that does it says. Cancel has the focus where something would be lost for good
bool Ask(HWND owner, const std::wstring& text, const wchar_t* yes, bool careful = false)
{
    return info_window::Ask(owner, T(L"Lightswitch — Scenes"), text, { { IDOK, yes }, { IDCANCEL, T(L"Cancel") } }, careful ? IDCANCEL : IDOK, IDCANCEL) == IDOK;
}

/// The name of an existing preset that matches without case, or empty
std::wstring Existing(lighting::Engine& engine, const std::wstring& name)
{
    for (const auto& n : engine.ListPresets())
        if (scene_names::Same(n, name))
            return n;
    return {};
}

} // namespace

bool OpensDialog(UINT id)
{
    return id == save_new || (id >= update_base && id < update_base + max_listed) || (id >= rename_base && id < delete_base + max_listed) || (id >= copy_base && id < copy_base + max_listed)
        || (id >= ready_copy_base && id < ready_copy_base + max_ready);
}

HMENU BuildMenu(lighting::Engine& engine, UINT dpi)
{
    listed = engine.ListPresets();
    if (listed.size() > max_listed)
        listed.resize(max_listed);
    const auto ready = lighting::ready_scenes::All();
    static_assert(ready_copy_base - ready_base >= max_ready && ready_copy_base + max_ready <= copy_base);
    HMENU menu = CreatePopupMenu();
    // An ampersand in a name would underline the next letter: doubled for the menu
    auto label = [](const std::wstring& name) {
        std::wstring s;
        for (wchar_t c : name)
            s += c == L'&' ? std::wstring(L"&&") : std::wstring(1, c);
        return s;
    };
    auto heading = [](HMENU to, const wchar_t* text) { AppendMenuW(to, MF_STRING | MF_GRAYED, 0, text); };
    auto separator = [&menu] { AppendMenuW(menu, MF_SEPARATOR, 0, nullptr); };

    // The user's own, then the ready-made ones, each under its heading
    if (!listed.empty()) {
        heading(menu, T(L"My scenes"));
        for (size_t i = 0; i < listed.size(); i++)
            AppendMenuW(menu, MF_STRING, apply_base + UINT(i), label(listed[i]).c_str());
        separator();
    }
    HMENU for_ready = listed.size() > many_saved ? CreatePopupMenu() : menu;
    if (for_ready == menu)
        heading(menu, T(L"Ready-made scenes (colors only)"));
    const int size = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    std::vector<HBITMAP>& made = swatches[size];
    for (size_t i = made.size(); i < ready.size(); i++)
        made.push_back(Swatch(ready[i].look, size));
    for (size_t i = 0; i < ready.size() && i < max_ready; i++) {
        AppendMenuW(for_ready, MF_STRING, ready_base + UINT(i), label(ready[i].name).c_str());
        if (HBITMAP swatch = made[i]) {
            MENUITEMINFOW item {};
            item.cbSize = sizeof(item);
            item.fMask = MIIM_BITMAP;
            item.hbmpItem = swatch;
            SetMenuItemInfoW(for_ready, ready_base + UINT(i), FALSE, &item);
        }
    }
    if (for_ready != menu)
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(for_ready), T(L"Ready-made scenes (colors only)"));
    if (std::wstring scene = engine.UndoablePreset(); !scene.empty()) {
        separator();
        AppendMenuW(menu, MF_STRING, undo, lang::Fill(T(L"U&ndo “%1” (back to the lighting before)"), { label(scene) }).c_str()); // lang: menu scenes
    }
    separator();
    AppendMenuW(menu, MF_STRING, save_new, T(L"&Save the current lighting as a scene…")); // lang: menu scenes
    HMENU copy = CreatePopupMenu();
    if (!listed.empty()) {
        HMENU update = CreatePopupMenu(), rename = CreatePopupMenu(), remove = CreatePopupMenu();
        for (size_t i = 0; i < listed.size(); i++) {
            AppendMenuW(update, MF_STRING, update_base + UINT(i), label(listed[i]).c_str());
            AppendMenuW(rename, MF_STRING, rename_base + UINT(i), label(listed[i]).c_str());
            AppendMenuW(remove, MF_STRING, delete_base + UINT(i), label(listed[i]).c_str());
            AppendMenuW(copy, MF_STRING, copy_base + UINT(i), label(listed[i]).c_str());
        }
        AppendMenuW(copy, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(update), T(L"&Update with the current lighting")); // lang: behind it is the list of scenes; menu scenes
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(rename), T(L"&Rename")); // lang: behind it is the list of scenes; menu scenes
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(copy), T(L"Save a &copy")); // lang: menu scenes
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(remove), T(L"&Delete")); // lang: behind it is the list of scenes; menu scenes
    } else {
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(copy), T(L"Save a &copy"));
    }
    for (size_t i = 0; i < ready.size() && i < max_ready; i++)
        AppendMenuW(copy, MF_STRING, ready_copy_base + UINT(i), label(ready[i].name).c_str());
    return menu;
}

std::wstring NoticeFor(lighting::SceneResult result, const lighting::Engine& engine)
{
    if (result != lighting::SceneResult::NothingOn)
        return {};
    if (engine.GetStatus().devices.empty())
        return T(L"The scene's colors are set, but no lighting device has been found. The Lighting page says what to do.");
    return T(L"The scene's colors are set, but no device is switched on. Switch on the devices you want to light on the Lighting page.");
}

/// The scene `from` (a saved one's name or a ready one's reference) saved again under another name
static void SaveCopy(HWND owner, lighting::Engine& engine, const std::wstring& from)
{
    std::wstring name = lighting::ready_scenes::CopyName(engine.ListPresets(), from);
    if (!AskName(owner, T(L"Save a copy"), T(L"Name for the copy:"), name) || name == from)
        return;
    if (std::wstring old = Existing(engine, name); !old.empty()
        && !Ask(owner, lang::Fill(T(L"A scene named “%1” already exists. Replace it?"), { old }), T(L"&Replace"))) // lang: a button: the scene gets the new contents
        return;
    engine.CopyPreset(from, name);
}

bool Handle(UINT id, HWND owner, lighting::Engine& engine, const std::function<void()>& rules_changed,
            const std::function<void(const std::wstring&)>& notice)
{
    if (id < first_id || id > last_id)
        return false;
    auto pick = [&](UINT base) -> const std::wstring* {
        size_t i = id - base;
        return i < listed.size() ? &listed[i] : nullptr;
    };
    auto pick_ready = [&](UINT base) {
        const auto all = lighting::ready_scenes::All();
        size_t i = id - base;
        return i < all.size() ? lighting::ready_scenes::Reference(all[i]) : std::wstring();
    };
    auto apply = [&](const std::wstring& scene) {
        if (std::wstring text = NoticeFor(engine.ApplyPreset(scene), engine); !text.empty() && notice)
            notice(text);
    };
    if (id == save_new) {
        std::wstring name;
        bool with_switches = true;
        if (!AskName(owner, T(L"Save scene"), T(L"Scene name (saves the current colors, effects and brightness):"), name,
                     T(L"Also &remember which devices are on"), &with_switches))
            return true;
        if (std::wstring old = Existing(engine, name); !old.empty()
            && !Ask(owner, lang::Fill(T(L"Replace the scene “%1” with the current lighting?"), { old }), T(L"&Replace")))
            return true;
        engine.SavePreset(name, with_switches);
    } else if (id == undo) {
        engine.UndoPreset();
    } else if (id >= ready_base && id < ready_base + max_ready) {
        if (const std::wstring scene = pick_ready(ready_base); !scene.empty())
            apply(scene);
    } else if (id >= ready_copy_base && id < ready_copy_base + max_ready) {
        if (const std::wstring scene = pick_ready(ready_copy_base); !scene.empty())
            SaveCopy(owner, engine, scene);
    } else if (id >= copy_base && id < copy_base + max_listed) {
        if (const auto* listed_name = pick(copy_base))
            SaveCopy(owner, engine, std::wstring(*listed_name)); // (a copy, as below)
    } else if (id >= delete_base && id < delete_base + max_listed) {
        // (a copy of the name: a menu opened while the question is open lists the scenes anew)
        if (const auto* listed_name = pick(delete_base)) {
            const std::wstring name = *listed_name;
            if (Ask(owner, lang::Fill(T(L"Delete the scene “%1”?\n\nThe current lighting won’t change."), { name }), T(L"&Delete"), true)) // lang: a button: the scene is gone
                if (engine.DeletePreset(name))
                    hotkeys::SceneDeleted(name);
        }
    } else if (id >= rename_base && id < rename_base + max_listed) {
        if (const auto* listed_name = pick(rename_base)) {
            const std::wstring name = *listed_name; // (a copy, as above)
            std::wstring to = name;
            if (!AskName(owner, T(L"Rename scene"), lang::Fill(T(L"New name for “%1”:"), { name }), to) || to == name)
                return true;
            if (std::wstring other = Existing(engine, to); !other.empty() && !scene_names::Same(other, name)
                && !Ask(owner, lang::Fill(T(L"A scene named “%1” already exists. Replace it?"), { other }), T(L"&Replace")))
                return true;
            if (!engine.RenamePreset(name, to))
                return true;
            const std::wstring now = lighting::Engine::CleanPresetName(to);
            hotkeys::SceneRenamed(name, now);
            if (scene_times::RenameScene(name, now) && rules_changed)
                rules_changed();
        }
    } else if (id >= update_base && id < update_base + max_listed) {
        // (one that holds colors only goes on holding colors only)
        if (const auto* listed_name = pick(update_base)) {
            const std::wstring name = *listed_name; // (a copy, as above)
            if (Ask(owner, lang::Fill(T(L"Replace the scene “%1” with the current lighting?"), { name }), T(L"&Replace")))
                engine.SavePreset(name, engine.PresetHasSwitches(name));
        }
    } else if (id >= apply_base && id < apply_base + max_listed) {
        if (const auto* name = pick(apply_base))
            apply(*name);
    }
    return true;
}

} // namespace presets_ui
