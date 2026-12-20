// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "HdrPrograms.hpp"

#include "AppIds.h"
#include "Modal.hpp"
#include "Settings.hpp"
#include "WindowParts.hpp"
#include "lighting/Log.hpp"

#include <algorithm>

#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include <wtsapi32.h>

namespace hdr_programs {

namespace {

/// REG_MULTI_SZ under the settings key: one file name per string
const wchar_t kValue[] = L"HdrPrograms";
/// A game takes longer than this to start, and HDR a moment to switch
constexpr UINT kPollMs = 3000;

/// The file name of a path, without the spaces around it
std::wstring FileNameOf(const std::wstring& path)
{
    size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    size_t first = name.find_first_not_of(L' ');
    if (first == std::wstring::npos)
        return {};
    return name.substr(first, name.find_last_not_of(L' ') - first + 1);
}

bool Listed(const std::vector<std::wstring>& names, const wchar_t* file)
{
    return std::any_of(names.begin(), names.end(), [file](const std::wstring& n) { return _wcsicmp(n.c_str(), file) == 0; });
}

/// A screen saver shows (Windows refuses to switch HDR then, as on the lock screen)
bool ScreenSaverRuns()
{
    BOOL runs = FALSE;
    return SystemParametersInfoW(SPI_GETSCREENSAVERRUNNING, 0, &runs, 0) && runs;
}

/// Calls `each` with the id and file name of every running process, until it returns false
template <typename F>
void ForEachProcess(F each)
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
void ForEachOwnProcess(F each)
{
    DWORD own = 0;
    WTS_PROCESS_INFOW* list = nullptr;
    DWORD count = 0;
    if (ProcessIdToSessionId(GetCurrentProcessId(), &own) && WTSEnumerateProcessesW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &list, &count)) {
        for (DWORD i = 0; i < count; i++)
            if (list[i].SessionId == own && list[i].pProcessName && !each(list[i].pProcessName))
                break;
        WTSFreeMemory(list);
        return;
    }
    ForEachProcess([&each](DWORD, const wchar_t* file) { return each(file); });
}

} // namespace

//---------------------------------------------------------------------------------------------
// The list

std::vector<std::wstring> Load()
{
    std::vector<std::wstring> names;
    DWORD size = 0;
    if (RegGetValueW(settings::UserHive(), app_ids::settings_key, kValue, RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size)
            != ERROR_SUCCESS
        || size == 0)
        return names;
    std::vector<wchar_t> data(size / sizeof(wchar_t) + 2);
    size = DWORD(data.size() * sizeof(wchar_t));
    if (RegGetValueW(settings::UserHive(), app_ids::settings_key, kValue, RRF_RT_REG_MULTI_SZ, nullptr, data.data(), &size)
        != ERROR_SUCCESS)
        return names;
    data.back() = 0;
    // Written by hand, the value may hold paths, blanks or the same name twice
    for (const wchar_t* s = data.data(); *s; s += wcslen(s) + 1) {
        std::wstring name = FileNameOf(s);
        if (!name.empty() && !Listed(names, name.c_str()))
            names.push_back(std::move(name));
    }
    return names;
}

void Save(const std::vector<std::wstring>& names)
{
    if (names.empty()) {
        RegDeleteKeyValueW(settings::UserHive(), app_ids::settings_key, kValue);
        return;
    }
    std::wstring data;
    for (const auto& name : names) {
        data += name;
        data += L'\0';
    }
    data += L'\0';
    HKEY key = nullptr;
    if (RegCreateKeyExW(settings::UserHive(), app_ids::settings_key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr)
        != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, kValue, 0, REG_MULTI_SZ, reinterpret_cast<const BYTE*>(data.c_str()), DWORD(data.size() * sizeof(wchar_t)));
    RegCloseKey(key);
}

//---------------------------------------------------------------------------------------------
// Watching

Watcher::Watcher(const Wiring& wiring_)
    : wiring(wiring_)
{
    ListChanged();
}

Watcher::~Watcher()
{
    KillTimer(wiring.window, wiring.timer);
}

void Watcher::ListChanged()
{
    names = Load();
    UpdateTimer();
}

