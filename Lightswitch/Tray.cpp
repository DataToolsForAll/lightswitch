// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "Tray.hpp"

#include "Lang.hpp"
#include "ResourceIds.h"
#include "Settings.hpp"
#include "Theme.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>

#include <commctrl.h>
#include <shellscalingapi.h>

namespace {

/// How often to try again while there is no notification area to add the icon to
constexpr UINT kRetryMs = 5000;

/// Copies text into one of NOTIFYICONDATAW's fixed arrays, cut to fit and always terminated
template<size_t Capacity> void Fill(wchar_t (&field)[Capacity], std::wstring_view text)
{
    size_t count = std::min(text.size(), Capacity - 1);
    std::wmemcpy(field, text.data(), count);
    field[count] = L'\0';
}

/// The DPI of the monitor the taskbar is on: notification icons are drawn for that
UINT TaskbarDpi()
{
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    HMONITOR monitor = taskbar ? MonitorFromWindow(taskbar, MONITOR_DEFAULTTOPRIMARY)
                               : MonitorFromPoint(POINT {}, MONITOR_DEFAULTTOPRIMARY);
    UINT x = 0, y = 0;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y)) || x == 0)
        return GetDpiForSystem();
    return x;
}

} // namespace

Tray::Tray(const Wiring& wiring_, UINT number_, GlyphMaker glyph_maker)
    : wiring(wiring_)
    , number(number_)
    , make_glyph(std::move(glyph_maker))
{
    // Explorer broadcasts this registered message when it (and so the taskbar) starts again
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    menu_resource = LoadMenuW(g_module, MAKEINTRESOURCEW(MENU_TRAY));
    menu = menu_resource ? GetSubMenu(menu_resource, 0) : nullptr;
    light_glyph = theme::TaskbarNeedsLightIcons();
    theme::MatchMenusToTaskbar(light_glyph);
}

Tray::~Tray()
{
    Hide();
    if (glyph)
        DestroyIcon(glyph);
    if (menu_resource)
        DestroyMenu(menu_resource);
}

NOTIFYICONDATAW Tray::Base() const
{
    NOTIFYICONDATAW data {};
    data.cbSize = sizeof(data);
    data.hWnd = wiring.window;
    data.uID = number;
    // NIF_SHOWTIP: with version 4 the shell shows the standard tooltip only when asked to
    data.uFlags = NIF_MESSAGE | (tip_held ? 0u : UINT(NIF_SHOWTIP));
    data.uCallbackMessage = wiring.callback_message;
    return data;
}

bool Tray::Send(DWORD message, NOTIFYICONDATAW& data) const
{
    if (Shell_NotifyIconW(message, &data))
        return true;
    // Not worth the log (it happens whenever Explorer is down); visible in a debugger
    wchar_t line[96];
    std::swprintf(line, std::size(line), L"Lightswitch tray: shell refused message %lu\n", static_cast<unsigned long>(message));
    OutputDebugStringW(line);
    return false;
}

void Tray::LoadGlyph()
{
    // Exactly the size the taskbar draws at, so the shell never scales it (and blurs it)
    glyph_dpi = TaskbarDpi();
    int width = GetSystemMetricsForDpi(SM_CXSMICON, glyph_dpi);
    int height = GetSystemMetricsForDpi(SM_CYSMICON, glyph_dpi);
    HICON fresh = nullptr;
    if (make_glyph) {
        fresh = make_glyph(glyph_dpi, width, height, light_glyph);
    } else {
        int which = hdr_on ? (light_glyph ? ICO_TRAY_HDR_ON_DARK : ICO_TRAY_HDR_ON_LIGHT)
                           : (light_glyph ? ICO_TRAY_HDR_OFF_DARK : ICO_TRAY_HDR_OFF_LIGHT);
        if (level >= 0)
            fresh = tray_glyph::Dimmed(which, width, height, tray_glyph::LevelAlpha(level));
        if (!fresh)
            LoadIconWithScaleDown(g_module, MAKEINTRESOURCEW(which), width, height, &fresh);
    }
    if (glyph)
        DestroyIcon(glyph); // the shell keeps its own copy of whatever it was given
    glyph = fresh;
}

