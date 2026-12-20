// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "SceneTimes.hpp"

#include "AppIds.h"
#include "Modal.hpp"
#include "Settings.hpp"
#include "WindowParts.hpp"
#include "lighting/Log.hpp"

#include <algorithm>
#include <cwchar>

#include <commctrl.h>

namespace scene_times {

namespace {

/// REG_MULTI_SZ under the settings key: one rule per string, "07:00 Day"
const wchar_t kRulesValue[] = L"SceneTimes";
/// REG_MULTI_SZ under the settings key: the audio devices of the rules that have any, one per
/// string, "07:00", a tab, the output's id, a tab, the input's id (either may be empty)
const wchar_t kAudioValue[] = L"SceneTimesAudio";
/// REG_SZ under the settings key: the occurrence applied last, "2026-11-27 07:00 Day"
const wchar_t kAppliedValue[] = L"SceneTimesApplied";

std::wstring ReadText(const wchar_t* name, DWORD type_flag)
{
    DWORD size = 0;
    if (RegGetValueW(settings::UserHive(), app_ids::settings_key, name, type_flag, nullptr, nullptr, &size) != ERROR_SUCCESS
        || size == 0)
        return {};
    std::vector<wchar_t> data(size / sizeof(wchar_t) + 2);
    size = DWORD(data.size() * sizeof(wchar_t));
    if (RegGetValueW(settings::UserHive(), app_ids::settings_key, name, type_flag, nullptr, data.data(), &size) != ERROR_SUCCESS)
        return {};
    // Kept whole, with two ends after it whatever was stored: a REG_MULTI_SZ's strings are read
    // up to an empty one
    data[data.size() - 1] = data[data.size() - 2] = 0;
    return std::wstring(data.data(), data.size());
}

void WriteText(const wchar_t* name, DWORD type, const std::wstring& data)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(settings::UserHive(), app_ids::settings_key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr)
        != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, name, 0, type, reinterpret_cast<const BYTE*>(data.c_str()), DWORD((data.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
}

std::wstring TimeText(int minute)
{
    wchar_t text[8] = {};
    swprintf(text, std::size(text), L"%02d:%02d", minute / 60, minute % 60);
    return text;
}

/// "07:00 Day" read back; false for anything else (the value may have been written by hand)
bool ParseRule(const wchar_t* s, Rule& rule)
{
    int hours = 0, minutes = 0, used = 0;
    if (swscanf(s, L"%d:%d%n", &hours, &minutes, &used) != 2 || hours < 0 || hours > 23 || minutes < 0 || minutes > 59)
        return false;
    rule.minute = hours * 60 + minutes;
    // (empty for a rule with only audio devices)
    rule.scene = lighting::Engine::CleanPresetName(s + used);
    return true;
}

/// The engine's own spelling of `scene` (names compare without case), or empty when it is gone
std::wstring Existing(const std::vector<std::wstring>& scenes, const std::wstring& scene)
{
    for (const auto& s : scenes)
        if (_wcsicmp(s.c_str(), scene.c_str()) == 0)
            return s;
    return {};
}

/// The rule in force now and the day it came into force on
struct Occurrence
{
    const Rule* rule = nullptr;
    SYSTEMTIME day {};
};

/// The rule whose time was reached last; before the day's first one, that is yesterday's last
Occurrence InForce(const std::vector<Rule>& rules)
{
    Occurrence o;
    if (rules.empty())
        return o;
    GetLocalTime(&o.day);
    int now = o.day.wHour * 60 + o.day.wMinute;
    for (const auto& r : rules)
        if (r.minute <= now)
            o.rule = &r;
    if (!o.rule) {
        o.rule = &rules.back();
        // A day back, from midday so the date is right whatever the hour
        o.day.wHour = 12;
        FILETIME ft;
        SystemTimeToFileTime(&o.day, &ft);
        ULARGE_INTEGER t { { ft.dwLowDateTime, ft.dwHighDateTime } };
        t.QuadPart -= 24ull * 60 * 60 * 10000000;
        ft = { t.LowPart, t.HighPart };
        FileTimeToSystemTime(&ft, &o.day);
    }
    return o;
}

/// What the registry keeps of an occurrence, "2026-11-27 07:00 Day"
std::wstring Key(const Occurrence& o)
{
    wchar_t date[16] = {};
    swprintf(date, std::size(date), L"%04u-%02u-%02u ", o.day.wYear, o.day.wMonth, o.day.wDay);
    return date + TimeText(o.rule->minute) + L" " + o.rule->scene;
}

} // namespace

//---------------------------------------------------------------------------------------------
// The rules

std::vector<Rule> Load()
{
    std::vector<Rule> rules;
    std::wstring data = ReadText(kRulesValue, RRF_RT_REG_MULTI_SZ);
    for (const wchar_t* s = data.c_str(); *s; s += wcslen(s) + 1) {
        Rule rule;
        // One scene a time: of two at the same time, the first stays
        if (ParseRule(s, rule)
            && std::none_of(rules.begin(), rules.end(), [&rule](const Rule& r) { return r.minute == rule.minute; }))
            rules.push_back(std::move(rule));
    }
    // The audio devices, by time
    std::wstring audio = ReadText(kAudioValue, RRF_RT_REG_MULTI_SZ);
    for (const wchar_t* s = audio.c_str(); *s; s += wcslen(s) + 1) {
        std::wstring line = s;
        size_t a = line.find(L'\t'), b = a == std::wstring::npos ? a : line.find(L'\t', a + 1);
        Rule times;
        if (b == std::wstring::npos || !ParseRule(line.substr(0, a).c_str(), times))
            continue;
        for (auto& rule : rules)
            if (rule.minute == times.minute) {
                rule.output = line.substr(a + 1, b - a - 1);
                rule.input = line.substr(b + 1);
            }
    }
    // A rule with nothing to do (written by hand) is left out
    rules.erase(std::remove_if(rules.begin(), rules.end(),
                               [](const Rule& r) { return r.scene.empty() && r.output.empty() && r.input.empty(); }),
                rules.end());
    std::sort(rules.begin(), rules.end(), [](const Rule& a, const Rule& b) { return a.minute < b.minute; });
    return rules;
}

void Save(const std::vector<Rule>& rules)
{
    if (rules.empty()) {
        RegDeleteKeyValueW(settings::UserHive(), app_ids::settings_key, kRulesValue);
        RegDeleteKeyValueW(settings::UserHive(), app_ids::settings_key, kAudioValue);
        return;
    }
    std::wstring data, audio;
    for (const auto& rule : rules) {
        data += TimeText(rule.minute) + L" " + rule.scene;
        data += L'\0';
        if (!rule.output.empty() || !rule.input.empty()) {
            audio += TimeText(rule.minute) + L'\t' + rule.output + L'\t' + rule.input;
            audio += L'\0';
        }
    }
    // WriteText adds the second end
    WriteText(kRulesValue, REG_MULTI_SZ, data);
    if (audio.empty())
        RegDeleteKeyValueW(settings::UserHive(), app_ids::settings_key, kAudioValue);
    else
        WriteText(kAudioValue, REG_MULTI_SZ, audio);
}

//---------------------------------------------------------------------------------------------
// Applying

Scheduler::Scheduler(const Wiring& wiring_)
    : wiring(wiring_)
    , rules(Load())
{
    UpdateTimer();
}

Scheduler::~Scheduler()
{
    KillTimer(wiring.window, wiring.timer);
}

void Scheduler::RulesChanged()
{
    rules = Load();
    if (rules.empty())
        RegDeleteKeyValueW(settings::UserHive(), app_ids::settings_key, kAppliedValue);
    else
        WriteText(kAppliedValue, REG_SZ, Key(InForce(rules)));
    UpdateTimer();
}

/// Only while there are rules; set again after every look, for just after the next minute
/// begins, so a rule comes on at its minute and not up to one later
void Scheduler::UpdateTimer()
{
    if (rules.empty()) {
        KillTimer(wiring.window, wiring.timer);
        return;
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    UINT ms = UINT((60 - now.wSecond) * 1000 - now.wMilliseconds + 500);
    SetTimer(wiring.window, wiring.timer, ms, nullptr);
}

bool Scheduler::Check(lighting::Engine& engine, audio::Service* audio)
{
    UpdateTimer();
    if (rules.empty())
        return false;
    Occurrence o = InForce(rules);
    std::wstring key = Key(o);
    if (_wcsicmp(key.c_str(), ReadText(kAppliedValue, RRF_RT_REG_SZ).c_str()) == 0)
        return false;
    // Taken as done whatever happens next: a scene that fails isn't tried every minute
    WriteText(kAppliedValue, REG_SZ, key);
    bool applied = false;
    // The devices first (a device that isn't there now is left out: Windows can't use it)
    if (audio) {
        for (const auto& [id, what] : { std::pair { o.rule->output, "output" }, std::pair { o.rule->input, "input" } }) {
            if (id.empty())
                continue;
            const audio::Device* device = audio->Find(id);
            bool set = device && device->state == audio::State::Active
                && (device->default_audio || audio->SetDefault(id, audio::Role::Audio));
            hdrlog::Write(set ? "Scenes by time: the %s device for %ls set" : "Scenes by time: the %s device for %ls isn't there",
                          what, TimeText(o.rule->minute).c_str());
            applied = set || applied;
        }
    }
    std::wstring scene = Existing(engine.ListPresets(), o.rule->scene);
    if (scene.empty())
        return applied;
    bool lit = engine.ApplyPreset(scene);
    hdrlog::Write(lit ? "Scenes by time: the scene for %ls applied" : "Scenes by time: the scene for %ls couldn't be applied",
                  TimeText(o.rule->minute).c_str());
    return lit || applied;
}

//---------------------------------------------------------------------------------------------
// The window

namespace {

/**
 * An empty dialog frame from an in-memory template, built as in HdrPrograms.cpp; the controls
 * are made in WM_INITDIALOG. Its loop gives the tab order, Escape and the default button, and a
 * quit meanwhile closes it (modal::CloseTopmost).
 */
INT_PTR RunDialog(HWND owner, const wchar_t* title, DLGPROC proc, void* param)
{
    std::vector<WORD> t;
    auto dword = [&t](DWORD d) {
        t.push_back(LOWORD(d));
        t.push_back(HIWORD(d));
    };
    auto string = [&t](const wchar_t* s) {
        for (; *s; s++)
            t.push_back(WORD(*s));
        t.push_back(0);
    };
    // (no modal frame: the title bar shows the program's icon, as the other settings windows' do)
    dword(DS_SETFONT | WS_POPUP | WS_CAPTION | WS_SYSMENU);
    dword(0);
    t.push_back(0); // no items
    t.push_back(0), t.push_back(0), t.push_back(200), t.push_back(100); // sized in WM_INITDIALOG
    t.push_back(0); // no menu
    t.push_back(0); // default class
    string(title);
    t.push_back(9);
    string(L"Segoe UI");
    modal::Scope scope;
    return DialogBoxIndirectParamW(g_module, reinterpret_cast<LPCDLGTEMPLATEW>(t.data()), owner, proc,
                                   reinterpret_cast<LPARAM>(param));
}

enum
{
    ID_INTRO = 600,
    ID_LIST,
    ID_REMOVE,
    ID_TIME_LABEL,
    ID_TIME,
    ID_SCENE_LABEL,
    ID_SCENE,
    ID_OUTPUT_LABEL,
    ID_OUTPUT,
    ID_INPUT_LABEL,
    ID_INPUT,
    ID_ADD,
    ID_NOTE,
    ID_CLOSE,
};

struct Window
{
    HWND hwnd = nullptr;
    HFONT font = nullptr;
    UINT dpi = 96;
    HWND list = nullptr;
    std::vector<Rule> rules;
    std::vector<std::wstring> scenes; ///< as they were when the window opened
    AudioDevices devices;             ///< the same
    const std::function<void()>* changed = nullptr;

    int Scale(int v) const { return MulDiv(v, dpi, 96); }

    HWND Child(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex_style = 0)
    {
        HWND h = CreateWindowExW(ex_style, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_module, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return h;
    }

    int Selected() const { return ListView_GetNextItem(list, -1, LVNI_SELECTED); }

    /// Fonts for the window's DPI, the program's icon and the size, in the middle of the display,
    /// as the windows of HdrPrograms.cpp have them (a light title bar, as the window is)
    void Begin(HWND dlg, int width, int height)
    {
        hwnd = dlg;
        window_parts::ShowProgramIcon(hwnd);
        // On a move to a monitor with another scale the window rescales itself (Rescale), with
        // its own font: the dialog manager, which would resize it and give every control the
        // dialog's font, is kept out of it
        SetDialogDpiChangeBehavior(hwnd, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
        dpi = GetDpiForWindow(hwnd);
        NONCLIENTMETRICSW ncm {};
        ncm.cbSize = sizeof(ncm);
        SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
        font = CreateFontIndirectW(&ncm.lfMessageFont);
        RECT rc = { 0, 0, Scale(width), Scale(height) };
        AdjustWindowRectExForDpi(&rc, DWORD(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE, DWORD(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)),
                                 dpi);
        MONITORINFO mi {};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
        int w = rc.right - rc.left, h = rc.bottom - rc.top;
        SetWindowPos(hwnd, nullptr, (mi.rcWork.left + mi.rcWork.right - w) / 2, (mi.rcWork.top + mi.rcWork.bottom - h) / 2, w, h,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void Create(HWND dlg)
    {
        Begin(dlg, 540, 360);
        bool have_scenes = !scenes.empty();
        bool have_any = have_scenes || !devices.outputs.empty() || !devices.inputs.empty();
        Child(L"STATIC", L"Each scene comes on at its time of day, with the sound device and microphone picked for it, and stays "
                         L"until the next one; what you change by hand in between is left as it is.",
              0, ID_INTRO);
        // Created in tab order
        list = Child(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOCOLUMNHEADER | WS_TABSTOP, ID_LIST,
                     WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW col = {};
        col.mask = LVCF_WIDTH;
        col.cx = Scale(200);
        ListView_InsertColumn(list, 0, &col);
        Child(WC_BUTTONW, L"Remove", BS_PUSHBUTTON | WS_TABSTOP, ID_REMOVE);
        Child(L"STATIC", L"Time:", SS_CENTERIMAGE, ID_TIME_LABEL);
        HWND time = Child(DATETIMEPICK_CLASSW, L"", DTS_TIMEFORMAT | DTS_UPDOWN | WS_TABSTOP, ID_TIME);
        DateTime_SetFormat(time, L"HH:mm");
        Child(L"STATIC", L"Scene:", SS_CENTERIMAGE, ID_SCENE_LABEL);
        // (in the order lists: the first entry leaves that part as it is)
        auto choices = [this](int id, const wchar_t* first, auto&& add) {
            HWND c = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, id);
            SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(first));
            add(c);
            return c;
        };
        HWND combo = choices(ID_SCENE, L"No change", [this](HWND c) {
            for (const auto& s : scenes)
                SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.c_str()));
        });
        SendMessageW(combo, CB_SETCURSEL, have_scenes ? 1 : 0, 0);
        Child(L"STATIC", L"Sound:", SS_CENTERIMAGE, ID_OUTPUT_LABEL);
        HWND output = choices(ID_OUTPUT, L"No change", [this](HWND c) {
            for (const auto& d : devices.outputs)
                SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(d.second.c_str()));
        });
        SendMessageW(output, CB_SETCURSEL, 0, 0);
        Child(L"STATIC", L"Mic:", SS_CENTERIMAGE, ID_INPUT_LABEL);
        HWND input = choices(ID_INPUT, L"No change", [this](HWND c) {
            for (const auto& d : devices.inputs)
                SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(d.second.c_str()));
        });
        SendMessageW(input, CB_SETCURSEL, 0, 0);
        Child(WC_BUTTONW, L"Add", (have_any ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON) | WS_TABSTOP, ID_ADD);
        Child(L"STATIC", have_scenes ? L"" : L"No lighting scenes yet: Scenes… on the Lighting page saves one.", SS_CENTERIMAGE, ID_NOTE);
        Child(WC_BUTTONW, L"Close", (have_any ? BS_PUSHBUTTON : BS_DEFPUSHBUTTON) | WS_TABSTOP, ID_CLOSE);
        // Enter adds what was just picked; with nothing to pick it closes
        SendMessageW(hwnd, DM_SETDEFID, have_any ? ID_ADD : ID_CLOSE, 0);
        EnableWindow(combo, have_scenes);
        EnableWindow(output, !devices.outputs.empty());
        EnableWindow(input, !devices.inputs.empty());
        EnableWindow(GetDlgItem(hwnd, ID_ADD), have_any);
        rules = Load();
        Layout();
        FillList(rules.empty() ? -1 : 0);
        SetFocus(have_any ? time : rules.empty() ? GetDlgItem(hwnd, ID_CLOSE) : list);
    }

    void Layout()
    {
        dpi = GetDpiForWindow(hwnd);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right, h = rc.bottom, m = Scale(12), row = Scale(26), gap = Scale(8), bw = Scale(90);
        MoveWindow(GetDlgItem(hwnd, ID_INTRO), m, m, w - 2 * m, Scale(36), TRUE);
        int y = m + Scale(44);
        int close_y = h - m - row, audio_y = close_y - 2 * gap - row, add_y = audio_y - gap - row;
        int list_w = w - 3 * m - bw, list_h = add_y - gap - y;
        MoveWindow(list, m, y, list_w, list_h, TRUE);
        ListView_SetColumnWidth(list, 0, list_w - GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) - Scale(6));
        MoveWindow(GetDlgItem(hwnd, ID_REMOVE), w - m - bw, y, bw, row, TRUE);

        // The row to add from: time, scene, Add under Remove
        int x = m, label_w = Scale(44), time_w = Scale(80);
        MoveWindow(GetDlgItem(hwnd, ID_TIME_LABEL), x, add_y, label_w, row, TRUE);
        x += label_w;
        MoveWindow(GetDlgItem(hwnd, ID_TIME), x, add_y, time_w, row, TRUE);
        x += time_w + 2 * gap;
        MoveWindow(GetDlgItem(hwnd, ID_SCENE_LABEL), x, add_y, label_w, row, TRUE);
        x += label_w;
        // A drop-down list's height includes the list it drops
        MoveWindow(GetDlgItem(hwnd, ID_SCENE), x, add_y + Scale(1), w - 2 * m - bw - x, Scale(200), TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_ADD), w - m - bw, add_y, bw, row, TRUE);

        // Under it, the devices: Sound, then Mic, each half of what is left
        x = m;
        int half = (w - 2 * m - bw - 2 * gap) / 2 - label_w;
        MoveWindow(GetDlgItem(hwnd, ID_OUTPUT_LABEL), x, audio_y, label_w, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_OUTPUT), x + label_w, audio_y + Scale(1), half, Scale(200), TRUE);
        x += label_w + half + 2 * gap;
        MoveWindow(GetDlgItem(hwnd, ID_INPUT_LABEL), x, audio_y, label_w, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_INPUT), x + label_w, audio_y + Scale(1), w - 2 * m - bw - x - label_w, Scale(200), TRUE);

