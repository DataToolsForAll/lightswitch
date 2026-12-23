// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "SceneTimes.hpp"

#include "AppIds.h"
#include "Lang.hpp"
#include "DarkWindow.hpp"
#include "Modal.hpp"
#include "Processes.hpp"
#include "Settings.hpp"
#include "WindowParts.hpp"
#include "lighting/Log.hpp"
#include "lighting/ReadyScenes.hpp"

#include <algorithm>
#include <cwchar>
#include <cwctype>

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
/// REG_MULTI_SZ under the settings key: the rules on events, one per string, the event, what it
/// watches, the scene, the output's id and the input's id, tab between them ("program-starts",
/// "game.exe", "Gaming", "", "")
const wchar_t kEventsValue[] = L"SceneEvents";

struct EventName
{
    Trigger trigger;
    const wchar_t* stored;
};
const EventName kEventNames[] = { { Trigger::ProgramStarts, L"program-starts" }, { Trigger::ProgramCloses, L"program-closes" },
                                  { Trigger::Locked, L"locked" },                { Trigger::Unlocked, L"unlocked" },
                                  { Trigger::DeviceConnects, L"device-connects" } };

bool Watches(Trigger t)
{
    return t == Trigger::ProgramStarts || t == Trigger::ProgramCloses || t == Trigger::DeviceConnects;
}

bool IsProgram(Trigger t)
{
    return t == Trigger::ProgramStarts || t == Trigger::ProgramCloses;
}

std::wstring Lower(std::wstring s)
{
    for (auto& c : s)
        c = wchar_t(towlower(c));
    return s;
}

/// The same event: the trigger, and what it watches in any case
bool SameEvent(const Rule& a, const Rule& b)
{
    return a.trigger == b.trigger && _wcsicmp(a.what.c_str(), b.what.c_str()) == 0;
}

std::vector<std::wstring> Split(const std::wstring& line, wchar_t sep)
{
    std::vector<std::wstring> parts;
    size_t start = 0;
    for (size_t at; (at = line.find(sep, start)) != std::wstring::npos; start = at + 1)
        parts.push_back(line.substr(start, at - start));
    parts.push_back(line.substr(start));
    return parts;
}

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
    rule.scene = lighting::ready_scenes::FromStored(s + used, lighting::Engine::CleanPresetName);
    return true;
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
    std::sort(rules.begin(), rules.end(), [](const Rule& a, const Rule& b) { return a.minute < b.minute; });
    // The rules on events, after them
    std::wstring events = ReadText(kEventsValue, RRF_RT_REG_MULTI_SZ);
    for (const wchar_t* s = events.c_str(); *s; s += wcslen(s) + 1) {
        auto parts = Split(s, L'\t');
        if (parts.size() < 5)
            continue;
        auto name = std::find_if(std::begin(kEventNames), std::end(kEventNames),
                                 [&](const EventName& n) { return parts[0] == n.stored; });
        if (name == std::end(kEventNames))
            continue;
        Rule rule;
        rule.trigger = name->trigger;
        rule.what = Watches(rule.trigger) ? parts[1] : L"";
        rule.scene = lighting::ready_scenes::FromStored(parts[2], lighting::Engine::CleanPresetName);
        rule.output = parts[3];
        rule.input = parts[4];
        if ((Watches(rule.trigger) && rule.what.empty())
            || std::any_of(rules.begin(), rules.end(), [&rule](const Rule& r) { return SameEvent(r, rule); }))
            continue;
        rules.push_back(std::move(rule));
    }
    // A rule with nothing to do (written by hand) is left out
    rules.erase(std::remove_if(rules.begin(), rules.end(),
                               [](const Rule& r) { return r.scene.empty() && r.output.empty() && r.input.empty(); }),
                rules.end());
    return rules;
}

