// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "HdrPrograms.hpp"

#include "AppIds.h"
#include "Lang.hpp"
#include "DarkWindow.hpp"
#include "Modal.hpp"
#include "Processes.hpp"
#include "Settings.hpp"
#include "WindowParts.hpp"
#include "lighting/Log.hpp"

#include <algorithm>
#include <utility>

#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>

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

} // namespace

bool DesktopShows()
{
    BOOL saver = FALSE;
    if (SystemParametersInfoW(SPI_GETSCREENSAVERRUNNING, 0, &saver, 0) && saver)
        return false;
    // (the lock screen's desktop and an administrator prompt's are not opened to a user's program)
    HDESK desk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desk)
        return GetLastError() != ERROR_ACCESS_DENIED;
    CloseDesktop(desk);
    return true;
}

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
    // (switched on by the copy that ran before, which didn't get to switch it off)
    core.off_owed = owes_stored = settings::GetHdrOwed();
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
    if (core.Owes() != owes_stored)
        settings::SetHdrOwed(owes_stored = core.Owes());
    bool wanted = !names.empty() || core.Owes();
    if (!wanted)
        core.running.clear();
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
        processes::ForEachOwn([&](const wchar_t* file) {
            if (!Listed(names, file))
                return true;
            seen = file;
            return false;
        });
    Core::Answer answer = core.Look(seen, hdr, !locked && DesktopShows());
    switch (answer.why) {
    case Core::Why::None:
        break;
    case Core::Why::Started:
        hdrlog::Write("HDR for programs: %ls is running; switching HDR on", core.last.c_str());
        break;
    case Core::Why::Ended:
        hdrlog::Write("HDR for programs: %ls has ended; switching HDR off again", core.last.c_str());
        break;
    case Core::Why::EndedByHand:
        hdrlog::Write("HDR for programs: %ls has ended; HDR was switched off by hand meanwhile and is left off", core.last.c_str());
        break;
    case Core::Why::Owed:
        hdrlog::Write("HDR for programs: switching HDR off again, which couldn't be done before");
        break;
    }
    UpdateTimer();
    return answer.to;
}

void Watcher::SwitchFinished(bool moved, bool refused)
{
    core.Finished(moved, refused, !locked && DesktopShows());
    UpdateTimer();
}

