// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "App.hpp"

#include "AppIds.h"
#include "Brightness.hpp"
#include "FirstRun.hpp"
#include "Flyout.hpp"
#include "HdrPrograms.hpp"
#include "HdrWatch.hpp"
#include "Hotkeys.hpp"
#include "LightingSetup.hpp"
#include "Modal.hpp"
#include "Presets.hpp"
#include "ResourceIds.h"
#include "SceneTimes.hpp"
#include "SelfTest.hpp"
#include "Settings.hpp"
#include "SettingsFile.hpp"
#include "ShellRun.hpp"
#include "Tray.hpp"
#include "UiText.h"
#include "WinBuild.h"
#include "lighting/Lighting.hpp"
#include "lighting/Log.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <dbt.h>
#include <wtsapi32.h>
#include <windowsx.h>

namespace app {

namespace {

// Messages the window posts to itself, or gets from its workers
enum : UINT
{
    kMsgTrayIcon = WM_APP + 1, ///< the notification icon's callback
    kMsgBrightness,            ///< the brightness service has a new state
    kMsgHdrSwitched,           ///< the HDR worker is done
    kMsgLighting,              ///< the lighting engine's devices or status changed
    kMsgSensorHelper,          ///< the memory sensor helper's install or uninstall returned
    kMsgSelfTestDone,          ///< the self-test started from the menu has written its report (or not)
};

// Timers on the window
enum : UINT_PTR
{
    kTimerTrayRetry = 1,
    kTimerHdrSettle,
    kTimerHdrPoll,
    kTimerRedetect,
    kTimerDevices,
    kTimerHdrPrograms,
    kTimerSceneTimes,
};

/// Two events closer than this are one gesture (a click that closed the flyout, a double Enter)
constexpr ULONGLONG kSameGestureMs = 300;

/// The devices are handed back next, and a device driver or vendor SDK that hangs while doing so
/// (Razer's is known to) must not keep the program alive: after `ms` the process ends regardless.
/// `what` names the shutdown in the log ("Quit").
void EndProcessAfter(DWORD ms, const char* what)
{
    std::thread([ms, what] {
        Sleep(ms);
        hdrlog::Write("%s: shutdown took more than %lu s; ending the process", what, ms / 1000);
        TerminateProcess(GetCurrentProcess(), 0);
    }).detach();
}

class Controller
{
public:
    explicit Controller(HWND window);
    ~Controller();
    Controller(const Controller&) = delete;
    Controller& operator=(const Controller&) = delete;

    LRESULT Handle(UINT message, WPARAM wparam, LPARAM lparam);

private:
    HWND window;
    UINT show_flyout_message = 0;
    bool stopped = false; ///< the session is ending or the program quits: nothing more is done

    Tray tray;
    HdrWatch hdr;
    hdr_programs::Watcher hdr_for_programs;
    scene_times::Scheduler scenes_by_time;
    std::unique_ptr<brightness::Service> brightness;
    std::unique_ptr<lighting::Engine> lighting;
    std::wstring monitor_list; ///< the monitors Windows listed at the last detection (brightness::MonitorList)
    uint64_t devices_asked_monitors = 0; ///< when a USB change last asked the monitors again (GetTickCount64)
    std::unique_ptr<Flyout> flyout;

    bool sensor_helper_busy = false;
    bool selftest_running = false;
    std::string setup_zone;    ///< the zone a flyout row wants the devices window opened at
    bool setup_split = false;  ///< ... and its Split dialog with it
    // Nobody is looking: the session is locked, the PC is going to sleep, the displays are off
    bool session_locked = false, suspending = false, displays_off = false;
    // ... or no display is on: the monitors switched off with their own buttons, or Windows
    // drives none but virtual ones (the brightness service judges it, see brightness::Presence)
    bool monitors_off = false;
    bool watching = false; ///< the brightness service is asked whether any display is on
    // ... or the session is ending: Windows asks whether it may, and the lights go out already
    bool session_ending = false;
    bool nobody_there = false; ///< any of the above, as AwayChanged last saw it
    HPOWERNOTIFY display_state_notify = nullptr;
    std::wstring hdr_item_label; ///< the menu's HDR item as the resource has it

    // Start and stop
    void BuildFlyout();
    void Stop(bool leave_dark = false);
    void SessionEnds(LPARAM how);

    // HDR
    /// `origin` names what asked, for the log; `by_user` false: HDR for programs asks for it,
    /// with `to` the state it wants (else the switch flips)
    bool ToggleHdr(const char* origin, bool by_user = true, std::optional<bool> to = std::nullopt);
    void HdrChanged();
    void HdrSwitchDone(WPARAM wparam, LPARAM lparam);

    // Notification icon and flyout
    std::wstring Tooltip() const;
    void RefreshTooltip();
    void Balloon(const std::wstring& text, DWORD kind = NIIF_INFO);
    void OpenFlyout(std::optional<POINT> click = std::nullopt);
    void IconClicked(POINT at);

    // Menus and commands
    void FillMenu(HMENU menu);
    bool HasScreen() const;
    void TrayMenu(HWND owner, POINT at, Tray::Anchor anchor);
    void SettingsMenu(HWND owner, POINT at);
    void PresetsMenu(HWND owner, POINT at);
    void Command(UINT id);
    void Quit();
    void HotkeyPressed(hotkeys::Action action);
    void SceneTimeCheck();

    void MemoryTemperaturesClicked();
    void SelfTestClicked();
    void MemoryTemperaturesDone(bool wanted, bool started, unsigned long exit_code);