void Save(const std::vector<Rule>& all)
{
    std::vector<Rule> rules;
    std::wstring events;
    for (const auto& rule : all) {
        if (rule.trigger == Trigger::Time) {
            rules.push_back(rule);
            continue;
        }
        for (const auto& n : kEventNames)
            if (n.trigger == rule.trigger) {
                events += std::wstring(n.stored) + L'\t' + rule.what + L'\t' + rule.scene + L'\t' + rule.output + L'\t' + rule.input;
                events += L'\0';
            }
    }
    if (events.empty())
        RegDeleteKeyValueW(settings::UserHive(), app_ids::settings_key, kEventsValue);
    else
        WriteText(kEventsValue, REG_MULTI_SZ, events);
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

static HWND open_window = nullptr; // the window below, while it is open

bool RenameScene(const std::wstring& from, const std::wstring& to)
{
    std::vector<Rule> rules = Load();
    if (!RenameIn(rules, from, to))
        return false;
    Save(rules);
    // The window has its own copy of the rules, with the old name, and would write that back
    // (nothing is lost with it: each rule is stored as it is added)
    if (open_window)
        PostMessageW(open_window, WM_COMMAND, IDCANCEL, 0);
    return true;
}

//---------------------------------------------------------------------------------------------
// Applying

namespace {

void SplitRules(std::vector<Rule> all, std::vector<Rule>& by_time, std::vector<Rule>& on_events)
{
    by_time.clear();
    on_events.clear();
    for (auto& r : all)
        (r.trigger == Trigger::Time ? by_time : on_events).push_back(std::move(r));
}

} // namespace

std::wstring WhenText(const Rule& rule, const std::function<std::wstring(const std::wstring&)>& device)
{
    switch (rule.trigger) {
    case Trigger::Time:
        return TimeText(rule.minute);
    case Trigger::ProgramStarts:
        return lang::Fill(T(L"When %1 starts"), { rule.what }); // lang: %1 is a program, "game.exe"
    case Trigger::ProgramCloses:
        return lang::Fill(T(L"When %1 closes"), { rule.what }); // lang: %1 is a program, "game.exe"
    case Trigger::Locked:
        return T(L"When the PC locks");
    case Trigger::Unlocked:
        return T(L"When the PC unlocks");
    case Trigger::DeviceConnects:
        return lang::Fill(T(L"When %1 connects"), { device(rule.what) }); // lang: %1 is a sound device
    }
    return {};
}

Scheduler::Scheduler(const Wiring& wiring_)
    : wiring(wiring_)
{
    SplitRules(Load(), rules, events);
    UpdateTimer();
}

Scheduler::~Scheduler()
{
    KillTimer(wiring.window, wiring.timer);
    if (wiring.program_timer)
        KillTimer(wiring.window, wiring.program_timer);
}

void Scheduler::RulesChanged()
{
    SplitRules(Load(), rules, events);
    looked = false;
    running.clear();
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
    if (wiring.program_timer) {
        if (std::any_of(events.begin(), events.end(), [](const Rule& r) { return IsProgram(r.trigger); }))
            SetTimer(wiring.window, wiring.program_timer, 2000, nullptr);
        else
            KillTimer(wiring.window, wiring.program_timer);
    }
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
    std::wstring applied = ReadText(kAppliedValue, RRF_RT_REG_SZ);
    SYSTEMTIME now;
    GetLocalTime(&now);
    if (_wcsicmp(key.c_str(), applied.c_str()) == 0 || StillAhead(applied, now))
        return false;
    // Taken as done whatever happens next: a scene that fails isn't tried every minute
    WriteText(kAppliedValue, REG_SZ, key);
    return Apply(*o.rule, TimeText(o.rule->minute), engine, audio);
}

/// The rule's devices and scene; `name` says which rule in the log (never a program's or a
/// device's name: "07:00", "a program starting")
bool Scheduler::Apply(const Rule& rule, const std::wstring& name, lighting::Engine& engine, audio::Service* audio)
{
    bool applied = false;
    // The devices first (a device that isn't there now is left out: Windows can't use it)
    if (audio) {
        for (const auto& [id, what] : { std::pair { rule.output, "output" }, std::pair { rule.input, "input" } }) {
            if (id.empty())
                continue;
            const audio::Device* device = audio->Find(id);
            bool set = device && device->state == audio::State::Active
                && (device->default_audio || audio->SetDefault(id, audio::Role::Audio));
            hdrlog::Write(set ? "Scenes: the %s device for %ls set" : "Scenes: the %s device for %ls isn't there", what, name.c_str());
            applied = set || applied;
        }
    }
    std::wstring scene = lighting::ready_scenes::Resolve(engine.ListPresets(), rule.scene);
    if (scene.empty()) {
        if (!rule.scene.empty())
            hdrlog::Write("Scenes: the scene for %ls doesn't exist any more", name.c_str());
        return applied;
    }
    const lighting::SceneResult result = engine.ApplyPreset(scene);
    const bool lit = result != lighting::SceneResult::Failed;
    hdrlog::Write(result == lighting::SceneResult::NothingOn ? "Scenes: the scene for %ls applied (no device is switched on)"
                      : lit                                  ? "Scenes: the scene for %ls applied"
                                                             : "Scenes: the scene for %ls couldn't be applied",
                  name.c_str());
    return lit || applied;
}

bool Scheduler::Happened(Trigger trigger, const std::wstring& what, lighting::Engine& engine, audio::Service* audio)
{
    static const wchar_t* const names[] = { L"a time", L"a program starting", L"a program closing", L"the PC locking",
                                            L"the PC unlocking", L"a device connecting" };
    bool applied = false;
    for (const Rule& r : events)
        if (r.trigger == trigger && (!Watches(trigger) || _wcsicmp(r.what.c_str(), what.c_str()) == 0))
            applied |= Apply(r, names[int(trigger)], engine, audio);
    return applied;
}

bool Scheduler::LookAtPrograms(lighting::Engine& engine, audio::Service* audio)
{
    std::set<std::wstring> watched;
    for (const Rule& r : events)
        if (IsProgram(r.trigger))
            watched.insert(Lower(r.what));
    if (watched.empty())
        return false;
    std::set<std::wstring> now;
    bool any = false; // (none at all: Windows didn't say, which is no program closing)
    processes::ForEachOwn([&](const wchar_t* file) {
        any = true;
        if (std::wstring name = Lower(file); watched.count(name))
            now.insert(name);
        return true;
    });
    if (!any)
        return false;
    // The first look only learns what runs: a program running already hasn't just started
    if (!looked) {
        looked = true;
        running = std::move(now);
        return false;
    }
    bool applied = false;
    for (const auto& name : now)
        if (!running.count(name))
            applied |= Happened(Trigger::ProgramStarts, name, engine, audio);
    for (const auto& name : running)
        if (!now.count(name))
            applied |= Happened(Trigger::ProgramCloses, name, engine, audio);
    running = std::move(now);
    return applied;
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
    string(lang::DialogFace());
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
    ID_WHEN,
    ID_TIME,
    ID_PROGRAM,
    ID_DEVICE,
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
    std::vector<std::wstring> scenes; ///< as they were when the window opened, then the ready ones
    size_t saved = 0;                 ///< how many of them the user saved
    bool lights = true;               ///< this PC has, or has had, lighting
    AudioDevices devices;             ///< the same
    std::vector<std::wstring> device_ids; ///< the "When a device connects" list's devices, in its order
    const std::function<void()>* changed = nullptr;

    /// An audio device's name, for the list
    std::wstring DeviceName(const std::wstring& id) const
    {
        for (const auto* list : { &devices.outputs, &devices.inputs })
            for (const auto& d : *list)
                if (d.first == id)
                    return d.second;
        return T(L"a device not currently connected"); // lang: in place of a device's name: "When ... connects", "Sound: ..."
    }

    Trigger When() const
    {
        LRESULT at = SendDlgItemMessageW(hwnd, ID_WHEN, CB_GETCURSEL, 0, 0);
        return at >= 0 && at <= LRESULT(Trigger::DeviceConnects) ? Trigger(at) : Trigger::Time;
    }

    /// The control for what the chosen trigger watches: the time, a program, a device (none for
    /// locking and unlocking)
    void ShowWhat()
    {
        Trigger t = When();
        ShowWindow(GetDlgItem(hwnd, ID_TIME), t == Trigger::Time ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(hwnd, ID_PROGRAM), t == Trigger::ProgramStarts || t == Trigger::ProgramCloses ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(hwnd, ID_DEVICE), t == Trigger::DeviceConnects ? SW_SHOW : SW_HIDE);
    }

    int Scale(int v) const { return MulDiv(v, dpi, 96); }

    HWND Child(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex_style = 0)
    {
        HWND h = CreateWindowExW(ex_style, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_module, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return h;
    }

    int Selected() const { return ListView_GetNextItem(list, -1, LVNI_SELECTED); }

    /// The height of a row with a drop-down list, and of a button: the other settings windows' (see window_parts::Measure)
    int RowHeight() const
    {
        int row = window_parts::Measure(hwnd, font).height;
        return row ? row : Scale(26);
    }

    /// Fonts for the window's DPI, the program's icon and the size, in the middle of the display,
    /// as the windows of HdrPrograms.cpp have them
    void Begin(HWND dlg, int width, int height)
    {
        hwnd = dlg;
        window_parts::ShowProgramIcon(hwnd);
        dark_window::Follow(hwnd);
        // On a move to a monitor with another scale the window rescales itself (Rescale), with
        // its own font: the dialog manager, which would resize it and give every control the
        // dialog's font, is kept out of it
        SetDialogDpiChangeBehavior(hwnd, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
        dpi = GetDpiForWindow(hwnd);
        NONCLIENTMETRICSW ncm {};
        ncm.cbSize = sizeof(ncm);
        SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
        font = lang::UiFont(ncm.lfMessageFont);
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
        Begin(dlg, 560, 396);
        bool have_scenes = !scenes.empty();
        bool have_any = have_scenes || !devices.outputs.empty() || !devices.inputs.empty();
        Child(L"STATIC", T(L"Each scene is applied at its time or event, along with the sound device and microphone chosen "
                           L"for it. Changes you make by hand stay until the next one."),
              0, ID_INTRO);
        // Created in tab order
        list = Child(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOCOLUMNHEADER | WS_TABSTOP, ID_LIST,
                     WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW col = {};
        col.mask = LVCF_WIDTH;
        col.cx = Scale(200);
        ListView_InsertColumn(list, 0, &col);
        Child(WC_BUTTONW, T(L"Remove"), BS_PUSHBUTTON | WS_TABSTOP, ID_REMOVE);
        Child(L"STATIC", T(L"When:"), SS_CENTERIMAGE, ID_TIME_LABEL); // lang: before a list: "At a time", "When a program starts"...; max 12
        HWND when = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_WHEN);
        // lang: what a scene is applied at; max 34
        for (const wchar_t* text : { T(L"At a time"), T(L"When a program starts"), T(L"When a program closes"), T(L"When the PC locks"),
                                     T(L"When the PC unlocks"), T(L"When a device connects") }) // lang: max 34
            SendMessageW(when, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
        SendMessageW(when, CB_SETCURSEL, 0, 0);
        HWND time = Child(DATETIMEPICK_CLASSW, L"", DTS_TIMEFORMAT | DTS_UPDOWN | WS_TABSTOP, ID_TIME);
        DateTime_SetFormat(time, L"HH:mm");
        // The programs running now to pick from, or a name typed in
        HWND program = Child(WC_COMBOBOXW, L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | CBS_SORT | WS_VSCROLL | WS_TABSTOP, ID_PROGRAM);
        {
            std::set<std::wstring> names;
            HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snapshot != INVALID_HANDLE_VALUE) {
                PROCESSENTRY32W entry {};
                entry.dwSize = sizeof(entry);
                for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
                    std::wstring name = entry.szExeFile;
                    if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0 && entry.th32ProcessID > 4)
                        names.insert(name);
                }
                CloseHandle(snapshot);
            }
            for (const auto& n : names)
                SendMessageW(program, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(n.c_str()));
            SendMessageW(program, CB_SETCUEBANNER, 0, reinterpret_cast<LPARAM>(L"game.exe"));
        }
        HWND device = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_DEVICE);
        for (const auto& [list, kind] : { std::pair { &devices.outputs, T(L"Sound: %1") }, std::pair { &devices.inputs, T(L"Mic: %1") } }) // lang: %1 is a sound device, a microphone
            for (const auto& d : *list) {
                std::wstring text = lang::Fill(kind, { d.second });
                SendMessageW(device, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
                device_ids.push_back(d.first);
            }
        SendMessageW(device, CB_SETCURSEL, 0, 0);
        Child(L"STATIC", T(L"Scene:"), SS_CENTERIMAGE, ID_SCENE_LABEL); // lang: before a list; max 12
        // (in the order lists: the first entry leaves that part as it is)
        auto choices = [this](int id, const wchar_t* first, auto&& add) {
            HWND c = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, id);
            SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(first));
            add(c);
            return c;
        };
        HWND combo = choices(ID_SCENE, T(L"No change"), [this](HWND c) {
            for (const auto& s : scenes)
                SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(lighting::ready_scenes::Shown(s).c_str()));
        });
        SendMessageW(combo, CB_SETCURSEL, saved ? 1 : 0, 0);
        Child(L"STATIC", T(L"Sound:"), SS_CENTERIMAGE, ID_OUTPUT_LABEL); // lang: before a list of speakers and the like; max 12
        HWND output = choices(ID_OUTPUT, T(L"No change"), [this](HWND c) {
            for (const auto& d : devices.outputs)
                SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(d.second.c_str()));
        });
        SendMessageW(output, CB_SETCURSEL, 0, 0);
        Child(L"STATIC", T(L"Mic:"), SS_CENTERIMAGE, ID_INPUT_LABEL); // lang: before a list of microphones; max 12
        HWND input = choices(ID_INPUT, T(L"No change"), [this](HWND c) {
            for (const auto& d : devices.inputs)
                SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(d.second.c_str()));
        });
        SendMessageW(input, CB_SETCURSEL, 0, 0);
        Child(WC_BUTTONW, T(L"Add"), (have_any ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON) | WS_TABSTOP, ID_ADD);
        Child(L"STATIC",
              !lights     ? T(L"Scenes need a lighting device. Sound and Mic work without one.") // lang: Sound and Mic: the lists above
                  : saved ? L""
                          : T(L"Save your own scenes with Scenes… on the Lighting page."),
              SS_CENTERIMAGE, ID_NOTE);
        Child(WC_BUTTONW, T(L"Close"), (have_any ? BS_PUSHBUTTON : BS_DEFPUSHBUTTON) | WS_TABSTOP, ID_CLOSE);
        // Enter adds what was just picked; with nothing to pick it closes
        SendMessageW(hwnd, DM_SETDEFID, have_any ? ID_ADD : ID_CLOSE, 0);
        EnableWindow(combo, have_scenes);
        EnableWindow(output, !devices.outputs.empty());
        EnableWindow(input, !devices.inputs.empty());
        EnableWindow(GetDlgItem(hwnd, ID_ADD), have_any);
        rules = Load();
        Layout();
        ShowWhat();
        FillList(rules.empty() ? -1 : 0);
        SetFocus(have_any ? when : rules.empty() ? GetDlgItem(hwnd, ID_CLOSE) : list);
    }

    void Layout()
    {
        dpi = GetDpiForWindow(hwnd);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right, h = rc.bottom, m = Scale(12), row = RowHeight(), gap = Scale(8), bw = Scale(90);
        for (int id : { ID_REMOVE, ID_ADD, ID_CLOSE })
            bw = window_parts::WidthFor(hwnd, id, bw);
        int intro_h = window_parts::HeightFor(hwnd, ID_INTRO, w - 2 * m, Scale(36));
        MoveWindow(GetDlgItem(hwnd, ID_INTRO), m, m, w - 2 * m, intro_h, TRUE);
        int y = m + intro_h + Scale(8);
        int close_y = h - m - row, audio_y = close_y - 2 * gap - row, add_y = audio_y - gap - row, when_y = add_y - gap - row;
        int list_w = w - 3 * m - bw, list_h = when_y - gap - y;
        MoveWindow(list, m, y, list_w, list_h, TRUE);
        ListView_SetColumnWidth(list, 0, list_w - GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) - Scale(6));
        MoveWindow(GetDlgItem(hwnd, ID_REMOVE), w - m - bw, y, bw, row, TRUE);

        // The rows to add from: when (and the time, the program or the device), then the scene
        // with Add beside it
        int x = m, label_w = Scale(44), time_w = Scale(80), when_w = Scale(170);
        // (the labels' column, wider where the language in use needs it)
        for (int id : { ID_TIME_LABEL, ID_SCENE_LABEL, ID_OUTPUT_LABEL, ID_INPUT_LABEL })
            label_w = window_parts::WidthFor(hwnd, id, label_w);
        int what_right = w - 2 * m - bw;
        // (as wide as its longest choice, with at least as much left for what comes after it)
        // (and the list it drops shows them whole in any case)
        int longest = window_parts::ListWidthFor(hwnd, ID_WHEN, when_w);
        when_w = std::max(when_w, std::min(longest, (what_right - m - label_w - gap) / 2));
        SendDlgItemMessageW(hwnd, ID_WHEN, CB_SETDROPPEDWIDTH, WPARAM(longest), 0);
        MoveWindow(GetDlgItem(hwnd, ID_TIME_LABEL), x, when_y, label_w, row, TRUE);
        x += label_w;
        MoveWindow(GetDlgItem(hwnd, ID_WHEN), x, when_y, when_w, Scale(200), TRUE);
        x += when_w + gap;
        MoveWindow(GetDlgItem(hwnd, ID_TIME), x, when_y, time_w, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_PROGRAM), x, when_y, what_right - x, Scale(240), TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_DEVICE), x, when_y, what_right - x, Scale(240), TRUE);
        x = m;
        MoveWindow(GetDlgItem(hwnd, ID_SCENE_LABEL), x, add_y, label_w, row, TRUE);
        x += label_w;
        // A drop-down list's height includes the list it drops
        MoveWindow(GetDlgItem(hwnd, ID_SCENE), x, add_y, w - 2 * m - bw - x, Scale(200), TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_ADD), w - m - bw, add_y, bw, row, TRUE);

        // Under it, the devices: Sound, then Mic, each half of what is left
        x = m;
        int half = (w - 2 * m - bw - 2 * gap) / 2 - label_w;
        MoveWindow(GetDlgItem(hwnd, ID_OUTPUT_LABEL), x, audio_y, label_w, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_OUTPUT), x + label_w, audio_y, half, Scale(200), TRUE);
        x += label_w + half + 2 * gap;
        MoveWindow(GetDlgItem(hwnd, ID_INPUT_LABEL), x, audio_y, label_w, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_INPUT), x + label_w, audio_y, w - 2 * m - bw - x - label_w, Scale(200), TRUE);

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
        auto name = [this](const std::vector<std::pair<std::wstring, std::wstring>>&, const std::wstring& id) {
            return DeviceName(id);
        };
        for (size_t i = 0; i < rules.size(); i++) {
            const Rule& r = rules[i];
            // "07:00  Day  ·  Sound: Arctis Nova Pro Wireless  ·  Mic: …", only the parts it has
            std::wstring parts;
            auto part = [&parts](const std::wstring& p) { parts += (parts.empty() ? L"" : L"  ·  ") + p; };
            if (!r.scene.empty()) {
                const std::wstring scene = lighting::ready_scenes::Resolve(scenes, r.scene);
                part(scene.empty() ? lang::Fill(T(L"%1 (scene deleted)"), { lighting::ready_scenes::IsReference(r.scene) ? r.scene.substr(1) : r.scene }) // lang: %1 is a scene's name
                                   : lighting::ready_scenes::Shown(scene));
            }
            if (!r.output.empty())
                part(lang::Fill(T(L"Sound: %1"), { name(devices.outputs, r.output) }));
            if (!r.input.empty())
                part(lang::Fill(T(L"Mic: %1"), { name(devices.inputs, r.input) }));
            std::wstring text = WhenText(r, [this](const std::wstring& id) { return DeviceName(id); }) + L"  " + parts;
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
        Rule rule;
        rule.trigger = When();
        if (rule.trigger == Trigger::Time) {
            SYSTEMTIME st {};
            if (DateTime_GetSystemtime(GetDlgItem(hwnd, ID_TIME), &st) != GDT_VALID)
                return;
            rule.minute = st.wHour * 60 + st.wMinute;
        } else if (rule.trigger == Trigger::ProgramStarts || rule.trigger == Trigger::ProgramCloses) {
            wchar_t text[MAX_PATH] = {};
            GetDlgItemTextW(hwnd, ID_PROGRAM, text, int(std::size(text)));
            std::wstring name = text;
            // A file name only ("C:\Games\game.exe" or "game": game.exe)
            if (size_t slash = name.find_last_of(L"\\/"); slash != std::wstring::npos)
                name = name.substr(slash + 1);
            while (!name.empty() && iswspace(name.back()))
                name.pop_back();
            while (!name.empty() && iswspace(name.front()))
                name.erase(0, 1);
            if (!name.empty() && name.find(L'.') == std::wstring::npos)
                name += L".exe";
            if (name.empty() || name.find(L'\t') != std::wstring::npos) {
                MessageBeep(MB_OK);
                SetFocus(GetDlgItem(hwnd, ID_PROGRAM));
                return;
            }
            rule.what = name;
        } else if (rule.trigger == Trigger::DeviceConnects) {
            LRESULT at = SendDlgItemMessageW(hwnd, ID_DEVICE, CB_GETCURSEL, 0, 0);
            if (at < 0 || size_t(at) >= device_ids.size()) {
                MessageBeep(MB_OK);
                return;
            }
            rule.what = device_ids[size_t(at)];
        }
        rule.scene = scene == SIZE_MAX ? L"" : scenes[scene];
        rule.output = output == SIZE_MAX ? L"" : devices.outputs[output].first;
        rule.input = input == SIZE_MAX ? L"" : devices.inputs[input].first;
        // Nothing picked: nothing to add
        if (rule.scene.empty() && rule.output.empty() && rule.input.empty()) {
            MessageBeep(MB_OK);
            return;
        }
        // One scene a time, and one an event: a time or event listed already gets the new one.
        // The times stay sorted, the events after them in the order they were added.
        auto same = [&rule](const Rule& r) {
            return rule.trigger == Trigger::Time ? r.trigger == Trigger::Time && r.minute == rule.minute : SameEvent(r, rule);
        };
        auto at = std::find_if(rules.begin(), rules.end(), same);
        if (at != rules.end()) {
            *at = rule;
        } else {
            rules.push_back(rule);
            std::stable_sort(rules.begin(), rules.end(), [](const Rule& a, const Rule& b) {
                bool ta = a.trigger == Trigger::Time, tb = b.trigger == Trigger::Time;
                if (ta != tb)
                    return ta;
                return ta && a.minute < b.minute;
            });
            at = std::find_if(rules.begin(), rules.end(), same);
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
        case ID_WHEN:
            if (HIWORD(wParam) == CBN_SELCHANGE)
                w->ShowWhat();
            return TRUE;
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
            else if (code == LVN_GETEMPTYMARKUP) {
                window_parts::EmptyListText(lParam, T(L"Nothing yet: choose when and what below, then Add"));
                SetWindowLongPtrW(dlg, DWLP_MSGRESULT, TRUE);
                return TRUE;
            }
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

void Show(HWND owner, const lighting::Engine& engine, const AudioDevices& devices, const std::function<void()>& changed, bool lights)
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
    window.lights = lights;
    window.scenes = engine.ListPresets();
    window.saved = window.scenes.size();
    for (const auto& ready : lighting::ready_scenes::All())
        window.scenes.push_back(lighting::ready_scenes::Reference(ready));
    window.devices = devices;
    window.changed = &changed;
    RunDialog(owner, T(L"Lightswitch — Scenes by time and event"), WindowProc, &window);
}

} // namespace scene_times