void Watcher::UserSwitched()
{
    core.off_owed = core.on_owed = false;
    if (std::exchange(core.switched_on, false))
        hdrlog::Write("HDR for programs: HDR was switched by hand while %ls ran; it is left as it is", core.running.c_str());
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
    string(lang::DialogFace());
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

    /// A button's height: the other settings windows' (see window_parts::Measure)
    int RowHeight() const
    {
        int row = window_parts::Measure(hwnd, font).height;
        return row ? row : Scale(26);
    }

    /// Fonts for the window's DPI, the program's icon, and a client area of `width` by `height`
    /// (at 96 DPI) in the middle of the display the window is on.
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
    std::map<DWORD, std::wstring> files;
    processes::ForEach([&files](DWORD pid, const wchar_t* file) {
        files[pid] = file;
        return true;
    });
    struct Search
    {
        const std::map<DWORD, std::wstring>* files;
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
            // A Store app's window is Windows' frame, with the app's own window inside it
            std::vector<DWORD> inside;
            EnumChildWindows(
                w,
                [](HWND child, LPARAM list) -> BOOL {
                    wchar_t name[64] = {};
                    GetClassNameW(child, name, int(std::size(name)));
                    if (wcscmp(name, L"Windows.UI.Core.CoreWindow") == 0) {
                        DWORD id = 0;
                        GetWindowThreadProcessId(child, &id);
                        reinterpret_cast<std::vector<DWORD>*>(list)->push_back(id);
                    }
                    return TRUE;
                },
                reinterpret_cast<LPARAM>(&inside));
            if (std::wstring file = processes::ProgramOf(pid, inside, *s->files); !file.empty())
                s->found.push_back({ title, file });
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
        Child(L"STATIC", T(L"Pick a program by one of its windows:"), 0, ID_PICK_INTRO);
        list = Child(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP, ID_PICK_LIST, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        const wchar_t* headers[] = { T(L"Window"), T(L"Program") }; // lang: the heading of a column: windows' titles, programs' file names; max 18
        for (int i = 0; i < 2; i++) {
            LVCOLUMNW col = {};
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.pszText = const_cast<wchar_t*>(headers[i]);
            col.cx = Scale(100);
            ListView_InsertColumn(list, i, &col);
        }
        Child(WC_BUTTONW, T(L"Add"), BS_DEFPUSHBUTTON | WS_TABSTOP, ID_PICK_ADD);
        Child(WC_BUTTONW, T(L"Cancel"), BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL);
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
        int w = rc.right, h = rc.bottom, m = Scale(12), row = RowHeight(), gap = Scale(8);
        int bw = std::max(window_parts::WidthFor(hwnd, IDCANCEL, Scale(90)), window_parts::WidthFor(hwnd, ID_PICK_ADD, 0));
        int intro_h = window_parts::HeightFor(hwnd, ID_PICK_INTRO, w - 2 * m, Scale(20));
        MoveWindow(GetDlgItem(hwnd, ID_PICK_INTRO), m, m, w - 2 * m, intro_h, TRUE);
        int y = m + intro_h + Scale(6);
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
        Child(L"STATIC", T(L"HDR turns on while any of these programs is running, and goes back to its previous setting when they all close."),
              0, ID_INTRO);
        list = Child(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOCOLUMNHEADER | WS_TABSTOP, ID_LIST,
                     WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW col = {};
        col.mask = LVCF_WIDTH;
        col.cx = Scale(200);
        ListView_InsertColumn(list, 0, &col);
        Child(WC_BUTTONW, T(L"Add a running program…"), BS_PUSHBUTTON | WS_TABSTOP, ID_ADD_RUNNING);
        Child(WC_BUTTONW, T(L"Add a file…"), BS_PUSHBUTTON | WS_TABSTOP, ID_ADD_FILE);
        Child(WC_BUTTONW, T(L"Remove"), BS_PUSHBUTTON | WS_TABSTOP, ID_REMOVE);
        Child(WC_BUTTONW, T(L"Close"), BS_DEFPUSHBUTTON | WS_TABSTOP, ID_CLOSE);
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
        int w = rc.right, h = rc.bottom, m = Scale(12), row = RowHeight(), gap = Scale(8), bw = Scale(170);
        for (int id : { ID_ADD_RUNNING, ID_ADD_FILE, ID_REMOVE })
            bw = window_parts::WidthFor(hwnd, id, bw);
        int intro_h = window_parts::HeightFor(hwnd, ID_INTRO, w - 2 * m, Scale(36));
        MoveWindow(GetDlgItem(hwnd, ID_INTRO), m, m, w - 2 * m, intro_h, TRUE);
        int y = m + intro_h + Scale(8);
        int list_w = w - 3 * m - bw, list_h = h - y - m - row - 2 * gap;
        MoveWindow(list, m, y, list_w, list_h, TRUE);
        ListView_SetColumnWidth(list, 0, list_w - GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) - Scale(6));
        int x = w - m - bw;
        MoveWindow(GetDlgItem(hwnd, ID_ADD_RUNNING), x, y, bw, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_ADD_FILE), x, y + row + gap, bw, row, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_REMOVE), x, y + 2 * (row + gap), bw, row, TRUE);
        int close_w = window_parts::WidthFor(hwnd, ID_CLOSE, Scale(90));
        MoveWindow(GetDlgItem(hwnd, ID_CLOSE), w - m - close_w, h - m - row, close_w, row, TRUE);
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
        if (RunDialog(hwnd, T(L"Lightswitch — Add a running program"), PickerProc, &picker) == IDOK)
            Add(picker.chosen);
    }

    void AddFile()
    {
        wchar_t file[2048] = {};
        std::wstring filter = std::wstring(T(L"Programs (*.exe)")) + L'\0' + L"*.exe" + L'\0'; // lang: a kind of file, in Windows' dialog
        OPENFILENAMEW ofn {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = file;
        ofn.nMaxFile = DWORD(std::size(file));
        ofn.lpstrTitle = T(L"Choose a program to use HDR for");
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
            else if (code == LVN_GETEMPTYMARKUP) {
                window_parts::EmptyListText(lParam, T(L"No programs yet"));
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

void Show(HWND owner, const std::function<void()>& changed)
{
    // Asked for again from the menu while it is open: the one that is open comes forward
    if (open_window) {
        SetForegroundWindow(GetLastActivePopup(open_window));
        return;
    }
    ListWindow window;
    window.changed = &changed;
    RunDialog(owner, T(L"Lightswitch — HDR for programs"), ListProc, &window);
}

} // namespace hdr_programs