        MoveWindow(GetDlgItem(hwnd, ID_NOTE), m, close_y, w - 3 * m - bw, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_CLOSE), w - m - bw, close_y, bw, row, TRUE);
    }

    /// Moved to a monitor with another scale: the font at that scale for every control, the window
    /// where Windows puts it, laid out there
    void Rescale(UINT new_dpi, const RECT& suggested)
    {
        dpi = new_dpi;
        font = window_parts::Refont(hwnd, font, dpi);
        SetWindowPos(hwnd, nullptr, suggested.left, suggested.top, suggested.right - suggested.left,
                     suggested.bottom - suggested.top, SWP_NOZORDER | SWP_NOACTIVATE);
        Layout();
    }

    void FillList(int select)
    {
        ListView_DeleteAllItems(list);
        auto name = [](const std::vector<std::pair<std::wstring, std::wstring>>& list, const std::wstring& id) {
            for (const auto& d : list)
                if (d.first == id)
                    return d.second;
            return std::wstring(L"a device not connected now");
        };
        for (size_t i = 0; i < rules.size(); i++) {
            const Rule& r = rules[i];
            // "07:00  Day  ·  Sound: Arctis Nova Pro Wireless  ·  Mic: …", only the parts it has
            std::wstring parts;
            auto part = [&parts](const std::wstring& p) { parts += (parts.empty() ? L"" : L"  ·  ") + p; };
            if (!r.scene.empty())
                part(r.scene + (Existing(scenes, r.scene).empty() ? L" (scene deleted)" : L""));
            if (!r.output.empty())
                part(L"Sound: " + name(devices.outputs, r.output));
            if (!r.input.empty())
                part(L"Mic: " + name(devices.inputs, r.input));
            std::wstring text = TimeText(r.minute) + L"  " + parts;
            LVITEMW item = {};
            item.mask = LVIF_TEXT;
            item.iItem = int(i);
            item.pszText = text.data();
            ListView_InsertItem(list, &item);
        }
        if (select >= 0 && select < int(rules.size())) {
            ListView_SetItemState(list, select, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(list, select, FALSE);
        }
        UpdateButtons();
    }

    void UpdateButtons()
    {
        HWND remove = GetDlgItem(hwnd, ID_REMOVE);
        bool can_remove = Selected() >= 0;
        // A button that greys while it has the focus would leave the keyboard nowhere
        if (!can_remove && GetFocus() == remove)
            SetFocus(list);
        EnableWindow(remove, can_remove);
    }

    /// Every change is stored at once, and the timing follows it
    void Store()
    {
        Save(rules);
        if (changed && *changed)
            (*changed)();
    }

    void Add()
    {
        // (each list's first entry is "as it is")
        auto picked = [this](int id, size_t count) {
            LRESULT pick = SendDlgItemMessageW(hwnd, id, CB_GETCURSEL, 0, 0);
            return pick >= 1 && size_t(pick) <= count ? size_t(pick) - 1 : SIZE_MAX;
        };
        size_t scene = picked(ID_SCENE, scenes.size()), output = picked(ID_OUTPUT, devices.outputs.size()),
               input = picked(ID_INPUT, devices.inputs.size());
        SYSTEMTIME st {};
        if (DateTime_GetSystemtime(GetDlgItem(hwnd, ID_TIME), &st) != GDT_VALID)
            return;
        Rule rule;
        rule.minute = st.wHour * 60 + st.wMinute;
        rule.scene = scene == SIZE_MAX ? L"" : scenes[scene];
        rule.output = output == SIZE_MAX ? L"" : devices.outputs[output].first;
        rule.input = input == SIZE_MAX ? L"" : devices.inputs[input].first;
        // Nothing picked: nothing to add
        if (rule.scene.empty() && rule.output.empty() && rule.input.empty()) {
            MessageBeep(MB_OK);
            return;
        }
        int minute = rule.minute;
        // One scene a time: a time listed already gets the new one
        auto at = std::find_if(rules.begin(), rules.end(), [minute](const Rule& r) { return r.minute == minute; });
        if (at != rules.end()) {
            *at = rule;
        } else {
            rules.push_back(rule);
            std::sort(rules.begin(), rules.end(), [](const Rule& a, const Rule& b) { return a.minute < b.minute; });
            at = std::find_if(rules.begin(), rules.end(), [minute](const Rule& r) { return r.minute == minute; });
        }
        int index = int(at - rules.begin());
        Store();
        FillList(index);
    }

    void Remove()
    {
        int sel = Selected();
        if (sel < 0 || sel >= int(rules.size()))
            return;
        rules.erase(rules.begin() + sel);
        Store();
        FillList(std::min(sel, int(rules.size()) - 1));
    }

    void End()
    {
        if (font)
            DeleteObject(font);
        font = nullptr;
    }
};