void Tray::SendGlyph()
{
    if (!shown)
        return;
    NOTIFYICONDATAW data = Base();
    data.uFlags |= NIF_ICON;
    data.hIcon = glyph;
    Send(NIM_MODIFY, data);
}

bool Tray::AddToShell()
{
    LoadGlyph();
    NOTIFYICONDATAW data = Base();
    data.uFlags |= NIF_ICON | NIF_TIP;
    data.hIcon = glyph;
    Fill(data.szTip, tip);
    // An icon of ours can still be there (a copy that crashed): then it is taken over as it is
    shown = Send(NIM_ADD, data) || Send(NIM_MODIFY, data);
    if (!shown)
        return false;
    // Version 4: richer callbacks (NIN_SELECT, NIN_KEYSELECT, the cursor position in wParam)
    NOTIFYICONDATAW version = Base();
    version.uVersion = NOTIFYICON_VERSION_4;
    Send(NIM_SETVERSION, version);
    return true;
}

void Tray::ArmRetry()
{
    SetTimer(wiring.window, wiring.retry_timer, kRetryMs, nullptr);
}

void Tray::Show(std::wstring_view tooltip)
{
    tip = tooltip;
    want_shown = true;
    if (!AddToShell())
        ArmRetry();
}

void Tray::Hide()
{
    want_shown = false;
    KillTimer(wiring.window, wiring.retry_timer);
    if (!shown)
        return;
    NOTIFYICONDATAW data = Base();
    Send(NIM_DELETE, data);
    shown = false;
}

void Tray::SetTooltip(std::wstring_view tooltip)
{
    if (tooltip == tip)
        return;
    tip = tooltip;
    if (!shown || tip_held)
        return;
    NOTIFYICONDATAW data = Base();
    data.uFlags |= NIF_TIP;
    Fill(data.szTip, tip);
    Send(NIM_MODIFY, data);
}

/* Takes down the shell's tooltip on the pointer's display, where one is up: a held icon's empty
 * text keeps the shell from showing it again, but doesn't take down the one already up. (A
 * tooltip of the shell elsewhere on that display goes as well; it comes back as the pointer
 * moves, as it would.) */