/// Looks while there is something to look for, or a switch of its own to undo (the program
/// that HDR was switched on for may have been taken off the list while it ran)
void Watcher::UpdateTimer()
{
    bool wanted = !names.empty() || switched_on || off_owed;
    if (!wanted)
        running.clear();
    if (wanted == ticking)
        return;
    ticking = wanted;
    if (wanted)
        SetTimer(wiring.window, wiring.timer, kPollMs, nullptr);
    else
        KillTimer(wiring.window, wiring.timer);
}

std::optional<bool> Watcher::OnTimer(hdrctl::State hdr, bool switching)
{
    // A switch under way (from here or from the user) is left to finish; the next look decides
    if (switching)
        return std::nullopt;
    std::wstring seen;
    if (!names.empty())
        ForEachOwnProcess([&](const wchar_t* file) {
            if (!Listed(names, file))
                return true;
            seen = file;
            return false;
        });

    if (!seen.empty()) {
        bool appeared = running.empty();
        running = seen;
        // HDR that is on already, or that no display can show, is not this one's business
        if (!appeared || hdr != hdrctl::State::Off)
            return std::nullopt;
        hdrlog::Write("HDR for programs: %ls is running; switching HDR on", running.c_str());
        switched_on = true;
        own_switch = true;
        UpdateTimer();
        return true;
    }
    if (running.empty()) {
        // The switch back off that Windows refused (it does while the lock screen or a screen
        // saver shows) is tried again once the PC is in use, unless HDR is off by now
        if (!off_owed || locked || ScreenSaverRuns())
            return std::nullopt;
        off_owed = false;
        UpdateTimer();
        if (hdr != hdrctl::State::On)
            return std::nullopt;
        hdrlog::Write("HDR for programs: switching HDR off again, as Windows refused it before");
        own_switch = undoing = retrying = true;
        return false;
    }

    // The last listed program has ended
    std::wstring ended = std::move(running);
    running.clear();
    bool ours = switched_on;
    switched_on = false;
    UpdateTimer();
    if (!ours)
        return std::nullopt;
    if (hdr == hdrctl::State::On) {
        hdrlog::Write("HDR for programs: %ls has ended; switching HDR off again", ended.c_str());
        own_switch = undoing = true;
        return false;
    }
    if (hdr == hdrctl::State::Off)
        hdrlog::Write("HDR for programs: %ls has ended; HDR was switched off by hand meanwhile and is left off", ended.c_str());
    return std::nullopt;
}

void Watcher::SwitchFinished(bool switched)
{
    if (!own_switch)
        return;
    own_switch = false;
    bool undo = undoing, retry = retrying;
    undoing = retrying = false;
    // The switch back off refused: tried again later, once more if the PC was in use already
    if (undo && !switched && (!retry || locked || ScreenSaverRuns())) {
        off_owed = true;
        UpdateTimer();
    }
    // Windows refused: HDR is as it was, and there is nothing to undo later
    if (!switched && switched_on) {
        switched_on = false;
        UpdateTimer();
    }
}

void Watcher::UserSwitched()
{
    if (off_owed) {
        off_owed = false;
        UpdateTimer();
    }
    if (!switched_on)
        return;
    switched_on = false;
    hdrlog::Write("HDR for programs: HDR was switched by hand while %ls ran; it is left as it is", running.c_str());
    UpdateTimer();
}

void Watcher::SessionLocked(bool locked_)
{
    locked = locked_;
}

//---------------------------------------------------------------------------------------------
// The window