HWND open_window = nullptr;

INT_PTR CALLBACK WindowProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    auto* w = reinterpret_cast<Window*>(GetWindowLongPtrW(dlg, DWLP_USER));
    switch (msg) {
    case WM_INITDIALOG:
        SetWindowLongPtrW(dlg, DWLP_USER, lParam);
        open_window = dlg;
        reinterpret_cast<Window*>(lParam)->Create(dlg);
        SetForegroundWindow(dlg);
        return FALSE; // focus set in Create
    case WM_SIZE:
        if (w && w->list)
            w->Layout();
        return TRUE;
    case WM_DPICHANGED:
        if (w && w->list)
            w->Rescale(HIWORD(wParam), *reinterpret_cast<const RECT*>(lParam));
        return TRUE;
    case WM_COMMAND:
        if (!w)
            break;
        switch (LOWORD(wParam)) {
        case ID_ADD:
            w->Add();
            return TRUE;
        case ID_REMOVE:
            w->Remove();
            return TRUE;
        case IDOK:
            // Enter: what the default button does
            if (IsWindowEnabled(GetDlgItem(dlg, ID_ADD)))
                w->Add();
            else
                EndDialog(dlg, IDOK);
            return TRUE;
        case ID_CLOSE:
        case IDCANCEL:
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        break;
    case WM_NOTIFY:
        if (w && reinterpret_cast<NMHDR*>(lParam)->idFrom == ID_LIST) {
            UINT code = reinterpret_cast<NMHDR*>(lParam)->code;
            if (code == LVN_ITEMCHANGED)
                w->UpdateButtons();
            else if (code == LVN_KEYDOWN && reinterpret_cast<NMLVKEYDOWN*>(lParam)->wVKey == VK_DELETE)
                w->Remove();
        }
        return FALSE;
    case WM_DESTROY:
        open_window = nullptr;
        if (w)
            w->End();
        return TRUE;
    }
    return FALSE;
}

} // namespace

void Show(HWND owner, const lighting::Engine& engine, const AudioDevices& devices, const std::function<void()>& changed)
{
    // Asked for again from the menu while it is open: the one that is open comes forward
    if (open_window) {
        SetForegroundWindow(GetLastActivePopup(open_window));
        return;
    }
    static bool registered = false;
    if (!registered) {
        INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_DATE_CLASSES | ICC_LISTVIEW_CLASSES };
        registered = InitCommonControlsEx(&controls) != FALSE;
    }
    Window window;
    window.scenes = engine.ListPresets();
    window.devices = devices;
    window.changed = &changed;
    RunDialog(owner, L"Lightswitch — Scenes by time", WindowProc, &window);
}

} // namespace scene_times