static void PopShellTooltip()
{
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD shell = 0;
    if (!taskbar || !GetWindowThreadProcessId(taskbar, &shell) || !shell)
        return;
    POINT at {};
    GetCursorPos(&at);
    struct Search
    {
        DWORD shell;
        HMONITOR monitor;
    } search { shell, MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST) };
    EnumWindows(
        [](HWND window, LPARAM data) -> BOOL {
            const auto* s = reinterpret_cast<const Search*>(data);
            wchar_t name[32] = {};
            DWORD owner = 0;
            if (IsWindowVisible(window) && GetClassNameW(window, name, 32) && wcscmp(name, TOOLTIPS_CLASSW) == 0 &&
                GetWindowThreadProcessId(window, &owner) && owner == s->shell &&
                MonitorFromWindow(window, MONITOR_DEFAULTTONULL) == s->monitor)
                PostMessageW(window, TTM_POP, 0, 0);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
}

void Tray::HoldTooltip(bool hold)
{
    if (hold == tip_held)
        return;
    tip_held = hold;
    if (!shown)
        return;
    // Held: no NIF_SHOWTIP, and an empty text, which takes down a tooltip that is up
    NOTIFYICONDATAW data = Base();
    data.uFlags |= NIF_TIP;
    Fill(data.szTip, hold ? std::wstring_view() : std::wstring_view(tip));
    Send(NIM_MODIFY, data);
    if (hold)
        PopShellTooltip();
}

void Tray::Notify(std::wstring_view title, std::wstring_view text, DWORD kind, bool queue)
{
    if (!shown)
        return;
    NOTIFYICONDATAW data = Base();
    // NIF_REALTIME: a balloon that can't be shown now is dropped, not queued for later (the state
    // it tells of may have changed again by then); one saying where something went is worth late
    data.uFlags |= NIF_INFO;
    if (!queue)
        data.uFlags |= NIF_REALTIME;
    Fill(data.szInfoTitle, title);
    Fill(data.szInfo, text);
    data.dwInfoFlags = kind;
    Send(NIM_MODIFY, data);
}

std::optional<RECT> Tray::Bounds() const
{
    if (!shown)
        return std::nullopt;
    NOTIFYICONIDENTIFIER which {};
    which.cbSize = sizeof(which);
    which.hWnd = wiring.window;
    which.uID = number;
    RECT area {};
    if (FAILED(Shell_NotifyIconGetRect(&which, &area)))
        return std::nullopt;
    return area;
}

void Tray::ReturnFocus()
{
    if (!shown)
        return;
    NOTIFYICONDATAW data = Base();
    Send(NIM_SETFOCUS, data);
}

void Tray::SetHdrOn(bool on)
{
    if (on == hdr_on)
        return;
    hdr_on = on;
    LoadGlyph();
    SendGlyph();
}

void Tray::SetLevel(int percent)
{
    percent = percent < 0 ? -1 : std::min(percent, 100);
    if (percent == level)
        return;
    bool same_look = percent >= 0 && level >= 0 && tray_glyph::LevelAlpha(percent) == tray_glyph::LevelAlpha(level);
    level = percent;
    if (same_look)
        return;
    if (make_glyph)
        return;
    LoadGlyph();
    SendGlyph();
}

void Tray::RefreshGlyph()
{
    if (!make_glyph)
        return;
    LoadGlyph();
    SendGlyph();
}

void Tray::FollowTaskbarLook()
{
    bool light = theme::TaskbarNeedsLightIcons();
    if (light == light_glyph) {
        FollowTaskbarDpi();
        return;
    }
    light_glyph = light;
    theme::MatchMenusToTaskbar(light_glyph);
    LoadGlyph();
    SendGlyph();
}

void Tray::FollowTaskbarDpi()
{
    if (TaskbarDpi() == glyph_dpi)
        return;
    LoadGlyph();
    SendGlyph();
}

bool Tray::Handles(UINT message, WPARAM wparam)
{
    if (message == WM_TIMER && wparam == wiring.retry_timer) {
        if (shown || !want_shown || AddToShell())
            KillTimer(wiring.window, wiring.retry_timer);
        return true;
    }
    if (taskbar_created != 0 && message == taskbar_created) {
        // The old icon went with the old Explorer; the new one has never seen ours
        KillTimer(wiring.window, wiring.retry_timer);
        shown = false;
        if (want_shown && !AddToShell())
            ArmRetry();
        return true;
    }
    return false;
}

UINT Tray::Track(HMENU popup, HWND owner, POINT at, Anchor anchor)
{
    // A menu whose owner is not in the foreground does not close when the user clicks elsewhere
    SetForegroundWindow(owner);

    UINT flags = TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY;
    switch (anchor) {
    case Anchor::AtPoint: {
        bool right_to_left = GetSystemMetrics(SM_MENUDROPALIGNMENT) != 0;
        flags |= right_to_left ? TPM_RIGHTALIGN | TPM_HORNEGANIMATION : TPM_LEFTALIGN | TPM_HORPOSANIMATION;
        break;
    }
    case Anchor::AbovePoint:
        flags |= TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_VERNEGANIMATION;
        break;
    case Anchor::BelowPoint:
        flags |= TPM_LEFTALIGN | TPM_TOPALIGN;
        break;
    }
    UINT command = UINT(TrackPopupMenuEx(popup, flags, at.x, at.y, owner, nullptr));
    // Microsoft's advice for menus of notification icons: a message to the owner afterwards, so
    // the menu works again the next time it is opened
    PostMessageW(owner, WM_NULL, 0, 0);
    return command;
}

namespace tray_menu {

namespace {

/// The submenu of `menu` that holds this command, or none
HMENU SubmenuWith(HMENU menu, UINT command)
{
    for (int i = 0, n = GetMenuItemCount(menu); i < n; i++) {
        HMENU sub = GetSubMenu(menu, i);
        if (sub && GetMenuState(sub, command, MF_BYCOMMAND) != UINT(-1))
            return sub;
    }
    return nullptr;
}

/// Appends a copy of each of `from`'s items (text, command, state; separators) to `to`
void AppendCopies(HMENU to, HMENU from)
{
    for (int i = 0, n = GetMenuItemCount(from); i < n; i++) {
        wchar_t text[256] = {};
        MENUITEMINFOW item {};
        item.cbSize = sizeof(item);
        item.fMask = MIIM_FTYPE | MIIM_ID | MIIM_STATE | MIIM_STRING | MIIM_SUBMENU;
        item.dwTypeData = text;
        item.cch = UINT(std::size(text));
        if (!GetMenuItemInfoW(from, UINT(i), TRUE, &item) || item.hSubMenu)
            continue;
        item.fMask = MIIM_FTYPE | MIIM_ID | MIIM_STATE | ((item.fType & MFT_SEPARATOR) ? 0u : MIIM_STRING);
        item.dwTypeData = text;
        InsertMenuItemW(to, UINT(GetMenuItemCount(to)), TRUE, &item);
    }
}

void AppendSeparator(HMENU menu)
{
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
}

} // namespace

HMENU BuildSettings(HMENU tray_menu)
{
    if (!tray_menu)
        return nullptr;
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return nullptr;
    if (HMENU settings = SubmenuWith(tray_menu, CMD_HOTKEYS)) {
        AppendCopies(menu, settings);
        AppendSeparator(menu);
    }
    if (HMENU help = SubmenuWith(tray_menu, CMD_GUIDE)) {
        AppendCopies(menu, help);
        AppendSeparator(menu);
    }
    wchar_t quit[128] = {};
    GetMenuStringW(tray_menu, CMD_QUIT, quit, int(std::size(quit)), MF_BYCOMMAND);
    AppendMenuW(menu, MF_STRING, CMD_QUIT, quit);
    return menu;
}

void FillSettings(HMENU menu, bool helper_busy)
{
    auto tick = [menu](UINT id, bool on) { CheckMenuItem(menu, id, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED)); };
    tick(CMD_SIGN_IN_START, settings::StartsAtSignIn());
    tick(CMD_BACKLIGHT_IN_HDR, settings::GetBacklightInHdr());
    tick(CMD_AUTO_DARK, settings::GetAutoDark());
    tick(CMD_AUDIO_TRAY, settings::GetAudioTray());
    tick(CMD_AUDIO_REMEMBER, settings::GetAudioRemember());
    tick(CMD_LIGHTING_TRAY, settings::GetLightingTray());

    // Which lights turn red while the microphone is muted (the hotkey's mute, or any other).
    // In the tray menu the settings live in their own submenu; in the gear menu they are at the top level.
    HMENU target = SubmenuWith(menu, CMD_AUDIO_REMEMBER);
    if (!target)
        target = menu;
    HMENU lights = SubmenuWith(target, CMD_MIC_LIGHT_BASE);
    if (!lights) {
        if ((lights = CreatePopupMenu()) != nullptr) {
            struct Choice
            {
                int value;
                const wchar_t* text;
            };
            const Choice choices[] = { { 7, L"&Keyboard" },        { 8, L"&Mouse" },   { 9, L"Mouse m&at" },
                                       { 10, L"&Headset" },        { 5, L"&Fans and strips" },
                                       { settings::mic_light_everything, L"&All lighting" }, { 0, L"&None" } };
            for (const Choice& c : choices) {
                if (c.value == 0)
                    AppendMenuW(lights, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(lights, MF_STRING, CMD_MIC_LIGHT_BASE + UINT(c.value), c.text);
            }
            int at = -1;
            for (int i = 0, n = GetMenuItemCount(target); i < n && at < 0; i++)
                if (GetMenuItemID(target, i) == CMD_AUDIO_REMEMBER)
                    at = i + 1;
            if (!InsertMenuW(target, UINT(at), MF_BYPOSITION | MF_POPUP, reinterpret_cast<UINT_PTR>(lights),
                             L"Light up when &microphone is muted")) {
                DestroyMenu(lights);
                lights = nullptr;
            }
        }
    }
    if (lights)
        CheckMenuRadioItem(lights, CMD_MIC_LIGHT_BASE, CMD_MIC_LIGHT_LAST,
                           CMD_MIC_LIGHT_BASE + UINT(settings::GetMicMuteLight()), MF_BYCOMMAND);

    // A menu item's text and state in one call (SetMenuItemInfoW copies the text)
    auto set_item = [menu](UINT id, std::wstring text, UINT state) {
        MENUITEMINFOW item {};
        item.cbSize = sizeof(item);
        item.fMask = MIIM_STRING | MIIM_STATE;
        item.fState = state;
        item.dwTypeData = text.data();
        SetMenuItemInfoW(menu, id, FALSE, &item);
    };

    // Memory temperatures and the CPU fan come from the helper installed beside this program;
    // where there is none, or it can't be trusted, the item is greyed and says why
    switch (settings::SensorHelperAvailability()) {
    case settings::SensorHelper::Available:
        set_item(CMD_MEMORY_TEMPS, L"Memory &temperatures and CPU fan (asks for administrator rights)",
                 (settings::MemorySensorsInstalled() ? MFS_CHECKED : MFS_UNCHECKED) | (helper_busy ? MFS_DISABLED : 0u));
        break;
    case settings::SensorHelper::Missing:
        set_item(CMD_MEMORY_TEMPS, L"Memory temperatures and CPU fan: needs the installed version", MFS_DISABLED);
        break;
    case settings::SensorHelper::Untrusted:
        set_item(CMD_MEMORY_TEMPS, L"Memory temperatures and CPU fan: unavailable, non-administrators can change the program folder",
                 MFS_DISABLED);
        break;
    }
    FillFans(menu, settings::GetFanControl(), settings::MemorySensorsInstalled(), helper_busy);
}

void FillFans(HMENU menu, const settings::FanControl& fans, bool sensors_on, bool helper_busy)
{
    HMENU target = SubmenuWith(menu, CMD_MEMORY_TEMPS);
    if (!target)
        target = menu;
    // Made afresh each time, so that it is gone when fan control was locked again
    for (int i = GetMenuItemCount(target) - 1; i >= 0; i--)
        if (HMENU sub = GetSubMenu(target, i); sub && GetMenuState(sub, CMD_FANS_BOARD, MF_BYCOMMAND) != UINT(-1))
            DeleteMenu(target, UINT(i), MF_BYPOSITION);
    if (!fans.unlocked)
        return;
    int at = -1;
    for (int i = 0, n = GetMenuItemCount(target); i < n && at < 0; i++)
        if (GetMenuItemID(target, i) == CMD_MEMORY_TEMPS)
            at = i + 1;
    HMENU sub = CreatePopupMenu();
    if (!sub)
        return;
    const UINT state = helper_busy ? MF_GRAYED : MF_ENABLED, ours = sensors_on ? state : MF_GRAYED;
    AppendMenuW(sub, MF_STRING | state, CMD_FANS_BOARD, T(L"&Board decides"));
    AppendMenuW(sub, MF_STRING | ours, CMD_FANS_QUIETER, T(L"&Quieter"));
    AppendMenuW(sub, MF_STRING | ours, CMD_FANS_COOLER, T(L"&Cooler"));
    CheckMenuRadioItem(sub, CMD_FANS_BOARD, CMD_FANS_COOLER, CMD_FANS_BOARD + UINT(sensors_on ? fans.profile : 0), MF_BYCOMMAND);
    // Why the board runs them although something else is chosen
    const wchar_t* why = !sensors_on                  ? T(L"Needs Memory temperatures and CPU fan")
        : !fans.profile || fans.driving || helper_busy ? nullptr
        : fans.other_program                          ? T(L"Paused: another program sets the fans. Close it, then choose again.")
                                                      : T(L"The board runs the fans for now");
    if (why) {
        AppendSeparator(sub);
        AppendMenuW(sub, MF_STRING | MF_GRAYED, CMD_FANS_STATE, why);
    }
    if (!InsertMenuW(target, UINT(at), MF_BYPOSITION | MF_POPUP, reinterpret_cast<UINT_PTR>(sub), T(L"Case and CP&U fans (asks for administrator rights)")))
        DestroyMenu(sub);
}

void AddStatsPage(HMENU menu)
{
    if (GetMenuState(menu, CMD_SCREEN_STATS, MF_BYCOMMAND) == UINT(-1))
        InsertMenuW(menu, CMD_HDR_PROGRAMS, MF_BYCOMMAND | MF_STRING, CMD_SCREEN_STATS, L"St&ats page…");
}

void RemoveStatsPage(HMENU menu)
{
    DeleteMenu(menu, CMD_SCREEN_STATS, MF_BYCOMMAND);
}

} // namespace tray_menu

namespace tray_glyph {

namespace {

/// Windows' icon font at `em` pixels: Segoe Fluent Icons (Windows 11), else Segoe MDL2 Assets
/// (Windows 10, which has nothing else). Greyscale smoothing: ClearType's color fringes would
/// end up in the alpha channel.
HFONT IconFont(HDC dc, int em)
{
    for (const wchar_t* face : { L"Segoe Fluent Icons", L"Segoe MDL2 Assets" }) {
        HFONT font = CreateFontW(-em, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
        if (!font)
            continue;
        // For a face that isn't installed Windows gives another font: told by the name it reports
        HGDIOBJ before = SelectObject(dc, font);
        wchar_t got[LF_FACESIZE] = {};
        GetTextFaceW(dc, LF_FACESIZE, got);
        SelectObject(dc, before);
        if (_wcsicmp(got, face) == 0)
            return font;
        DeleteObject(font);
    }
    return nullptr;
}

/// A 32-bit top-down DIB section, its pixels at `bits`
HBITMAP MakeDib(HDC dc, int width, int height, uint32_t** bits)
{
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    *bits = static_cast<uint32_t*>(pixels);
    return bitmap;
}

/// Draws the glyph in white, its cell's top left corner at (x, y), into the DIB selected in `dc`
void DrawGlyph(HDC dc, HFONT font, wchar_t glyph, int x, int y)
{
    HGDIOBJ before = SelectObject(dc, font);
    SetTextColor(dc, RGB(255, 255, 255));
    SetBkMode(dc, TRANSPARENT);
    SetTextAlign(dc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
    ExtTextOutW(dc, x, y, 0, nullptr, &glyph, 1, nullptr);
    SelectObject(dc, before);
    GdiFlush(); // (the pixels are read straight from the section next)
}

/// The ink's bounds in a white-on-black DIB; false when nothing was drawn
bool InkBounds(const uint32_t* bits, int width, int height, RECT& ink)
{
    ink = { width, height, -1, -1 };
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++)
            if (bits[size_t(y) * size_t(width) + size_t(x)] & 0xFFFFFFu) {
                ink.left = std::min<LONG>(ink.left, x);
                ink.top = std::min<LONG>(ink.top, y);
                ink.right = std::max<LONG>(ink.right, x + 1);
                ink.bottom = std::max<LONG>(ink.bottom, y + 1);
            }
    return ink.right > ink.left;
}

/// The level bar: a faint track the icon's height at its right edge, `bar_width` wide, filled
/// from the bottom by `bar` percent (the DIB runs top down)
void DrawBar(uint32_t* bits, int width, int height, int bar_width, int bar, uint32_t paint)
{
    int filled = (std::min(bar, 100) * height + 50) / 100;
    if (bar > 0 && filled == 0)
        filled = 1;
    for (int row = 0; row < height; row++)
        for (int col = width - bar_width; col < width; col++)
            bits[size_t(row) * size_t(width) + size_t(col)] = (row >= height - filled ? 0xFFu << 24 : 0x55u << 24) | paint;
}

/// The bar's width for an icon `width` wide: an eighth of it, 2 pixels at least
int BarWidth(int width)
{
    return std::max(2, (width + 4) / 8);
}

} // namespace

HICON FromFont(wchar_t glyph, int width, int height, bool light, wchar_t frame, int bar, int alpha, uint32_t badge)
{
    if (width <= 0 || height <= 0)
        return nullptr;
    /* With a bar: a column at the right edge, an eighth of the icon wide (2 pixels at least), one
     * pixel clear of the glyph, which fits in what is left */
    int bar_width = bar >= 0 ? BarWidth(width) : 0;
    int glyph_width = bar >= 0 ? std::max(1, width - bar_width - 1) : width;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc)
        return nullptr;

    /* The size and place come from the frame glyph's ink: as large as fits the icon (Windows'
     * own notification icons fill about its full height), centred. Every glyph drawn with the
     * same frame then keeps the same size and place, as the volume levels' speaker does. The
     * frame is measured on a scratch surface twice the icon's size, where it can't be cut off. */
    int scratch_width = width * 2, scratch_height = height * 2;
    uint32_t* scratch_bits = nullptr;
    HBITMAP scratch = MakeDib(dc, scratch_width, scratch_height, &scratch_bits);
    HFONT font = nullptr;
    int x = 0, y = 0;
    if (scratch) {
        HGDIOBJ before = SelectObject(dc, scratch);
        int smallest = std::max(1, height / 2);
        for (int em = height; em >= smallest && !font; em--) {
            HFONT candidate = IconFont(dc, em);
            if (!candidate)
                break;
            std::memset(scratch_bits, 0, size_t(scratch_width) * size_t(scratch_height) * 4);
            int origin_x = width / 2, origin_y = height / 2;
            DrawGlyph(dc, candidate, frame ? frame : glyph, origin_x, origin_y);
            RECT ink {};
            if (!InkBounds(scratch_bits, scratch_width, scratch_height, ink)) {
                // Not in the font: the cell's corner at the icon's, for want of anything better
                font = candidate;
                break;
            }
            int ink_width = ink.right - ink.left, ink_height = ink.bottom - ink.top;
            if ((ink_width <= glyph_width && ink_height <= height) || em == smallest) {
                font = candidate;
                x = (glyph_width - ink_width) / 2 - (ink.left - origin_x);
                y = (height - ink_height) / 2 - (ink.top - origin_y);
                break;
            }
            DeleteObject(candidate);
        }
        SelectObject(dc, before);
        DeleteObject(scratch);
    }

    HICON icon = nullptr;
    uint32_t* bits = nullptr;
    HBITMAP color = font ? MakeDib(dc, width, height, &bits) : nullptr;
    if (color) {
        HGDIOBJ before = SelectObject(dc, color);
        std::memset(bits, 0, size_t(width) * size_t(height) * 4);
        DrawGlyph(dc, font, glyph, x, y);
        SelectObject(dc, before);
        // White on black: how bright a pixel is, is how much of it the glyph covers
        uint32_t paint = light ? 0xFFFFFFu : 0u;
        for (size_t i = 0, n = size_t(width) * size_t(height); i < n; i++) {
            uint32_t p = bits[i];
            uint32_t cover = std::max({ p & 0xFFu, (p >> 8) & 0xFFu, (p >> 16) & 0xFFu });
            cover = cover * uint32_t(std::clamp(alpha, 0, 255)) / 255u;
            bits[i] = cover ? (cover << 24) | paint : 0u;
        }
        if (bar >= 0)
            DrawBar(bits, width, height, bar_width, bar, paint);
        if (badge) {
            // A dot about a third of the icon across, with a clear ring around it so it stands
            // apart from the glyph under it
            float r = std::max(2.5f, width * 0.19f), ring = std::max(1.f, width / 16.f);
            float cx = r + 0.5f, cy = height - r - 0.5f;
            for (int row = 0; row < height; row++)
                for (int col = 0; col < width; col++) {
                    float d = std::hypot(col + 0.5f - cx, row + 0.5f - cy);
                    uint32_t& p = bits[size_t(row) * size_t(width) + size_t(col)];
                    if (d <= r) {
                        uint32_t a = uint32_t(std::clamp((r - d + 0.5f) * 255.f, 0.f, 255.f));
                        p = a << 24 | (badge & 0xFFFFFFu); // (straight alpha, as the rest of the icon)
                    } else if (d <= r + ring) {
                        p = 0;
                    }
                }
        }
        // The mask of an icon with an alpha channel is not used, but there has to be one
        std::vector<BYTE> clear(size_t((width + 15) / 16 * 2) * size_t(height), 0);
        HBITMAP mask = CreateBitmap(width, height, 1, 1, clear.data());
        if (mask) {
            ICONINFO parts {};
            parts.fIcon = TRUE;
            parts.hbmMask = mask;
            parts.hbmColor = color;
            icon = CreateIconIndirect(&parts); // (copies both bitmaps)
            DeleteObject(mask);
        }
        DeleteObject(color);
    }
    if (font)
        DeleteObject(font);
    DeleteDC(dc);
    return icon;
}


int LevelAlpha(int percent)
{
    // 0% still plainly there (about a third), then even steps to full
    return 85 + std::clamp(percent, 0, 100) * 170 / 100;
}

HICON Dimmed(int resource, int width, int height, int alpha)
{
    if (width <= 0 || height <= 0)
        return nullptr;
    HICON source = nullptr;
    if (FAILED(LoadIconWithScaleDown(g_module, MAKEINTRESOURCEW(resource), width, height, &source)) || !source)
        return nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) {
        DestroyIcon(source);
        return nullptr;
    }
    HICON icon = nullptr;
    uint32_t* bits = nullptr;
    HBITMAP color = MakeDib(dc, width, height, &bits);
    ICONINFO parts {};
    if (color && GetIconInfo(source, &parts)) {
        // The icon's own pixels (32-bit, alpha in the top byte, not premultiplied), the alpha scaled
        BITMAPINFO info {};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        bool read = parts.hbmColor && GetDIBits(dc, parts.hbmColor, 0, UINT(height), bits, &info, DIB_RGB_COLORS) == height;
        if (parts.hbmColor)
            DeleteObject(parts.hbmColor);
        if (parts.hbmMask)
            DeleteObject(parts.hbmMask);
        if (read) {
            uint32_t scale = uint32_t(std::clamp(alpha, 0, 255));
            for (size_t k = 0, n = size_t(width) * size_t(height); k < n; k++) {
                uint32_t a = (bits[k] >> 24) * scale / 255u;
                bits[k] = (a << 24) | (bits[k] & 0xFFFFFFu);
            }
            std::vector<BYTE> clear(size_t((width + 15) / 16 * 2) * size_t(height), 0);
            if (HBITMAP mask = CreateBitmap(width, height, 1, 1, clear.data())) {
                ICONINFO made {};
                made.fIcon = TRUE;
                made.hbmMask = mask;
                made.hbmColor = color;
                icon = CreateIconIndirect(&made); // (copies both bitmaps)
                DeleteObject(mask);
            }
        }
    }
    if (color)
        DeleteObject(color);
    DestroyIcon(source);
    DeleteDC(dc);
    return icon;
}

} // namespace tray_glyph