    void AwayChanged();
    void MonitorsChecked();
    void LookChanged();
    void RedetectSoon(UINT delay_ms);
};

Controller::Controller(HWND window_)
    : window(window_)
    , tray({ window_, kMsgTrayIcon, kTimerTrayRetry })
    , hdr({ window_, kMsgHdrSwitched, kTimerHdrSettle, kTimerHdrPoll })
    , hdr_for_programs({ window_, kTimerHdrPrograms })
    , scenes_by_time({ window_, kTimerSceneTimes })
{
    modal::SetQuitTarget(window, WM_COMMAND, CMD_QUIT);
    show_flyout_message = RegisterWindowMessageW(app_ids::show_flyout_message);

    settings::RepairSignInEntry();
    hdrlog::Write("%ls " VERSION_STR " starting, Windows build %lu", app_ids::product, winbuild::Current());

    monitor_list = brightness::MonitorList();
    brightness = std::make_unique<brightness::Service>(window, kMsgBrightness, true);
    brightness->SetBacklightInHdr(settings::GetBacklightInHdr());
    AwayChanged(); // (starts asking the monitors whether they are on, if the setting is on)
    // Dark from the start when Windows' list of displays already says nobody can see the lights
    lighting = std::make_unique<lighting::Engine>(window, kMsgLighting, true, settings::GetAutoDark() && monitors_off);
    AwayChanged(); // (with Lighting off, the monitors are not asked)
    BuildFlyout();
    hotkeys::RegisterAll(window);
    // A rule that came into force while the program wasn't running
    SceneTimeCheck();

    tray.SetHdrOn(hdr.Current() == hdrctl::State::On);
    tray.Show(Tooltip());

    // Told when the session is locked and when the displays go off, for "lights out"
    WTSRegisterSessionNotification(window, NOTIFY_FOR_THIS_SESSION);
    display_state_notify = RegisterPowerSettingNotification(window, &GUID_CONSOLE_DISPLAY_STATE, DEVICE_NOTIFY_WINDOW_HANDLE);
    /* At sign-out and shut-down, told before the other programs of the session: Windows goes
     * from the highest level down, 0x280 being every program's own, and 0x300-0x3FF is the
     * range for programs that go first. The OpenRGB server and Razer Synapse, when they run in
     * the session, are then still there to pass on the lights' last, dark frame. */
    SetProcessShutdownParameters(0x3FF, 0);

    // A first start opens the short guide, once the message loop runs
    if (!settings::GetGuideShown())
        PostMessageW(window, WM_COMMAND, CMD_GUIDE, 0);
}

Controller::~Controller()
{
    if (display_state_notify)
        UnregisterPowerSettingNotification(display_state_notify);
    WTSUnRegisterSessionNotification(window);
    Stop();
}

/// Lights out while nobody can see them, if the user wants that
void Controller::AwayChanged()
{
    bool auto_dark = settings::GetAutoDark();
    bool away = session_locked || suspending || displays_off || session_ending;
    /* The monitors are only asked while that can change something: not with the setting off,
     * nor with Lighting off (before the lighting starts it counts as on), nor while the lights
     * are out for another reason. Then a "no display is on" ends, and is judged afresh once they
     * are asked again (until then every display counts as on). */
    bool lit = !lighting || lighting->OutputsEnabled();
    if (monitors_off && (!auto_dark || away || !lit)) {
        monitors_off = false;
        hdrlog::Write("Lights out for no display on: ended, as %s; the monitors are asked again afterwards",
                      !auto_dark ? "the setting is off"
                          : away ? "the session is locked or ending, the PC sleeps or Windows has the displays off"
                                 : "Lighting is off");
    }
    /* As the asking starts (at the start, after an unlock or a wake, or with the setting or
     * Lighting switched on), Windows' list of displays may already say that none is on (only virtual ones): then
     * the lights stay dark from the outset, rather than lighting up until the looks agree, and
     * come on at the first look that finds a display on. */
    bool watch = auto_dark && !away && lit;
    std::wstring why;
    if (watch && !watching && !monitors_off && brightness::NoDisplayOn(why)) {
        monitors_off = true;
        hdrlog::Write("Lights out: no display is on (%ls)", why.c_str());
    }
    watching = watch;
    if (brightness)
        brightness->SetWatch(!watch ? brightness::Watch::Off : monitors_off ? brightness::Watch::Quick : brightness::Watch::Normal,
                             monitors_off);
    if (lighting)
        lighting->SetAway(auto_dark && (away || monitors_off));
    // Back, with the setting on or off: other programs set their devices up again then
    bool now_gone = away || monitors_off;
    if (std::exchange(nobody_there, now_gone) && !now_gone && lighting)
        lighting->SomebodyBack();
}

/// The brightness service has looked at the displays: whether any of them is on has changed
void Controller::MonitorsChecked()
{
    if (!brightness || session_locked || suspending || displays_off || session_ending || !settings::GetAutoDark())
        return;
    brightness::Presence presence = brightness->GetPresence();
    if (presence.none_on == monitors_off)
        return;
    monitors_off = presence.none_on;
    if (monitors_off)
        hdrlog::Write("Lights out: no display is on (%ls)", presence.why.c_str());
    else
        hdrlog::Write("Lights back: %ls", presence.why.c_str());
    AwayChanged();
}

void Controller::BuildFlyout()
{
    Flyout::Callbacks on;
    on.toggle_hdr = [this] { ToggleHdr("the flyout"); };
    on.show_menu = [this](HWND owner, POINT at) { SettingsMenu(owner, at); };
    on.show_presets = [this](HWND owner, POINT at) { PresetsMenu(owner, at); };
    // The flyout may be destroyed by what these do, so they arrive as commands, later
    on.open_lighting_setup = [this] { PostMessageW(window, WM_COMMAND, CMD_LIGHTING_SETUP, 0); };
    on.zone_setup = [this](const std::string& zone_key, bool split) {
        setup_zone = zone_key;
        setup_split = split;
        PostMessageW(window, WM_COMMAND, CMD_ZONE_SETUP, 0);
    };
    on.pick_screen_picture = [this] { PostMessageW(window, WM_COMMAND, CMD_SCREEN_PICTURE, 0); };
    on.pick_screen_background = [this] { PostMessageW(window, WM_COMMAND, CMD_SCREEN_BACKGROUND, 0); };
    on.open_screen_stats = [this] { PostMessageW(window, WM_COMMAND, CMD_SCREEN_STATS, 0); };
    on.return_focus = [this] { tray.ReturnFocus(); };
    // The Display page's Link displays and Redetect, and the bottom bar's display settings button
    on.toggle_link_displays = [this] { PostMessageW(window, WM_COMMAND, CMD_LINK_DISPLAYS, 0); };
    on.redetect_displays = [this] { PostMessageW(window, WM_COMMAND, CMD_REDETECT, 0); };
    on.open_display_settings = [this] { PostMessageW(window, WM_COMMAND, CMD_WINDOWS_DISPLAY_SETTINGS, 0); };
    flyout = std::make_unique<Flyout>(*brightness, lighting.get(), std::move(on));
    flyout->SetHdrState(hdr.Current(), false);
    flyout->SetLinked(settings::GetLinkDisplays());
}

/// Gives the devices back and ends the worker threads, in the order they depend on each other.
/// `leave_dark`: the session ends with the lights out (SessionEnds); the lighting engine and
/// the brightness service are left running as they are until Windows ends the process, since
/// destroying the engine would hand the devices back, and either may take seconds to end its
/// threads (a hung monitor or device), longer than Windows waits. A session that ends while a
/// menu or dialog has its loop on the stack (one of the flyout's menus, say) leaves the windows
/// and objects that loop returns into, and what they use, as they are too: nothing is handed back.
void Controller::Stop(bool leave_dark)
{
    stopped = true;
    if (modal::Active()) {
        (void)flyout.release();
        leave_dark = true;
    } else {
        lighting_setup::Close();
    }
    flyout.reset();
    if (leave_dark) {
        (void)lighting.release();
        (void)brightness.release();
    }
    lighting.reset();
    brightness.reset();
    tray.Hide();
}

/* Signing out or shutting down: Windows ends the process soon after this returns. With "Lights
 * out when locked or asleep" on, the lights go dark and stay so: their last state is the dark,
 * nothing is handed back, and this waits at most 2.5 s for the dark to reach the devices (it
 * was set a moment before, when Windows asked, see WM_QUERYENDSESSION). Otherwise, and when an
 * installer closes the program, the devices are handed back as on quitting. */
void Controller::SessionEnds(LPARAM how)
{
    if (how & ENDSESSION_CLOSEAPP) {
        hdrlog::Write("Session ending: an installer closes the program");
        Quit();
        return;
    }
    if (!lighting || !settings::GetAutoDark()) {
        hdrlog::Write("Session ending: shutting down");
        // (within 4 s, before Windows says the program holds up the sign-out or shut-down)
        EndProcessAfter(4000, "Session ending");
        Stop();
        return;
    }
    constexpr DWORD kLimitMs = 2500;
    ULONGLONG start = GetTickCount64();
    std::string left = lighting->EndSession(kLimitMs);
    hdrlog::Write("Session ending (%s): %s, after %llu ms", (how & ENDSESSION_LOGOFF) ? "signing out" : "shutting down",
                  left.c_str(), GetTickCount64() - start);
    Stop(true);
}

//---------------------------------------------------------------------------------------------
// HDR

bool Controller::ToggleHdr(const char* origin, bool by_user, std::optional<bool> to)
{
    if (!hdr.BeginSwitch(origin, to))
        return false;
    // A switch by hand while a listed program runs is the user's choice, not one to undo later
    if (by_user)
        hdr_for_programs.UserSwitched();
    if (flyout)
        flyout->SetHdrState(hdr.Current(), true);
    return true;
}

/// HDR is in a new state (switched here or elsewhere): everything that shows it, and the
/// brightness service (which slider does what depends on HDR), catches up
void Controller::HdrChanged()
{
    RefreshTooltip();
    tray.SetHdrOn(hdr.Current() == hdrctl::State::On);
    if (flyout)
        flyout->SetHdrState(hdr.Current(), hdr.Switching());
    if (brightness)
        brightness->Refresh(true);
}

void Controller::HdrSwitchDone(WPARAM wparam, LPARAM lparam)
{
    bool moved = false;
    bool switched = hdr.FinishSwitch(wparam, lparam, &moved);
    // A switch that found every display there already changed nothing that is to be undone later
    hdr_for_programs.SwitchFinished(switched && moved);
    if (!switched)
        tray.Notify(ui_text::View(TXT_PRODUCT), ui_text::View(TXT_HDR_SWITCH_FAILED), NIIF_ERROR);
    // The state read after the switch is the one the later checks compare with: the icon
    // follows it here, as they would see no change to show
    RefreshTooltip();
    tray.SetHdrOn(hdr.Current() == hdrctl::State::On);
    if (flyout)
        flyout->SetHdrState(hdr.Current(), false);
    if (brightness)
        brightness->Refresh(true);
}

//---------------------------------------------------------------------------------------------
// Notification icon and flyout

/// "HDR on" and the brightness of each display whose brightness is known, within the 127
/// characters a notification icon's tooltip can hold. A display in HDR may have two: then the
/// SDR content brightness (in nits, as the flyout names it) and the backlight, each named.
std::wstring Controller::Tooltip() const
{
    unsigned hdr_line = TXT_TIP_NO_HDR;
    if (hdr.Current() == hdrctl::State::On)
        hdr_line = TXT_TIP_HDR_ON;
    else if (hdr.Current() == hdrctl::State::Off)
        hdr_line = TXT_TIP_HDR_OFF;
    std::wstring text = ui_text::Get(hdr_line) + L"\n";

    // (a control that doesn't apply in this HDR state, and so isn't in the flyout, isn't named)
    auto known_value = [](const brightness::Control& c) { return c.method != brightness::Method::None && c.applies && c.percent; };
    std::vector<brightness::DisplayState> known;
    if (brightness) {
        for (auto& display : brightness->GetState())
            if (known_value(display.backlight) || known_value(display.sdr))
                known.push_back(std::move(display));
    }
    auto percent = [&](const brightness::DisplayState& d) {
        std::wstring value;
        if (known_value(d.sdr)) {
            int nits = int(std::lround(hdrctl::kSdrWhiteMinNits
                                       + *d.sdr.percent * (hdrctl::kSdrWhiteMaxNits - hdrctl::kSdrWhiteMinNits) / 100.f));
            value = ui_text::WithNumber(TXT_TIP_SDR_NITS, nits);
        }
        if (known_value(d.backlight)) {
            // Plain "40%" with HDR off, as ever; named beside the SDR content brightness
            if (d.hdr_state != hdrctl::State::On)
                value = std::to_wstring(*d.backlight.percent) + L"%";
            else
                value += (value.empty() ? L"" : L", ") + ui_text::WithNumber(TXT_TIP_BACKLIGHT, *d.backlight.percent);
        }
        return value;
    };
    if (known.empty())
        return text + ui_text::Get(TXT_TIP_BRIGHTNESS_UNKNOWN);
    text += ui_text::Get(TXT_BRIGHTNESS);
    if (known.size() == 1)
        return text + L": " + percent(known.front());
    for (const auto& display : known)
        text += L"\n" + display.name + L": " + percent(display);
    constexpr size_t kLimit = 127;
    if (text.size() > kLimit)
        text = text.substr(0, kLimit - 1) + L"…";
    return text;
}

void Controller::RefreshTooltip()
{
    tray.SetTooltip(Tooltip());
}

void Controller::Balloon(const std::wstring& text, DWORD kind)
{
    tray.Notify(ui_text::View(TXT_PRODUCT), text, kind);
}

void Controller::OpenFlyout(std::optional<POINT> click)
{
    if (!flyout)
        return;
    // Anchored to the icon; when the shell can't say where that is, to the click (or the pointer)
    RECT anchor {};
    if (std::optional<RECT> icon = tray.Bounds()) {
        anchor = *icon;
    } else {
        POINT at {};
        if (click)
            at = *click;
        else
            GetCursorPos(&at);
        anchor = { at.x, at.y, at.x + 1, at.y + 1 };
    }
    // The brightness may have been changed elsewhere (keys, the monitor's own buttons)
    brightness->Refresh(false);
    flyout->SetHdrState(hdr.Current(), hdr.Switching());
    flyout->Show(anchor);
}

void Controller::IconClicked(POINT at)
{
    if (!flyout)
        return;
    ULONGLONG now = GetTickCount64();
    if (flyout->IsVisible()) {
        // Enter on the focused icon arrives twice; the second is not a request to close
        if (now - flyout->GetLastShowTime() >= kSameGestureMs)
            flyout->Hide();
        return;
    }
    // A click on the icon while the flyout is open first takes the focus from it, which hides
    // it; that same click must not open it again
    if (now - flyout->GetLastHideTime() >= kSameGestureMs)
        OpenFlyout(at);
}

//---------------------------------------------------------------------------------------------
// Menus and commands

void Controller::FillMenu(HMENU menu)
{
    tray_menu::FillSettings(menu, sensor_helper_busy);
    // The settings button's menu has no HDR item (the flyout has the switch)
    if (GetMenuState(menu, CMD_HDR, MF_BYCOMMAND) == UINT(-1))
        return;
    // A menu item's text and state in one call (SetMenuItemInfoW copies the text)
    auto set_item = [menu](UINT id, std::wstring text, UINT state) {
        MENUITEMINFOW item {};
        item.cbSize = sizeof(item);
        item.fMask = MIIM_STRING | MIIM_STATE;
        item.fState = state;
        item.dwTypeData = text.data();
        SetMenuItemInfoW(menu, id, FALSE, &item);
    };

    // The HDR item: ticked when on, greyed while switching; with no HDR display it says so
    if (hdr_item_label.empty()) {
        wchar_t label[128] = {};
        GetMenuStringW(menu, CMD_HDR, label, int(std::size(label)), MF_BYCOMMAND);
        hdr_item_label = label;
    }
    if (hdr.Current() == hdrctl::State::Unavailable)
        set_item(CMD_HDR, ui_text::Get(TXT_TIP_NO_HDR), MFS_DISABLED);
    else
        set_item(CMD_HDR, hdr_item_label,
                 (hdr.Current() == hdrctl::State::On ? MFS_CHECKED : MFS_UNCHECKED) | (hdr.Switching() ? MFS_DISABLED : MFS_ENABLED));
}

/// Whether this PC has a Universal Screen: on USB now, or seen or set up before, switched off or
/// not (the flyout's Screen tab is there just as long)
bool Controller::HasScreen() const
{
    if (!lighting)
        return false;
    auto st = lighting->GetStatus();
    return st.screen_known || st.screen_lcd || lighting->GetScreen().mode != screen::Mode::Off;
}

void Controller::TrayMenu(HWND owner, POINT at, Tray::Anchor anchor)
{
    HMENU menu = tray.Menu();
    if (!menu)
        return;
    FillMenu(menu);
    bool stats_page = HasScreen();
    if (stats_page)
        tray_menu::AddStatsPage(menu);

    // "Scenes" (the saved lighting set-ups) goes right after "Lighting…", made fresh each time and
    // taken out after
    HMENU presets = nullptr;
    UINT presets_at = 0;
    if (lighting) {
        for (int i = 0, n = GetMenuItemCount(menu); i < n; i++)
            if (GetMenuItemID(menu, i) == CMD_LIGHTING_PAGE)
                presets_at = UINT(i + 1);
        if (presets_at) {
            presets = presets_ui::BuildMenu(*lighting);
            InsertMenuW(menu, presets_at, MF_BYPOSITION | MF_POPUP, reinterpret_cast<UINT_PTR>(presets), L"S&cenes");
        }
    }

    UINT chosen = 0;
    {
        modal::Scope menu_loop;
        chosen = Tray::Track(menu, owner, at, anchor);
    }
    if (presets) {
        RemoveMenu(menu, presets_at, MF_BYPOSITION);
        DestroyMenu(presets);
    }
    if (stats_page)
        tray_menu::RemoveStatsPage(menu);
    // Carried out later: the owner may be the flyout, which some commands destroy
    if (chosen)
        PostMessageW(window, WM_COMMAND, chosen, 0);
}

/* The flyout's settings button: every settings window and switch, and help, in one list, each
 * a click away. Nothing in it is a way back to what the flyout shows already (HDR, the Lighting
 * page, scenes); those stay in the icon's right-click menu, whose Settings and Help submenus
 * hold the same items. */
void Controller::SettingsMenu(HWND owner, POINT at)
{
    HMENU menu = tray_menu::BuildSettings(tray.Menu());
    if (!menu)
        return;
    FillMenu(menu);
    if (HasScreen())
        tray_menu::AddStatsPage(menu);
    UINT chosen = 0;
    {
        modal::Scope menu_loop;
        chosen = Tray::Track(menu, owner, at, Tray::Anchor::AbovePoint);
    }
    DestroyMenu(menu);
    if (chosen)
        PostMessageW(window, WM_COMMAND, chosen, 0);
}

/// The Lighting page's "Presets" button: the presets alone
void Controller::PresetsMenu(HWND owner, POINT at)
{
    if (!lighting)
        return;
    HMENU menu = presets_ui::BuildMenu(*lighting);
    UINT chosen = 0;
    {
        modal::Scope menu_loop;
        chosen = Tray::Track(menu, owner, at, Tray::Anchor::BelowPoint);
    }
    DestroyMenu(menu);
    if (chosen)
        PostMessageW(window, WM_COMMAND, chosen, 0);
}

void Controller::Command(UINT id)
{
    if (id >= presets_ui::first_id && id <= presets_ui::last_id) {
        if (!lighting)
            return;
        // A preset changes what the Lighting page shows; naming one opens a small dialog
        if (flyout && flyout->IsVisible() && presets_ui::OpensDialog(id))
            flyout->Hide();
        presets_ui::Handle(id, window, *lighting);
        if (flyout)
            flyout->OnLightingChanged();
        lighting_setup::Refresh();
        return;
    }
    // Everything that opens a window of its own closes the flyout first
    auto hide_flyout = [this] {
        if (flyout)
            flyout->Hide();
    };
    switch (id) {
    case CMD_HDR:
        ToggleHdr("the menu");
        break;
    case CMD_SIGN_IN_START:
        settings::SetStartAtSignIn(!settings::StartsAtSignIn());
        break;
    case CMD_MEMORY_TEMPS:
        MemoryTemperaturesClicked();
        break;
    case CMD_AUTO_DARK:
        settings::SetAutoDark(!settings::GetAutoDark());
        AwayChanged();
        break;
    case CMD_LINK_DISPLAYS: {
        bool linked = !settings::GetLinkDisplays();
        settings::SetLinkDisplays(linked);
        if (flyout)
            flyout->SetLinked(linked);
        break;
    }
    case CMD_REDETECT:
        brightness->Refresh(true);
        break;
    case CMD_BACKLIGHT_IN_HDR: {
        bool on = !settings::GetBacklightInHdr();
        settings::SetBacklightInHdr(on);
        brightness->SetBacklightInHdr(on);
        // A detection forgets which monitors were seen to ignore it, so each gets a new try
        brightness->Refresh(true);
        break;
    }
    case CMD_WINDOWS_DISPLAY_SETTINGS:
        hide_flyout();
        shell_run::OpenAsUser(L"ms-settings:display");
        break;
    case CMD_HDR_PROGRAMS:
        hide_flyout();
        hdr_programs::Show(window, [this] { hdr_for_programs.ListChanged(); });
        break;
    case CMD_SCENE_TIMES:
        hide_flyout();
        if (lighting)
            scene_times::Show(window, *lighting, [this] { scenes_by_time.RulesChanged(); });
        break;
    case CMD_LIGHTING_SETUP:
        hide_flyout();
        if (lighting)
            lighting_setup::Show(*lighting);
        break;
    case CMD_ZONE_SETUP:
        hide_flyout();
        if (lighting) {
            lighting_setup::Show(*lighting);
            lighting_setup::SelectZone(setup_zone, setup_split);
        }
        break;
    case CMD_SCREEN_PICTURE:
    case CMD_SCREEN_BACKGROUND:
        hide_flyout();
        if (lighting) {
            modal::Scope picker_loop;
            if (id == CMD_SCREEN_PICTURE)
                lighting_setup::PickScreenPicture(window, *lighting);
            else
                lighting_setup::PickScreenBackground(window, *lighting);
        }
        break;
    case CMD_SCREEN_STATS:
        hide_flyout();
        if (lighting)
            lighting_setup::stats_options::Show(window, *lighting);
        break;
    case CMD_SELFTEST:
        hide_flyout();
        SelfTestClicked();
        break;
    case CMD_OPEN_LOG:
        hide_flyout();
        shell_run::OpenAsUser(hdrlog::Path());
        break;
    case CMD_GUIDE: {
        hide_flyout();
        bool first_time = !settings::GetGuideShown();
        settings::SetGuideShown();
        modal::Scope guide_loop;
        first_run::Show(
            window, first_time, lighting.get(),
            [this] {
                if (lighting)
                    lighting_setup::Show(*lighting);
            },
            HasScreen());
        break;
    }
    case CMD_HOTKEYS:
        hide_flyout();
        hotkeys::Show(window);
        break;
    case CMD_EXPORT_SETTINGS:
        hide_flyout();
        settings_file::Export(window);
        break;
    case CMD_IMPORT_SETTINGS:
        hide_flyout();
        // A new copy writes the file's settings once this one has ended (see SettingsFile.hpp)
        if (settings_file::Import(window))
            Quit();
        break;
    case CMD_LIGHTING_PAGE:
        if (flyout) {
            flyout->SetTab(1);
            OpenFlyout();
        }
        break;
    case CMD_QUIT:
        Quit();
        break;
    default:
        break;
    }
}

void Controller::Quit()
{
    if (modal::Active()) {
        // A menu or dialog has its loop on the stack: the quit waits until it has returned
        modal::RequestQuit();
        return;
    }
    // The icon goes at once; the devices are handed back within 6 s (see EndProcessAfter)
    tray.Hide();
    EndProcessAfter(6000, "Quit");
    DestroyWindow(window);
}

/// A global shortcut: what the menu or the flyout would do, and what shows the lighting catches up
void Controller::HotkeyPressed(hotkeys::Action action)
{
    using hotkeys::Action;
    if (action == Action::HdrOnOff) {
        hdrlog::Write("Hotkeys: %s", hotkeys::LogName(action));
        ToggleHdr("the hotkey");
        return;
    }
    if (!lighting)
        return;
    switch (action) {
    case Action::LightingOnOff:
        lighting->SetMaster(!lighting->GetMaster());
        hdrlog::Write("Hotkeys: %s, now %s", hotkeys::LogName(action), lighting->GetMaster() ? "on" : "off");
        break;
    case Action::NextScene:
    case Action::PreviousScene:
        // With no presets saved there is nothing to go to
        if (!hotkeys::StepScene(*lighting, action == Action::NextScene ? 1 : -1))
            return;
        hdrlog::Write("Hotkeys: %s", hotkeys::LogName(action));
        break;
    case Action::Brighter:
    case Action::Dimmer: {
        lighting::Look look = lighting->GetLook();
        int to = std::clamp(look.brightness + (action == Action::Brighter ? 10 : -10), 0, 100);
        if (to == look.brightness)
            return; // held down at the end of the range
        look.brightness = to;
        lighting->SetLook(look);
        hdrlog::Write("Hotkeys: %s, now %d%%", hotkeys::LogName(action), to);
        break;
    }
    default:
        return;
    }
    if (flyout)
        flyout->OnLightingChanged();
    lighting_setup::Refresh();
}

/// Scenes by time: a rule that has come into force is applied, and what shows the lighting catches up
void Controller::SceneTimeCheck()
{
    if (!lighting || !scenes_by_time.Check(*lighting))
        return;
    if (flyout)
        flyout->OnLightingChanged();
    lighting_setup::Refresh();
}

/* Memory temperatures and CPU fan on or off: the helper beside this program installs or removes its own
 * scheduled task, with administrator rights from one UAC prompt. The helper is started by the
 * final path the permission check resolved and judged (links followed, every folder on it one
 * only administrators can change), never by a path rebuilt afterwards, with nothing but the verb;
 * this program itself never gets the rights. The prompt and the wait run on a thread of their
 * own, so the tray stays responsive. */
void Controller::MemoryTemperaturesClicked()
{
    std::wstring problem, helper;
    if (sensor_helper_busy || settings::SensorHelperAvailability(&problem, &helper) != settings::SensorHelper::Available) {
        if (!problem.empty())
            hdrlog::Write("Memory temperatures and CPU fan: the helper isn't used (%ls)", problem.c_str());
        return;
    }
    bool turn_on = !settings::MemorySensorsInstalled();
    sensor_helper_busy = true;
    hdrlog::Write("Memory temperatures and CPU fan: asking for administrator rights to %s the sensor helper", turn_on ? "install" : "remove");
    wchar_t system32[MAX_PATH] = {};
    UINT length = GetSystemDirectoryW(system32, MAX_PATH);
    std::wstring work_dir = length && length < MAX_PATH ? std::wstring(system32, length) : std::wstring();
    HWND reply_to = window;
    std::thread([reply_to, helper, work_dir, turn_on] {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch sensor helper prompt");
        unsigned long exit_code = ~0ul, start_error = 0;
        bool ended = shell_run::RunElevated(helper, turn_on ? L"install" : L"uninstall", work_dir, true, true, 60000, &exit_code, &start_error);
        // 2: it ended and gave its exit code; 4: it was started (the prompt was answered yes)
        bool started = ended || start_error == 0;
        PostMessageW(reply_to, kMsgSensorHelper, (turn_on ? 1 : 0) | (ended ? 2 : 0) | (started ? 4 : 0), LPARAM(exit_code));
    }).detach();
}

/// "Run the self-test": a second copy writes the report (the displays, the lighting devices
/// found, what is running) beside the log; it only reads. The report opens when it is done.
void Controller::SelfTestClicked()
{
    if (selftest_running)
        return;
    selftest_running = true;
    hdrlog::Write("Self-test: started from the menu");
    Balloon(L"The self-test is running. It only reads: nothing is sent to any device. Its report opens in about half a minute.");
    HWND reply_to = window;
    std::wstring exe = settings::ExePath();
    std::thread([reply_to, exe] {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch self-test wait");
        std::wstring command = L"\"" + exe + L"\" --selftest";
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi = {};
        DWORD exit_code = ~0u;
        if (CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            if (WaitForSingleObject(pi.hProcess, 180000) == WAIT_OBJECT_0)
                GetExitCodeProcess(pi.hProcess, &exit_code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        // 1: the report is beside the log; 2: in the temp folder (that one could not be written)
        PostMessageW(reply_to, kMsgSelfTestDone, exit_code == 0 ? 1 : exit_code == 2 ? 2 : 0, 0);
    }).detach();
}

void Controller::MemoryTemperaturesDone(bool wanted, bool started, unsigned long exit_code)
{
    sensor_helper_busy = false;
    bool now_on = settings::MemorySensorsInstalled();
    hdrlog::Write("Memory temperatures and CPU fan: the helper's %s ended with %lu; now %s", wanted ? "install" : "uninstall", exit_code,
                  now_on ? "on" : "off");
    // Done only when the helper says so (exit code 0) and the setting it keeps in HKLM agrees
    if (exit_code == 0 && wanted == now_on) {
        // (said on every PC: they are shown nowhere else, and without the screen they are of no use)
        Balloon(now_on ? L"Memory temperatures and CPU fan are on. They appear on the Lian Li Universal Screen's stats page "
                         L"within a few seconds. The sensor helper also resets the screen's USB port when it drops off USB."
                       : L"Memory temperatures and CPU fan are off; the sensor helper and its task are removed.");
        return;
    }
    if (exit_code == ~0ul && started) {
        Balloon(L"The sensor helper did not finish within a minute, so it is not known whether Memory temperatures and CPU fan were "
                L"switched " + std::wstring(wanted ? L"on." : L"off."),
                NIIF_WARNING);
        return;
    }
    // (install: the setting could not be stored, and the task it had registered could not be removed)
    if (exit_code == 9) {
        Balloon(L"Memory temperatures and CPU fan could not be switched on: their setting could not be stored, and the sensor helper's "
                L"task, already registered, could not be removed. Choose it again to retry.",
                NIIF_WARNING);
        return;
    }
    // (uninstall: the task is gone, but the setting that shows the tick could not be deleted)
    if (exit_code == 8 && !wanted) {
        Balloon(L"The sensor helper's task is removed, but its setting could not be deleted, so the menu still shows Memory "
                L"temperatures and CPU fan as on. Choose it again to retry.",
                NIIF_WARNING);
        return;
    }
    std::wstring reason = L"They need administrator rights, which were not given.";
    if (exit_code == 4)
        reason = L"The program folder can be changed by accounts other than administrators, so the helper refused.";
    else if (exit_code == 5)
        reason = L"The Task Scheduler refused the change.";
    else if (exit_code == 8)
        reason = L"Their setting could not be stored.";
    else if (exit_code == 0)
        reason = L"Their setting did not change.";
    else if (exit_code != ~0ul)
        reason = L"The sensor helper ended with code " + std::to_wstring(exit_code) + L".";
    Balloon(std::wstring(now_on ? L"Memory temperatures and CPU fan are still on. " : L"Memory temperatures and CPU fan stay off. ")
                + reason,
            NIIF_WARNING);
}

void Controller::LookChanged()
{
    tray.FollowTaskbarLook();
    if (flyout)
        flyout->OnThemeChanged();
}

/// Display and device notifications come in bursts: one redetection after the last of them
void Controller::RedetectSoon(UINT delay_ms)
{
    SetTimer(window, kTimerRedetect, delay_ms, nullptr);
}

LRESULT Controller::Handle(UINT message, WPARAM wparam, LPARAM lparam)
{
    if (stopped)
        return DefWindowProcW(window, message, wparam, lparam);
    if (tray.Handles(message, wparam))
        return 0;
    if (show_flyout_message != 0 && message == show_flyout_message) {
        // A second start of the program asks for this
        OpenFlyout();
        return 0;
    }

    switch (message) {
    case WM_COMMAND:
        Command(LOWORD(wparam));
        return 0;

    case WM_CLOSE:
        // A close request from outside (taskkill) quits as the menu's Quit does: after any menu
        // or dialog that is open has returned, and with the same time limit
        Quit();
        return 0;

    case WM_HOTKEY:
        if (std::optional<hotkeys::Action> action = hotkeys::FromId(wparam))
            HotkeyPressed(*action);
        return 0;

    case kMsgTrayIcon: {
        // Version 4 callbacks: the event in the low word of lParam, the position in wParam
        POINT at { GET_X_LPARAM(wparam), GET_Y_LPARAM(wparam) };
        switch (LOWORD(lparam)) {
        case WM_CONTEXTMENU:
            if (flyout)
                flyout->Hide();
            TrayMenu(window, at, Tray::Anchor::AtPoint);
            break;
        case NIN_SELECT:
        case NIN_KEYSELECT:
            IconClicked(at);
            break;
        case WM_MBUTTONUP:
            // Middle click switches HDR straight away
            ToggleHdr("a middle click on the tray icon");
            break;
        default:
            break;
        }
        return 0;
    }

    case kMsgBrightness: {
        // Only the newest state matters: drop any that queued up behind this one
        MSG queued;
        while (PeekMessageW(&queued, window, kMsgBrightness, kMsgBrightness, PM_REMOVE)) {
        }
        if (flyout)
            flyout->OnBrightnessChanged();
        // While the flyout is open (a slider being dragged) the tooltip can't be seen anyway
        if (!flyout || !flyout->IsVisible())
            RefreshTooltip();
        MonitorsChecked();
        return 0;
    }

    case kMsgHdrSwitched:
        HdrSwitchDone(wparam, lparam);
        return 0;

    case kMsgSelfTestDone:
        selftest_running = false;
        hdrlog::Write("Self-test: %s", wparam ? "report written" : "no report");
        if (wparam)
            shell_run::OpenAsUser((wparam == 2 ? SelfTestTempFolder() : hdrlog::Folder()) + L"\\selftest.txt");
        else
            Balloon(L"The self-test did not write its report. The diagnostics log may say why.", NIIF_WARNING);
        return 0;

    case kMsgSensorHelper:
        MemoryTemperaturesDone((wparam & 1) != 0, (wparam & 4) != 0, (wparam & 2) ? static_cast<unsigned long>(lparam) : ~0ul);
        return 0;

    case kMsgLighting:
        if (flyout)
            flyout->OnLightingChanged();
        lighting_setup::Refresh();
        AwayChanged(); // (Lighting switched on or off: the monitors are asked again, or no longer)
        return 0;

    case WM_DISPLAYCHANGE:
        // The hidden window stays at the primary monitor's origin, so it keeps that monitor's DPI
        // whatever the new layout is
        SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        tray.FollowTaskbarDpi();
        if (hdr.OnDisplayChange())
            HdrChanged();
        RedetectSoon(1000);
        return 0;

    case WM_DEVICECHANGE:
        /* Any device coming or going, USB ones included. Only the lighting has to look again;
         * the monitors are asked again only when one came or went (kTimerDevices). A USB link
         * that drops and comes back every few seconds would otherwise have every monitor asked
         * over DDC/CI and the Alienware bridge logged in again just as often. */
        if (wparam == DBT_DEVNODES_CHANGED)
            SetTimer(window, kTimerDevices, 1500, nullptr);
        return TRUE;

    case WM_POWERBROADCAST:
        if (wparam == PBT_APMRESUMEAUTOMATIC || wparam == PBT_APMRESUMESUSPEND) {
            RedetectSoon(3000);
            if (lighting)
                lighting->Resumed();
            suspending = false;
            AwayChanged();
            // A rule whose time came while the PC slept
            SceneTimeCheck();
        } else if (wparam == PBT_APMSUSPEND) {
            // Many boards keep the USB ports powered while asleep, and the lights with them.
            // Windows waits a moment for this to return: time for the black frames to go out.
            suspending = true;
            AwayChanged();
            if (lighting && settings::GetAutoDark())
                Sleep(500);
        } else if (wparam == PBT_POWERSETTINGCHANGE) {
            auto* setting = reinterpret_cast<const POWERBROADCAST_SETTING*>(lparam);
            if (setting && setting->PowerSetting == GUID_CONSOLE_DISPLAY_STATE && setting->DataLength >= sizeof(DWORD)) {
                DWORD state;
                memcpy(&state, setting->Data, sizeof(state));
                displays_off = state == 0; // (1: on, 2: dimmed)
                AwayChanged();
            }
        }
        return TRUE;

    case WM_WTSSESSION_CHANGE:
        if (wparam == WTS_SESSION_LOCK || wparam == WTS_SESSION_UNLOCK) {
            session_locked = wparam == WTS_SESSION_LOCK;
            hdr_for_programs.SessionLocked(session_locked);
            AwayChanged();
        }
        return 0;

    case WM_QUERYENDSESSION:
        /* Windows asks whether the session may end (not: an installer asking the program to
         * close). With "Lights out when locked or asleep" the lights go dark already, as for a
         * lock. The answer is yes, at once. This program is asked before the session's other
         * programs (see SetProcessShutdownParameters), and Windows ends it as soon as it has
         * answered WM_ENDSESSION, before asking the next one: a sign-out or shut-down that
         * another program calls off later leaves the lights dark until Lightswitch is started
         * again. */
        if (!(lparam & ENDSESSION_CLOSEAPP) && !session_ending && settings::GetAutoDark()) {
            session_ending = true;
            hdrlog::Write("Session ending (%s): Windows asks; lights out already",
                          (lparam & ENDSESSION_LOGOFF) ? "signing out" : "shutting down");
            AwayChanged();
        }
        return TRUE;

    case WM_ENDSESSION:
        if (wparam) {
            SessionEnds(lparam);
        } else if (session_ending) {
            /* Called off before this program was told to end: Windows does that only when
             * one of this program's own windows refuses. The lights as before */
            session_ending = false;
            hdrlog::Write("Session ending: called off; the lights as before");
            AwayChanged();
        }
        return 0;

    case WM_SETTINGCHANGE:
    case WM_DWMCOLORIZATIONCOLORCHANGED:
    case WM_SYSCOLORCHANGE:
        LookChanged();
        return 0;

    case WM_TIMER: {
        bool hdr_moved = false;
        if (hdr.OnTimer(wparam, hdr_moved)) {
            if (hdr_moved)
                HdrChanged();
            // The regular read also brings the tooltip's brightness figures up to date
            if (wparam == kTimerHdrPoll && (!flyout || !flyout->IsVisible()))
                RefreshTooltip();
            return 0;
        }
        switch (wparam) {
        case kTimerHdrPrograms:
            // Switched the same way as the "Use HDR" command, so the flyout and tooltip follow, but
            // to the state wanted rather than a flip of one that may be a poll old
            if (std::optional<bool> to = hdr_for_programs.OnTimer(hdr.Current(), hdr.Switching());
                to && !ToggleHdr("HDR for programs", false, *to))
                hdr_for_programs.SwitchFinished(false);
            break;
        case kTimerSceneTimes:
            SceneTimeCheck();
            break;
        case kTimerRedetect:
            KillTimer(window, kTimerRedetect);
            monitor_list = brightness::MonitorList();
            brightness->Refresh(true);
            if (lighting)
                lighting->DevicesChanged();
            break;
        case kTimerDevices: {
            KillTimer(window, kTimerDevices);
            /* A monitor without a brightness control may have been switched on at its button
             * while Windows kept it listed: its USB hub coming up is the only sign of it. That
             * asks the monitors again too, at most every 30 s, so a link that keeps dropping
             * does not have them asked every few seconds. */
            bool no_control = false;
            for (const auto& d : brightness->GetState())
                if (!d.internal && d.backlight.method == brightness::Method::None)
                    no_control = true;
            uint64_t tick = GetTickCount64();
            if (auto now = brightness::MonitorList(); now != monitor_list || (no_control && tick - devices_asked_monitors >= 30000)) {
                monitor_list = std::move(now);
                devices_asked_monitors = tick;
                brightness->Refresh(true);
            }
            if (lighting)
                lighting->DevicesChanged();
            break;
        }
        default:
            break;
        }
        return 0;
    }

    default:
        break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

std::unique_ptr<Controller> running;

LRESULT CALLBACK MainWindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_CREATE) {
        running = std::make_unique<Controller>(window);
        return 0;
    }
    if (message == WM_DESTROY) {
        running.reset();
        PostQuitMessage(0);
        return 0;
    }
    return running ? running->Handle(message, wparam, lparam) : DefWindowProcW(window, message, wparam, lparam);
}

} // namespace

HWND CreateMainWindow()
{
    WNDCLASSEXW cls {};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = MainWindowProc;
    cls.hInstance = g_module;
    cls.hIcon = LoadIconW(g_module, MAKEINTRESOURCEW(ICO_PROGRAM));
    cls.lpszClassName = app_ids::window_class;
    if (!RegisterClassExW(&cls))
        return nullptr;
    // Never shown: it exists for its messages (the icon's, Explorer's broadcasts, the timers).
    // A second start and the installer find the running program by its class.
    std::wstring title = ui_text::Get(TXT_PRODUCT);
    return CreateWindowExW(0, app_ids::window_class, title.c_str(), WS_OVERLAPPEDWINDOW, 0, 0, CW_USEDEFAULT, CW_USEDEFAULT,
                           nullptr, nullptr, g_module, nullptr);
}

} // namespace app