namespace {

/**
 * An empty dialog frame from an in-memory template, as Presets.cpp builds its name prompt; the
 * controls are made in WM_INITDIALOG, as in the small windows of Lighting setup. A dialog
 * rather than a window class of its own: its loop gives the tab order, Escape and the default
 * button, and a quit meanwhile closes it (modal::CloseTopmost).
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

/// What both windows share: the font, DPI scaling, the size
struct Frame
{
    HWND hwnd = nullptr;
    HFONT font = nullptr;
    UINT dpi = 96;

    int Scale(int v) const { return MulDiv(v, dpi, 96); }

    HWND Child(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex_style = 0)
    {
        HWND h = CreateWindowExW(ex_style, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_module, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return h;
    }

    /// Fonts for the window's DPI, the program's icon, and a client area of `width` by `height`
    /// (at 96 DPI) in the middle of the display the window is on. The title bar stays light, as
    /// the window is.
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

    /// Moved to a monitor with another scale: the font at that scale for every control, and the
    /// window where Windows puts it (the window then lays itself out)
    void Rescale(UINT new_dpi, const RECT& suggested)
    {
        dpi = new_dpi;
        font = window_parts::Refont(hwnd, font, dpi);
        SetWindowPos(hwnd, nullptr, suggested.left, suggested.top, suggested.right - suggested.left,
                     suggested.bottom - suggested.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void End()
    {
        if (font)
            DeleteObject(font);
        font = nullptr;
    }
};

//---------------------------------------------------------------------------------------------
// "Add a running program…": the programs that have a window open now

enum
{
    ID_PICK_INTRO = 500,
    ID_PICK_LIST,
    ID_PICK_ADD,
};

struct Running
{
    std::wstring title, file;
};

/// The windows a user would call open (visible, not owned, not tool windows, not cloaked on
/// another virtual desktop), with the file name of their program; this program's own left out
std::vector<Running> RunningWindows()
{
    std::vector<std::pair<DWORD, std::wstring>> files;
    ForEachProcess([&files](DWORD pid, const wchar_t* file) {
        files.push_back({ pid, file });
        return true;
    });
    struct Search
    {
        const std::vector<std::pair<DWORD, std::wstring>>* files;
        std::vector<Running> found;
    } search { &files, {} };
    EnumWindows(
        [](HWND w, LPARAM param) -> BOOL {
            auto* s = reinterpret_cast<Search*>(param);
            if (!IsWindowVisible(w) || GetWindow(w, GW_OWNER) || (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
                return TRUE;
            DWORD cloaked = 0;
            if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
                return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            if (pid == GetCurrentProcessId())
                return TRUE;
            wchar_t title[256] = {};
            if (GetWindowTextW(w, title, int(std::size(title))) <= 0)
                return TRUE;
            for (const auto& [id, file] : *s->files)
                if (id == pid) {
                    s->found.push_back({ title, file });
                    break;
                }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return std::move(search.found);
}

struct Picker : Frame
{
    HWND list = nullptr;
    std::vector<Running> windows;
    std::wstring chosen;

    int Selected() const { return ListView_GetNextItem(list, -1, LVNI_SELECTED); }

    void Create(HWND dlg)
    {
        Begin(dlg, 520, 340);
        Child(L"STATIC", L"Pick a program by one of its windows:", 0, ID_PICK_INTRO);
        list = Child(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP, ID_PICK_LIST, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        const wchar_t* headers[] = { L"Window", L"Program" };
        for (int i = 0; i < 2; i++) {
            LVCOLUMNW col = {};
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.pszText = const_cast<wchar_t*>(headers[i]);
            col.cx = Scale(100);
            ListView_InsertColumn(list, i, &col);
        }
        Child(WC_BUTTONW, L"Add", BS_DEFPUSHBUTTON | WS_TABSTOP, ID_PICK_ADD);
        Child(WC_BUTTONW, L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL);
        SendMessageW(hwnd, DM_SETDEFID, ID_PICK_ADD, 0);
        windows = RunningWindows();
        for (size_t i = 0; i < windows.size(); i++) {
            LVITEMW item = {};
            item.mask = LVIF_TEXT;
            item.iItem = int(i);
            item.pszText = windows[i].title.data();
            ListView_InsertItem(list, &item);
            ListView_SetItemText(list, int(i), 1, windows[i].file.data());
        }
        if (!windows.empty())
            ListView_SetItemState(list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        Layout();
        UpdateButtons();
        SetFocus(list);
    }

    void Layout()
    {
        dpi = GetDpiForWindow(hwnd);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right, h = rc.bottom, m = Scale(12), row = Scale(26), gap = Scale(8), bw = Scale(90);
        MoveWindow(GetDlgItem(hwnd, ID_PICK_INTRO), m, m, w - 2 * m, Scale(20), TRUE);
        int y = m + Scale(26);
        int list_w = w - 2 * m, list_h = h - y - m - row - gap;
        MoveWindow(list, m, y, list_w, list_h, TRUE);
        int file_w = Scale(150);
        ListView_SetColumnWidth(list, 1, file_w);
        ListView_SetColumnWidth(list, 0, list_w - file_w - GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) - Scale(6));
        MoveWindow(GetDlgItem(hwnd, IDCANCEL), w - m - bw, h - m - row, bw, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_PICK_ADD), w - m - 2 * bw - gap, h - m - row, bw, row, TRUE);
    }

    void UpdateButtons() { EnableWindow(GetDlgItem(hwnd, ID_PICK_ADD), Selected() >= 0); }

    void Choose()
    {
        int sel = Selected();
        if (sel < 0 || sel >= int(windows.size()))
            return;
        chosen = windows[sel].file;
        EndDialog(hwnd, IDOK);
    }
};

INT_PTR CALLBACK PickerProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    auto* p = reinterpret_cast<Picker*>(GetWindowLongPtrW(dlg, DWLP_USER));
    switch (msg) {
    case WM_INITDIALOG:
        SetWindowLongPtrW(dlg, DWLP_USER, lParam);
        reinterpret_cast<Picker*>(lParam)->Create(dlg);
        return FALSE; // focus set in Create
    case WM_SIZE:
        if (p && p->list)
            p->Layout();
        return TRUE;
    case WM_DPICHANGED:
        if (p && p->list) {
            p->Rescale(HIWORD(wParam), *reinterpret_cast<const RECT*>(lParam));
            p->Layout();
        }
        return TRUE;
    case WM_COMMAND:
        if (!p)
            break;
        if (LOWORD(wParam) == ID_PICK_ADD || LOWORD(wParam) == IDOK) {
            p->Choose();
            return TRUE;
        }
        if (LOWORD(wParam) == IDCANCEL) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        break;
    case WM_NOTIFY:
        if (p && reinterpret_cast<NMHDR*>(lParam)->idFrom == ID_PICK_LIST) {
            UINT code = reinterpret_cast<NMHDR*>(lParam)->code;
            if (code == LVN_ITEMCHANGED)
                p->UpdateButtons();
            else if (code == NM_DBLCLK && reinterpret_cast<NMITEMACTIVATE*>(lParam)->iItem >= 0)
                p->Choose();
        }
        return FALSE;
    case WM_DESTROY:
        if (p)
            p->End();
        return TRUE;
    }
    return FALSE;
}

//---------------------------------------------------------------------------------------------
// The list window

enum
{
    ID_INTRO = 600,
    ID_LIST,
    ID_ADD_RUNNING,
    ID_ADD_FILE,
    ID_REMOVE,
    ID_CLOSE,
};

struct ListWindow : Frame
{
    HWND list = nullptr;
    std::vector<std::wstring> names;
    const std::function<void()>* changed = nullptr;

    int Selected() const { return ListView_GetNextItem(list, -1, LVNI_SELECTED); }

    void Create(HWND dlg)
    {
        Begin(dlg, 460, 300);
        Child(L"STATIC", L"HDR turns on while any of these programs is running, and goes back to its previous setting when they all close.",
              0, ID_INTRO);
        list = Child(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOCOLUMNHEADER | WS_TABSTOP, ID_LIST,
                     WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW col = {};
        col.mask = LVCF_WIDTH;
        col.cx = Scale(200);
        ListView_InsertColumn(list, 0, &col);
        Child(WC_BUTTONW, L"Add a running program…", BS_PUSHBUTTON | WS_TABSTOP, ID_ADD_RUNNING);
        Child(WC_BUTTONW, L"Add a file…", BS_PUSHBUTTON | WS_TABSTOP, ID_ADD_FILE);
        Child(WC_BUTTONW, L"Remove", BS_PUSHBUTTON | WS_TABSTOP, ID_REMOVE);
        Child(WC_BUTTONW, L"Close", BS_DEFPUSHBUTTON | WS_TABSTOP, ID_CLOSE);
        SendMessageW(hwnd, DM_SETDEFID, ID_CLOSE, 0);
        names = Load();
        std::sort(names.begin(), names.end(), [](const auto& a, const auto& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
        Layout();
        FillList(names.empty() ? -1 : 0);
        SetFocus(names.empty() ? GetDlgItem(hwnd, ID_ADD_RUNNING) : list);
    }

    void Layout()
    {
        dpi = GetDpiForWindow(hwnd);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right, h = rc.bottom, m = Scale(12), row = Scale(26), gap = Scale(8), bw = Scale(170);
        MoveWindow(GetDlgItem(hwnd, ID_INTRO), m, m, w - 2 * m, Scale(36), TRUE);
        int y = m + Scale(44);
        int list_w = w - 3 * m - bw, list_h = h - y - m - row - 2 * gap;
        MoveWindow(list, m, y, list_w, list_h, TRUE);
        ListView_SetColumnWidth(list, 0, list_w - GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) - Scale(6));
        int x = w - m - bw;
        MoveWindow(GetDlgItem(hwnd, ID_ADD_RUNNING), x, y, bw, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_ADD_FILE), x, y + row + gap, bw, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_REMOVE), x, y + 2 * (row + gap), bw, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_CLOSE), w - m - Scale(90), h - m - row, Scale(90), row, TRUE);
    }

    void FillList(int select)
    {
        ListView_DeleteAllItems(list);
        for (size_t i = 0; i < names.size(); i++) {
            LVITEMW item = {};
            item.mask = LVIF_TEXT;
            item.iItem = int(i);
            item.pszText = names[i].data();
            ListView_InsertItem(list, &item);
        }
        if (select >= 0 && select < int(names.size())) {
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

    /// Every change is stored at once, and the watching follows it
    void Store()
    {
        Save(names);
        if (changed && *changed)
            (*changed)();
    }

    void Add(const std::wstring& path)
    {
        std::wstring name = FileNameOf(path);
        if (name.empty())
            return;
        if (!Listed(names, name.c_str())) {
            names.push_back(name);
            std::sort(names.begin(), names.end(), [](const auto& a, const auto& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
            Store();
        }
        auto at = std::find_if(names.begin(), names.end(), [&name](const auto& n) { return _wcsicmp(n.c_str(), name.c_str()) == 0; });
        FillList(int(at - names.begin()));
        SetFocus(list);
    }

    void Remove()
    {
        int sel = Selected();
        if (sel < 0 || sel >= int(names.size()))
            return;
        names.erase(names.begin() + sel);
        Store();
        FillList(std::min(sel, int(names.size()) - 1));
    }

    void AddRunning()
    {
        Picker picker;
        if (RunDialog(hwnd, L"Lightswitch — Add a running program", PickerProc, &picker) == IDOK)
            Add(picker.chosen);
    }

    void AddFile()
    {
        wchar_t file[2048] = {};
        OPENFILENAMEW ofn {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = L"Programs (*.exe)\0*.exe\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = DWORD(std::size(file));
        ofn.lpstrTitle = L"Choose a program to use HDR for";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
        BOOL picked;
        {
            modal::Scope scope;
            picked = GetOpenFileNameW(&ofn);
        }
        if (picked)
            Add(file);
    }
};

HWND open_window = nullptr;

INT_PTR CALLBACK ListProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    auto* w = reinterpret_cast<ListWindow*>(GetWindowLongPtrW(dlg, DWLP_USER));
    switch (msg) {
    case WM_INITDIALOG:
        SetWindowLongPtrW(dlg, DWLP_USER, lParam);
        open_window = dlg;
        reinterpret_cast<ListWindow*>(lParam)->Create(dlg);
        SetForegroundWindow(dlg);
        return FALSE; // focus set in Create
    case WM_SIZE:
        if (w && w->list)
            w->Layout();
        return TRUE;
    case WM_DPICHANGED:
        if (w && w->list) {
            w->Rescale(HIWORD(wParam), *reinterpret_cast<const RECT*>(lParam));
            w->Layout();
        }
        return TRUE;
    case WM_COMMAND:
        if (!w)
            break;
        switch (LOWORD(wParam)) {
        case ID_ADD_RUNNING:
            w->AddRunning();
            return TRUE;
        case ID_ADD_FILE:
            w->AddFile();
            return TRUE;
        case ID_REMOVE:
            w->Remove();
            return TRUE;
        case ID_CLOSE:
        case IDOK:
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

void Show(HWND owner, const std::function<void()>& changed)
{
    // Asked for again from the menu while it is open: the one that is open comes forward
    if (open_window) {
        SetForegroundWindow(GetLastActivePopup(open_window));
        return;
    }
    ListWindow window;
    window.changed = &changed;
    RunDialog(owner, L"Lightswitch — HDR for programs", ListProc, &window);
}

} // namespace hdr_programs
