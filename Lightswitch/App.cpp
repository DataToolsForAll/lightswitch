// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "App.hpp"

#include "AppIds.h"
#include "Audio.hpp"
#include "AudioChoices.hpp"
#include "AudioPanel.hpp"
#include "AwayRules.hpp"
#include "Availability.hpp"
#include "Brightness.hpp"
#include "FanSettings.h"
#include "About.hpp"
#include "FirstRun.hpp"
#include "Flyout.hpp"
#include "HdrPrograms.hpp"
#include "HdrWatch.hpp"
#include "HdrWish.hpp"
#include "Hotkeys.hpp"
#include "Lang.hpp"
#include "KeyColorsWindow.hpp"
#include "LangUse.hpp"
#include "LightingSetup.hpp"
#include "SmartLightsWindow.hpp"
#include "Menus.hpp"
#include "InfoWindow.hpp"
#include "MicMute.hpp"
#include "MonitorSwitch.hpp"
#include "Modal.hpp"
#include "NightLight.hpp"
#include "Presets.hpp"
#include "Remote.hpp"
#include "ResourceIds.h"
#include "SceneTimes.hpp"
#include "SelfTest.hpp"
#include "Settings.hpp"
#include "SessionWatch.hpp"
#include "SettingsFile.hpp"
#include "ShellRun.hpp"
#include "Tray.hpp"
#include "TrayTip.hpp"
#include "UiText.h"
#include "UpdateWatch.hpp"
#include "UpdateWindow.hpp"
#include "WinBuild.h"
#include "lighting/Lighting.hpp"
#include "lighting/ReadyScenes.hpp"
#include "lighting/Log.hpp"
#include "lighting/net/PcGone.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <dbt.h>
#include <shellscalingapi.h>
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
    kMsgAudio,                 ///< the audio service has news from Windows
    kMsgAudioTrayIcon,         ///< the audio notification icon's callback
    kMsgLightingTrayIcon,      ///< the lighting notification icon's callback
    kMsgIconWheel,             ///< the wheel turned while the pointer is on an icon (wParam: its delta)
    kMsgFans,                  ///< the sensor helper's word for the fans returned
    kMsgNewVersion,            ///< the weekly look for a new version has an answer
    kMsgMonitorsSwitched,      ///< the monitors were switched off or on, or could not be (see monitor_switch::Switch)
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
    kTimerAudioTrayRetry,
    kTimerAudioMove, ///< audio's move to or from its own icon, held back while a menu or dialog is open
    kTimerAudioCheck, ///< while the audio icon is there: a cheap check that the audio service still answers
    kTimerLightingTrayRetry,
    kTimerLightingMove, ///< lighting's move to or from its own icon, held back as audio's is
    kTimerIconWheel,    ///< while the wheel is watched over an icon: whether the pointer is still on it
    kTimerNotice,       ///< a short notice by an icon (the microphone muted by the hotkey) goes
    kTimerAudioRetry,    ///< Windows Audio didn't answer: asked again
    kTimerMics,          ///< a microphone that connected is still to be muted: tried again
    kTimerScenePrograms, ///< while scenes wait for programs: a look at what runs
    kTimerSessions,      ///< shortly after another session came or went: whose turn it is
    kTimerNewVersion,    ///< the weekly look for a new version, while that is on
    kTimerLanguage,      ///< the change to another language, held back while a menu or dialog is open
    kTimerMonitors,      ///< the displays have changed, or the monitors are off: whether they are to come back
};

/// The notification icons: the program's own (the sun), audio's and lighting's
enum class Icon
{
    None,
    Main,
    Audio,
    Lighting,
};

/// The audio notification icon's number (the program's own icon is 1)
constexpr UINT kAudioIconNumber = 2;
/// The lighting notification icon's number
constexpr UINT kLightingIconNumber = 3;
/// The lighting icon's glyph: the Lighting tab's
constexpr wchar_t kLightingGlyph = 0xEA80;

/// While the pointer rests on an icon, how often it is checked that it still does (the wheel over
/// an icon is read only then)
constexpr UINT kIconWheelCheckMs = 150;
/// What a notch of the wheel over an icon changes: the volume (as Windows' own does), the
/// displays' brightness, the lighting's brightness (as its hotkeys do)
constexpr int kWheelVolumeStep = 2;
constexpr int kWheelBrightnessStep = 5;
constexpr int kWheelLightingStep = 10;

/// How often the audio icon checks the audio service while its flyout is closed (kTimerAudioCheck)
constexpr UINT kAudioCheckMs = 5000;
/// ... and how soon Windows Audio is asked again when it didn't answer (kTimerAudioRetry)
constexpr UINT kMicsRetryMs = 500;
constexpr UINT kAudioRetryMs = 2500;
/// ... and a device that is back, when it hasn't taken its kept volume
constexpr UINT kVolumeRetryMs = 400;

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
    std::unique_ptr<sessions::Watch> sessions;
    HdrWatch hdr;
    /// The monitors off while a virtual display is used
    monitor_switch::Switch monitors;
    bool asking_monitors = false; ///< whether they are to stay off
    hdr_programs::Watcher hdr_for_programs;
    scene_times::Scheduler scenes_by_time;
    update_watch::Watcher new_versions;
    bool balloon_opens_update = false; ///< the notice shown last is about a new version
    audio::choices::Arrivals scene_devices; ///< the audio devices usable at the last look (scenes on a device connecting)
    std::unique_ptr<brightness::Service> brightness;
    std::unique_ptr<lighting::Engine> lighting;
    std::wstring monitor_list; ///< the monitors Windows listed at the last detection (brightness::MonitorList)
    uint64_t devices_asked_monitors = 0; ///< when a USB change last asked the monitors again (GetTickCount64)
    std::unique_ptr<audio::Service> audio;
    std::unique_ptr<Flyout> flyout;
    // While audio has its own notification icon (the setting "AudioTray"): that icon and its flyout
    std::unique_ptr<Tray> audio_tray;
    std::unique_ptr<Flyout> audio_flyout;
    wchar_t audio_glyph = 0; ///< the volume glyph the audio icon shows
    int audio_bar = -1;      ///< ... and the volume its bar shows (0 muted)
    /// The default microphone muted, as the lights and the audio icon's badge show it
    bool mic_muted_shown = false;
    int mic_light_shown = -1; ///< ... on which lights (settings::GetMicMuteLight), -1 not yet
    /// A short notice by an icon (TrayTip), gone after a moment
    std::unique_ptr<TrayTip> notice_tip;
    // While lighting has its own notification icon (the setting "LightingTray"): that icon and its flyout
    std::unique_ptr<Tray> lighting_tray;
    std::unique_ptr<Flyout> lighting_flyout;
    int lighting_icon_state = -1; ///< what the lighting icon's glyph shows: its opacity
    /* The wheel over an icon. Windows sends a notification icon no wheel messages, so while the
     * pointer rests on one a low-level mouse hook passes the wheel on (the taskbar has it), until
     * the pointer leaves the icon. (Not raw input: a process registers for the mouse's raw input
     * once, and the Razer wake watch has that registration.) The hook lives on a thread of its own
     * that does nothing else: every mouse event in the system waits for the thread that holds the
     * hook, and Windows drops a hook that keeps it waiting, so slow work on this thread (a flyout
     * opening) must not hold it. */
    Icon wheel_icon = Icon::None;
    /* What the wheel turned, added up by the hook until the window takes it: one message waits
     * at most, so turns that come faster than they are taken in are not queued behind it */
    static inline std::atomic<int> wheel_sum { 0 };
    static inline std::atomic<bool> wheel_posted { false };
    /// While the wheel turns over an icon: a tooltip of our own shows its value (the shell's is held)
    std::unique_ptr<TrayTip> wheel_tip;
    Icon wheel_tip_icon = Icon::None;
    std::thread wheel_thread;
    DWORD wheel_thread_id = 0;
    RECT wheel_bounds {};           ///< where the icon was when the pointer came onto it
    static inline HWND wheel_window = nullptr; ///< (for the hook, which has no context of its own)
    int wheel_rest = 0;             ///< a part of a notch left over (fine-grained wheels)
    int wheel_volume = -1;          ///< the volume the wheel set last, until Windows reports it back
    ULONGLONG wheel_volume_until = 0;
    /* The brightness the wheel set last (SDR content, backlight), held a while: the displays
     * report back late, and a notch counted from an older report would go back */
    int wheel_brightness[2] = { -1, -1 };
    ULONGLONG wheel_brightness_until = 0;

    bool sensor_helper_busy = false;
    bool selftest_running = false;
    std::string setup_zone;    ///< the zone a flyout row wants the devices window opened at
    bool setup_split = false;  ///< ... and its Split dialog with it
    std::string key_colors_zone; ///< the zone a flyout row wants the Key colors window for
    // Nobody is looking: the session is locked, the PC is going to sleep, the displays are off
    bool session_locked = false, suspending = false, displays_off = false;
    bool lock_asked = false;  ///< `session_locked` is what Windows answered, not what it told of
    bool unlock_owed = false; ///< unlocked while the other copy still had the devices: the scenes wait for it
    net::PcGone pc_gone; ///< for the lights of the room
    // ... or no display is on: the monitors switched off with their own buttons, or Windows
    // drives none but virtual ones (the brightness service judges it, see brightness::Presence)
    bool monitors_off = false;
    bool watching = false; ///< the brightness service is asked whether any display is on
    // ... or the session is ending: Windows asks whether it may, and the lights go out already
    bool session_ending = false;
    bool nobody_there = false; ///< any of the above, as AwayChanged last saw it
    HPOWERNOTIFY display_state_notify = nullptr;
    availability::Memory pc; ///< what this PC has now, and has had

    // Start and stop
    void BuildFlyout();
    void Stop(bool leave_dark = false);
    void SessionEnds(LPARAM how);

    // HDR
    /// `origin` names what asked, for the log; `by_user` false: HDR for programs asks for it,
    /// with `to` the state it wants (else the switch flips)
    bool ToggleHdr(const char* origin, bool by_user = true, std::optional<bool> to = std::nullopt);
    void HdrChanged();
    bool DesktopShows() const;
    void HdrWishDue();
    hdr_wish::Wish hdr_wish; ///< a switch to be done once the desktop is back
    void HdrSwitchDone(WPARAM wparam, LPARAM lparam);

    // Notification icon and flyout
    std::wstring Tooltip() const;
    void RefreshTooltip();
    void Balloon(const std::wstring& text, DWORD kind = NIIF_INFO);
    void TellOfVersion(const std::optional<update_watch::Notice>& notice);
    RECT AnchorAt(const Tray& icon, std::optional<POINT> click) const;
    Flyout::Callbacks FlyoutCallbacks();
    void OpenFlyout(std::optional<POINT> click = std::nullopt);
    void IconClicked(Icon which, POINT at);
    int DisplayLevel() const;
    void DisplayLevelFollows();
    int LightingAlpha() const;
    void HideFlyouts(const Flyout* except = nullptr);
    Tray* IconTray(Icon which);

    // The wheel over an icon
    void WatchWheel(Icon which);
    void StopWheel();
    void WheelTurned(int delta);
    void WheelTipFollows();
    void EndWheelTip();
    static LRESULT CALLBACK WheelHook(int code, WPARAM wparam, LPARAM lparam);
    void IconWheel(Icon which, int notches);

    // Audio's own notification icon
    void BuildAudioIcon();
    void MoveAudio(bool to_own_icon);
    void OpenAudioFlyout(std::optional<POINT> click = std::nullopt);
    void AudioIconMenu(POINT at);
    void AudioChanged();
    /// While Windows Audio doesn't answer it is asked again every few seconds, whether or not
    /// anything shows audio: the remembered devices and the mute hotkey need it too
    void AudioRetryFollows()
    {
        if (audio && audio->RereadWanted())
            SetTimer(window, kTimerAudioRetry, kAudioRetryMs, nullptr);
        else if (audio && audio->VolumesWaiting())
            SetTimer(window, kTimerAudioRetry, kVolumeRetryMs, nullptr);
    }
    void AudioShown();
    void AudioIconFollows();
    wchar_t AudioGlyph() const;
    int AudioBar() const;
    std::wstring AudioTooltip() const;
    void ToggleOutputMute();
    /// The hotkey: every active microphone muted, or (all of them muted already) on again
    void ToggleMicMute();
    /// Whether the default microphone is muted, and the one for calls with it
    bool MicMuted() const;
    std::vector<mic_mute::Mic> Mics() const;
    /// `waited`: a moment has passed since a microphone could not be muted
    void MicsFollow(bool waited = false);
    void KeepMicsMuted();
    mic_mute::Held mic_held;             ///< what the mute hotkey has muted
    std::set<std::wstring> mics_stored;  ///< mic_held.own as stored
    bool mics_waiting = false;           ///< kTimerMics is running
    bool mics_to_say = false;            ///< the notice is due once no microphone is waited for
    /// The lights and the audio icon's badge as the default microphone's mute is now
    void MicIndicatorFollows();
    /// Says `text` for a moment by the icon that shows audio
    void ShowNotice(const std::wstring& text, Tray* icon = nullptr);
    /// The monitors off or on; no `on`: whichever they aren't
    remote::Answer SwitchMonitors(const char* origin, std::optional<bool> on = {});
    void MonitorsSwitched(WPARAM wparam, LPARAM lparam);
    void AskMonitorsStayOff();
    /// What there is to switch has perhaps changed: the menu, the flyout and the timer follow
    void MonitorsFollow();
    void MonitorsAgain();

    // Lighting's own notification icon
    void BuildLightingIcon();
    void MoveLighting(bool to_own_icon);
    void OpenLightingFlyout(std::optional<POINT> click = std::nullopt);
    void LightingIconMenu(POINT at);
    void LightingShown();
    void LightingIconFollows();
    std::wstring LightingTooltip() const;

    // Menus and commands
    /// What this PC has now is noted, and what shows it follows (see Availability.hpp)
    void PcChanged();
    menus::Shape MenuShape();
    void LanguageChanged();
    void TrayMenu(HWND owner, POINT at, Tray::Anchor anchor);
    void SettingsMenu(HWND owner, POINT at);
    void PresetsMenu(HWND owner, POINT at);
    void Command(UINT id);
    void Quit();
    void HotkeyPressed(hotkeys::Action action);
    void SceneHotkeyPressed(const std::wstring& stored);
    void TellScene(lighting::SceneResult result);
    void SceneTimeCheck();
    void SceneApplied();
    void SceneDevicesChanged();

    /// Somebody else uses the PC now, or this copy's user is back (see SessionWatch.hpp)
    void LetGo();
    void TakeBack();
    /// Asks whether the session is locked, as its start and its user's return aren't told
    void AskLocked();
    /// The session was locked or unlocked
    void LockChanged(bool locked);
    /// This copy's user is the one who uses the PC: only then is anything set or switched
    bool Drives() const { return !sessions || sessions->Drives(); }

    void AskHelper(const std::wstring& helper, const wchar_t* verb, UINT message, WPARAM what);
    void MemoryTemperaturesClicked();
    void FansClicked(int profile);
    void FansDone(int profile, bool started, unsigned long exit_code);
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
    , monitors(window_, kMsgMonitorsSwitched)
    , hdr_for_programs({ window_, kTimerHdrPrograms })
    , scenes_by_time({ window_, kTimerSceneTimes, kTimerScenePrograms })
    , new_versions({ window_, kTimerNewVersion, kMsgNewVersion })
{
    modal::SetQuitTarget(window, WM_COMMAND, CMD_QUIT);
    show_flyout_message = RegisterWindowMessageW(app_ids::show_flyout_message);

    settings::RepairSignInEntry();
    hdrlog::Write("%ls " VERSION_STR " starting, Windows build %lu", app_ids::product, winbuild::Current());

    sessions = std::make_unique<sessions::Watch>(sessions::Watch::Wiring {
        window, kTimerSessions, [this] { LetGo(); }, [this] { TakeBack(); } });
    AskLocked();

    monitor_list = brightness::MonitorList();
    brightness = std::make_unique<brightness::Service>(window, kMsgBrightness, true);
    brightness->SetBacklightInHdr(settings::GetBacklightInHdr());
    AwayChanged(); // (starts asking the monitors whether they are on, if the setting is on)
    // Dark from the start when Windows' list of displays already says nobody can see the lights
    lighting = std::make_unique<lighting::Engine>(window, kMsgLighting, true,
                                                  monitors_off || (settings::GetAutoDark() && session_locked), Drives());
    AwayChanged(); // (with Lighting off, the monitors are not asked)
    audio = std::make_unique<audio::Service>(window, kMsgAudio);
    for (const std::wstring& id : settings::GetMicsMuted())
        mics_stored.insert(id);
    mic_held.own = mics_stored;
    // (what changed while the program wasn't running is put right now)
    audio->Remember(settings::GetAudioRemember() && Drives(), false);
    AudioRetryFollows();
    // (what is connected now: a scene on a device connecting waits for the next one)
    SceneDevicesChanged();
    MicIndicatorFollows();
    BuildFlyout();
    hotkeys::RegisterAll(window);
    // A rule that came into force while the program wasn't running
    SceneTimeCheck();

    tray.SetHdrOn(hdr.Current() == hdrctl::State::On);
    tray.Show(Tooltip());
    if (settings::GetAudioTray())
        BuildAudioIcon();
    if (lighting && settings::GetLightingTray())
        BuildLightingIcon();

    // Off at the end of the last time (it was ended by force): they come on now
    monitors.on_off = settings::SetMonitorsLeftOff;
    if (settings::GetMonitorsLeftOff()) {
        monitors.LeftOff();
        MonitorsFollow();
    }

    // Told when the displays go off, for "lights out" (and when the session is locked, by `sessions`)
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
    Stop();
    sessions.reset(); // (the devices are handed back: another copy may have them)
}

/// Lights out while nobody can see them, if the user wants that
void Controller::AwayChanged()
{
    const away::Options options { settings::GetAutoDark(), settings::GetMonitorDark() };
    away::Now now { session_locked, suspending, session_ending, displays_off, monitors_off, !Drives(),
                    !lighting || lighting->OutputsEnabled() }; // (before the lighting starts it counts as on)
    /* The monitors are only asked while that can change something (away::Watch). When that ends, a
     * "no display is on" ends with it, and is judged afresh once they are asked again (until then
     * every display counts as on). */
    const bool watch = away::Watch(now, options);
    if (lighting)
        lighting->SetPcGone(pc_gone.Now(suspending || session_ending, !session_locked && !displays_off)); // (before the lights go dark: see there)
    if (monitors_off && !watch) {
        monitors_off = false;
        hdrlog::Write("Lights out for no display on: ended, as %s; the monitors are asked again afterwards",
                      !options.monitors_off ? "the setting is off"
                          : !now.lit         ? "Lighting is off"
                                             : "the session is locked or ending, the PC sleeps or Windows has the displays off");
    }
    /* As the asking starts (at the start, after an unlock or a wake, or with the setting or
     * Lighting switched on), Windows' list of displays may already say that none is on (only virtual ones): then
     * the lights stay dark from the outset, rather than lighting up until the looks agree, and
     * come on at the first look that finds a display on. */
    std::wstring why;
    if (watch && !watching && !monitors_off && brightness::NoDisplayOn(why)) {
        monitors_off = true;
        hdrlog::Write("Lights out: no display is on (%ls)", why.c_str());
    }
    watching = watch;
    if (brightness)
        brightness->SetWatch(!watch ? brightness::Watch::Off : monitors_off ? brightness::Watch::Quick : brightness::Watch::Normal,
                             monitors_off);
    now.none_on = monitors_off;
    if (lighting)
        lighting->SetAway(away::Dark(now, options));
    // Back, with the settings on or off: other programs set their devices up again then
    bool now_gone = away::Nobody(now);
    bool returned = std::exchange(nobody_there, now_gone) && !now_gone;
    if (returned && lighting)
        lighting->SomebodyBack();
    if (hdr.SetAway(now_gone))
        HdrChanged();
    HdrWishDue();
}

/// The brightness service has looked at the displays: whether any of them is on has changed
void Controller::MonitorsChecked()
{
    if (!brightness || !watching) // (an answer from before that ended)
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

/// What the flyouts' controls do (the audio icon's flyout uses the few that apply to it)
Flyout::Callbacks Controller::FlyoutCallbacks()
{
    Flyout::Callbacks on;
    on.toggle_hdr = [this] { ToggleHdr("the flyout"); };
    on.show_menu = [this](HWND owner, POINT at) { SettingsMenu(owner, at); };
    on.show_presets = [this](HWND owner, POINT at) { PresetsMenu(owner, at); };
    // The flyout may be destroyed by what these do, so they arrive as commands, later
    on.open_lighting_setup = [this] { PostMessageW(window, WM_COMMAND, CMD_LIGHTING_SETUP, 0); };
    on.open_smart_lights = [this] { PostMessageW(window, WM_COMMAND, CMD_SMART_LIGHTS, 0); };
    on.zone_setup = [this](const std::string& zone_key, bool split) {
        setup_zone = zone_key;
        setup_split = split;
        PostMessageW(window, WM_COMMAND, CMD_ZONE_SETUP, 0);
    };
    on.key_colors = [this](const std::string& zone_key) {
        key_colors_zone = zone_key;
        PostMessageW(window, WM_COMMAND, CMD_KEY_COLORS, 0);
    };
    on.pick_screen_picture = [this] { PostMessageW(window, WM_COMMAND, CMD_SCREEN_PICTURE, 0); };
    on.pick_screen_background = [this] { PostMessageW(window, WM_COMMAND, CMD_SCREEN_BACKGROUND, 0); };
    on.open_screen_stats = [this] { PostMessageW(window, WM_COMMAND, CMD_SCREEN_STATS, 0); };
    on.return_focus = [this] { tray.ReturnFocus(); };
    // The Display page's Link displays and Redetect, and the bottom bar's display settings button
    on.toggle_link_displays = [this] { PostMessageW(window, WM_COMMAND, CMD_LINK_DISPLAYS, 0); };
    on.toggle_monitors = [this] { PostMessageW(window, WM_COMMAND, CMD_MONITORS, 0); };
    on.redetect_displays = [this] { PostMessageW(window, WM_COMMAND, CMD_REDETECT, 0); };
    on.open_display_settings = [this] { PostMessageW(window, WM_COMMAND, CMD_WINDOWS_DISPLAY_SETTINGS, 0); };
    // Either way one flyout is destroyed, possibly the one asking: as a command, later
    on.audio_to_tray = [this] { PostMessageW(window, WM_COMMAND, CMD_AUDIO_TRAY, 0); };
    on.audio_to_flyout = [this] { PostMessageW(window, WM_COMMAND, CMD_AUDIO_TRAY, 0); };
    on.lighting_to_tray = [this] { PostMessageW(window, WM_COMMAND, CMD_LIGHTING_TRAY, 0); };
    on.lighting_to_flyout = [this] { PostMessageW(window, WM_COMMAND, CMD_LIGHTING_TRAY, 0); };
    on.lighting_redrawn = [this] { LightingIconFollows(); };
    return on;
}

void Controller::BuildFlyout()
{
    flyout = std::make_unique<Flyout>(*brightness, lighting.get(), audio.get(), FlyoutCallbacks());
    flyout->SetHdrState(hdr.Current(), false);
    PcChanged();
    flyout->SetLinked(settings::GetLinkDisplays());
    MonitorsFollow();
    flyout->SetAudioTab(!settings::GetAudioTray());
    flyout->SetLightingTab(!settings::GetLightingTray());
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
    bool in_loop = modal::Active();
    if (in_loop) {
        (void)flyout.release();
        (void)audio_flyout.release();
        (void)lighting_flyout.release();
        leave_dark = true;
    } else {
        lighting_setup::Close();
        key_colors_window::Close();
        smart_lights_window::Close();
    }
    // The flyouts first: they use the services
    flyout.reset();
    audio_flyout.reset();
    lighting_flyout.reset();
    if (leave_dark) {
        (void)lighting.release();
        (void)brightness.release();
    }
    // (the flyouts left as they are use the audio service too)
    if (in_loop)
        (void)audio.release();
    lighting.reset();
    brightness.reset();
    audio.reset();
    StopWheel();
    tray.Hide();
    if (audio_tray) {
        KillTimer(window, kTimerAudioCheck);
        audio_tray->Hide();
    }
    if (lighting_tray)
        lighting_tray->Hide();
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
    monitors.PutBack(1500);
    if (!lighting || !settings::GetAutoDark()) {
        hdrlog::Write("Session ending: shutting down");
        // (within 4 s, before Windows says the program holds up the sign-out or shut-down)
        EndProcessAfter(4000, "Session ending");
        if (lighting) {
            lighting->SetPcGone(true);
            // (with a window or menu open nothing is handed back, see Stop; the room's lights are)
            if (modal::Active())
                lighting->WaitForSmartLights(1500);
        }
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

/// Every light goes back to its own software, and nothing is put right any more: neither sound
/// devices nor HDR. What is shown and stored stays, for the way back.
void Controller::LetGo()
{
    HideFlyouts();
    monitors.PutBack(0);
    if (lighting)
        lighting->LetGo();
    if (audio)
        audio->Remember(false, false);
    AwayChanged();
}

/// As a start of the program: what changed meanwhile is put right
void Controller::TakeBack()
{
    AskLocked();
    MonitorsAgain(); // (letting go, they may not have come on: Windows refuses that once somebody else is in front of the PC)
    AwayChanged(); // (before a thread runs: nothing lights up that nobody can see)
    if (lighting)
        lighting->TakeBack();
    if (audio) {
        audio->Refresh();
        audio->Remember(settings::GetAudioRemember(), false);
        AudioRetryFollows();
        SceneDevicesChanged();
        MicsFollow();
        MicIndicatorFollows();
    }
    RedetectSoon(1000);
    SceneTimeCheck();
    if (std::exchange(unlock_owed, false) && !session_locked && lighting
        && scenes_by_time.Happened(scene_times::Trigger::Unlocked, {}, *lighting, audio.get()))
        SceneApplied();
}

void Controller::AskLocked()
{
    session_locked = lock_asked = sessions::Watch::Locked();
    hdr_for_programs.SessionLocked(session_locked);
}

void Controller::LockChanged(bool locked)
{
    lock_asked = false;
    session_locked = locked;
    hdr_for_programs.SessionLocked(locked);
    if (!locked)
        MonitorsAgain(); // (on the lock screen Windows lets nobody switch them)
    AwayChanged();
    unlock_owed = !locked && !Drives();
    if (lighting && Drives()
        && scenes_by_time.Happened(locked ? scene_times::Trigger::Locked : scene_times::Trigger::Unlocked, {}, *lighting, audio.get()))
        SceneApplied();
}

//---------------------------------------------------------------------------------------------
// HDR

bool Controller::ToggleHdr(const char* origin, bool by_user, std::optional<bool> to)
{
    if (!hdr.BeginSwitch(origin, to)) {
        // A middle click on the icon or the hotkey, where there is nothing to switch: not without a word
        if (by_user && hdr.Current() == hdrctl::State::Unavailable)
            ShowNotice(pc.Of(availability::Hdr) == availability::State::Never ? ui_text::Get(TXT_TIP_NO_HDR)
                                                                              : std::wstring(T(L"The HDR display is off or not connected")));
        return false;
    }
    // A switch by hand while a listed program runs is the user's choice, not one to undo later
    if (by_user) {
        hdr_for_programs.UserSwitched();
        hdr_wish.Asked(DesktopShows());
    } else {
        hdr_wish.OtherAsked();
    }
    if (flyout)
        flyout->SetHdrState(hdr.Current(), true);
    return true;
}

/// Whether the desktop shows, and with it whether Windows switches HDR when asked
bool Controller::DesktopShows() const
{
    return !session_locked && Drives() && hdr_programs::DesktopShows();
}

/// A switch the user asked for that Windows refused as the desktop didn't show: once it does
void Controller::HdrWishDue()
{
    if (!hdr_wish.Waits() || hdr.Switching())
        return;
    if (std::optional<bool> to = hdr_wish.Look(hdr.Current(), DesktopShows())) {
        hdrlog::Write("HDR: the desktop is back; trying the switch %s once more", *to ? "on" : "off");
        if (ToggleHdr("a switch refused before", true, *to))
            hdr_wish.Again();
    }
}

/// HDR is in a new state (switched here or elsewhere): everything that shows it, and the
/// brightness service (which slider does what depends on HDR), catches up
void Controller::HdrChanged()
{
    PcChanged();
    RefreshTooltip();
    tray.SetHdrOn(hdr.Current() == hdrctl::State::On);
    if (flyout)
        flyout->SetHdrState(hdr.Current(), hdr.Switching());
    if (brightness)
        brightness->Refresh(true);
}

void Controller::HdrSwitchDone(WPARAM wparam, LPARAM lparam)
{
    bool moved = false, refused = false, to = false;
    bool switched = hdr.FinishSwitch(wparam, lparam, &moved, &refused, &to);
    bool later = hdr_wish.Finished(to, switched, DesktopShows());
    if (later)
        hdrlog::Write("HDR: Windows refused while the desktop didn't show; tried again when it is back");
    // A switch that found every display there already changed nothing that is to be undone later
    hdr_for_programs.SwitchFinished(moved, refused);
    if (!switched && !later)
        Balloon(ui_text::Get(TXT_HDR_SWITCH_FAILED), NIIF_ERROR);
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
    std::wstring text;
    // (a PC that never had an HDR display isn't told so every time)
    if (pc.Of(availability::Hdr) != availability::State::Never)
        text = ui_text::Get(hdr_line) + L"\n";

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
                value = lang::Percent(*d.backlight.percent);
            else
                value += (value.empty() ? L"" : T(L", ")) + ui_text::WithNumber(TXT_TIP_BACKLIGHT, *d.backlight.percent);
        }
        return value;
    };
    if (known.empty())
        return text + ui_text::Get(TXT_TIP_BRIGHTNESS_UNKNOWN);
    text += ui_text::Get(TXT_BRIGHTNESS);
    if (known.size() == 1)
        return lang::Fill(T(L"%1: %2"), { text, percent(known.front()) }); // lang: a name and its value
    for (const auto& display : known)
        text += L"\n" + lang::Fill(T(L"%1: %2"), { brightness::ShownName(display.name), percent(display) });
    constexpr size_t kLimit = 127;
    if (text.size() > kLimit)
        text = text.substr(0, kLimit - 1) + L"…";
    return text;
}

void Controller::RefreshTooltip()
{
    tray.SetTooltip(Tooltip());
    DisplayLevelFollows();
}

/* How bright the sun is drawn: the brightness the wheel over it sets, the primary display's
 * (else the first one's): SDR content where HDR is on, the monitor backlight where it is off.
 * -1 (drawn full) while no display has a brightness Lightswitch can set. */
int Controller::DisplayLevel() const
{
    if (!brightness)
        return -1;
    auto state = brightness->GetState();
    const brightness::DisplayState* base = nullptr;
    int level = -1;
    bool held = GetTickCount64() < wheel_brightness_until;
    for (const auto& d : state)
        for (auto kind : { brightness::Kind::SdrContent, brightness::Kind::Backlight }) {
            const auto& c = d.Of(kind);
            if (c.method == brightness::Method::None || !c.applies || !c.percent)
                continue;
            if (!base || (d.primary && !base->primary)) {
                base = &d;
                int wheel = wheel_brightness[kind == brightness::Kind::SdrContent ? 0 : 1];
                level = held && wheel >= 0 ? wheel : *c.percent;
            }
            break;
        }
    return level < 0 ? -1 : std::clamp(level, 0, 100);
}

void Controller::DisplayLevelFollows()
{
    tray.SetLevel(DisplayLevel());
}

void Controller::Balloon(const std::wstring& text, DWORD kind)
{
    balloon_opens_update = false;
    tray.Notify(ui_text::View(TXT_PRODUCT), text, kind);
}

/// Quietly: no sound, not over a game or a presentation (Windows shows it afterwards)
void Controller::TellOfVersion(const std::optional<update_watch::Notice>& notice)
{
    if (!notice)
        return;
    balloon_opens_update = notice->opens_window;
    tray.Notify(notice->title, notice->text, (notice->warning ? NIIF_WARNING : NIIF_INFO) | NIIF_NOSOUND | NIIF_RESPECT_QUIET_TIME, true);
}

/// Where a flyout opens: at its icon; when the shell can't say where that is, at the click (or
/// the pointer)
RECT Controller::AnchorAt(const Tray& icon, std::optional<POINT> click) const
{
    if (std::optional<RECT> bounds = icon.Bounds())
        return *bounds;
    POINT at {};
    if (click)
        at = *click;
    else
        GetCursorPos(&at);
    return { at.x, at.y, at.x + 1, at.y + 1 };
}

void Controller::OpenFlyout(std::optional<POINT> click)
{
    if (!flyout)
        return;
    RECT anchor = AnchorAt(tray, click);
    HideFlyouts(flyout.get());
    // The brightness may have been changed elsewhere (keys, the monitor's own buttons)
    brightness->Refresh(false);
    flyout->SetHdrState(hdr.Current(), hdr.Switching());
    flyout->Show(anchor);
    // An Audio page on screen has just read the devices again: the audio icon matches it
    AudioIconFollows();
}

/// Hides the flyouts, all of them or all but one
void Controller::HideFlyouts(const Flyout* except)
{
    for (Flyout* f : { flyout.get(), audio_flyout.get(), lighting_flyout.get() })
        if (f && f != except)
            f->Hide();
}

Tray* Controller::IconTray(Icon which)
{
    switch (which) {
    case Icon::Main:
        return &tray;
    case Icon::Audio:
        return audio_tray.get();
    case Icon::Lighting:
        return lighting_tray.get();
    default:
        return nullptr;
    }
}

/// A click on a notification icon, or Enter on it: its flyout opens, or closes
void Controller::IconClicked(Icon icon, POINT at)
{
    Flyout* which = icon == Icon::Audio ? audio_flyout.get() : icon == Icon::Lighting ? lighting_flyout.get() : flyout.get();
    if (!which)
        return;
    ULONGLONG now = GetTickCount64();
    if (which->IsVisible()) {
        // Enter on the focused icon arrives twice; the second is not a request to close
        if (now - which->GetLastShowTime() >= kSameGestureMs)
            which->Hide();
        return;
    }
    // A click on the icon while the flyout is open first takes the focus from it, which hides
    // it; that same click must not open it again
    if (now - which->GetLastHideTime() < kSameGestureMs)
        return;
    if (icon == Icon::Audio)
        OpenAudioFlyout(at);
    else if (icon == Icon::Lighting)
        OpenLightingFlyout(at);
    else
        OpenFlyout(at);
}

//---------------------------------------------------------------------------------------------
// The wheel over a notification icon: the audio icon's volume, the program's icon the displays'
// brightness (all of them, as Link displays sets them), the lighting icon the lighting's brightness

/// The pointer is on an icon (its callback says so as it moves there): its wheel is read until
/// the pointer leaves it
void Controller::WatchWheel(Icon which)
{
    // (a late callback from an icon that has gone: nothing to turn)
    if (!IconTray(which))
        return;
    POINT at {};
    GetCursorPos(&at);
    if (wheel_icon != which || !PtInRect(&wheel_bounds, at)) {
        if (wheel_icon != which)
            EndWheelTip();
        wheel_icon = which;
        wheel_rest = 0;
        // Asked once here, not at each turn: the shell can be slow to say, or not say for a moment
        Tray* icon = IconTray(which);
        std::optional<RECT> bounds = icon ? icon->Bounds() : std::nullopt;
        if (bounds && PtInRect(&*bounds, at)) {
            wheel_bounds = *bounds;
        } else {
            // (where the shell doesn't say: an icon's size around the pointer)
            int half = MulDiv(12, GetDpiForWindow(window), 96);
            wheel_bounds = { at.x - half, at.y - half, at.x + half, at.y + half };
        }
    }
    if (!wheel_thread.joinable()) {
        wheel_window = window;
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ready)
            return;
        wheel_thread = std::thread([this, ready] {
            MSG msg;
            // (the thread's message queue, so that WM_QUIT can reach it)
            PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
            wheel_thread_id = GetCurrentThreadId();
            HHOOK hook = SetWindowsHookExW(WH_MOUSE_LL, WheelHook, GetModuleHandleW(nullptr), 0);
            SetEvent(ready);
            if (!hook)
                return;
            // The hook is called from this loop; it ends with StopWheel's WM_QUIT
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            }
            UnhookWindowsHookEx(hook);
        });
        // (only as long as the thread takes to set the hook)
        WaitForSingleObject(ready, INFINITE);
        CloseHandle(ready);
    }
    SetTimer(window, kTimerIconWheel, kIconWheelCheckMs, nullptr);
}

void Controller::StopWheel()
{
    KillTimer(window, kTimerIconWheel);
    if (wheel_thread.joinable()) {
        PostThreadMessageW(wheel_thread_id, WM_QUIT, 0, 0);
        wheel_thread.join();
        wheel_thread_id = 0;
    }
    wheel_sum = 0;
    EndWheelTip();
    wheel_icon = Icon::None;
    wheel_bounds = {};
    wheel_rest = 0;
}

/// Every mouse event while the pointer is on an icon: the wheel's turns are posted on (the hook
/// has to return at once), everything goes on to the rest of the system unchanged
LRESULT CALLBACK Controller::WheelHook(int code, WPARAM wparam, LPARAM lparam)
{
    if (code == HC_ACTION && wparam == WM_MOUSEWHEEL && wheel_window) {
        const auto* m = reinterpret_cast<const MSLLHOOKSTRUCT*>(lparam);
        wheel_sum.fetch_add(static_cast<SHORT>(HIWORD(m->mouseData)));
        if (!wheel_posted.exchange(true) && !PostMessageW(wheel_window, kMsgIconWheel, 0, 0))
            wheel_posted = false;
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

void Controller::WheelTurned(int delta)
{
    if (wheel_icon == Icon::None)
        return;
    // Only while the pointer is on the icon (the timer may not have seen it leave yet)
    POINT at {};
    if (!GetCursorPos(&at) || !PtInRect(&wheel_bounds, at)) {
        StopWheel();
        return;
    }
    wheel_rest += delta;
    int notches = wheel_rest / WHEEL_DELTA;
    if (notches == 0)
        return;
    wheel_rest -= notches * WHEEL_DELTA;
    IconWheel(wheel_icon, notches);
    if (wheel_icon == Icon::None)
        return;
    // The value shows in a tooltip of our own while the wheel turns (the shell's can't keep up)
    if (wheel_tip_icon != wheel_icon) {
        EndWheelTip();
        if (Tray* icon = IconTray(wheel_icon)) {
            icon->HoldTooltip(true);
            wheel_tip_icon = wheel_icon;
        }
    }
    WheelTipFollows();
}

/// The wheel's tooltip shows the icon's tooltip text as it is now
void Controller::WheelTipFollows()
{
    if (wheel_tip_icon == Icon::None)
        return;
    Tray* icon = IconTray(wheel_tip_icon);
    if (!icon) {
        EndWheelTip();
        return;
    }
    if (!wheel_tip)
        wheel_tip = std::make_unique<TrayTip>(window);
    // By where the pointer found the icon: the shell's own place for it is the main taskbar's,
    // also when the pointer is on another display's
    wheel_tip->Show(icon->Tooltip(), wheel_bounds, icon->DarkTaskbar());
}

void Controller::EndWheelTip()
{
    if (wheel_tip)
        wheel_tip->Hide();
    if (wheel_tip_icon != Icon::None)
        if (Tray* icon = IconTray(wheel_tip_icon))
            icon->HoldTooltip(false);
    wheel_tip_icon = Icon::None;
}

void Controller::IconWheel(Icon which, int notches)
{
    if (which == Icon::Audio && audio) {
        const audio::Device* output = audio->Default(audio::Flow::Output);
        if (!output || !output->has_volume)
            return;
        // Several notches come faster than Windows reports each one back: from the last one set
        ULONGLONG now = GetTickCount64();
        int from = wheel_volume >= 0 && now < wheel_volume_until ? wheel_volume : output->volume;
        int to = std::clamp(from + notches * kWheelVolumeStep, 0, 100);
        wheel_volume = to;
        wheel_volume_until = now + 700;
        std::wstring id = output->id;
        bool muted = output->muted;
        bool changed = false;
        if (to != output->volume)
            changed |= audio->SetVolume(id, to);
        // Turning it up unmutes, as Windows' own volume does
        if (muted && notches > 0)
            changed |= audio->SetMute(id, false);
        if (changed) {
            if (flyout)
                flyout->OnAudioLevels();
            if (audio_flyout)
                audio_flyout->OnAudioLevels();
            AudioIconFollows();
        }
    } else if (which == Icon::Main && brightness) {
        /* Every display, as Link displays sets them: SDR content where HDR is on, the monitor
         * backlight where it is off (each from the primary display's value, else the first one's) */
        auto state = brightness->GetState();
        bool changed = false;
        ULONGLONG now = GetTickCount64();
        bool held = now < wheel_brightness_until;
        for (auto kind : { brightness::Kind::SdrContent, brightness::Kind::Backlight }) {
            int& wheel = wheel_brightness[kind == brightness::Kind::SdrContent ? 0 : 1];
            const brightness::DisplayState* base = nullptr;
            for (const auto& d : state) {
                const auto& c = d.Of(kind);
                if (c.method == brightness::Method::None || !c.applies || !c.percent)
                    continue;
                if (!base || (d.primary && !base->primary))
                    base = &d;
            }
            if (!base) {
                wheel = -1;
                continue;
            }
            // From the last value the wheel set while that is fresh, not from a report that
            // may not have caught up with it yet
            int from = held && wheel >= 0 ? wheel : *base->Of(kind).percent;
            int to = brightness::StepTo(from, notches * kWheelBrightnessStep, base->Of(kind).steps);
            wheel = to;
            if (to != from || to != *base->Of(kind).percent) {
                brightness->SetBrightnessAll(kind, to);
                changed = true;
            }
        }
        wheel_brightness_until = now + 1500;
        if (changed) {
            if (flyout)
                flyout->OnBrightnessChanged();
            RefreshTooltip();
        }
    } else if (which == Icon::Lighting && lighting) {
        lighting::Look look = lighting->GetLook();
        int to = std::clamp(look.brightness + notches * kWheelLightingStep, 0, 100);
        if (to == look.brightness)
            return;
        look.brightness = to;
        lighting->SetLook(look);
        LightingShown();
        lighting_setup::Refresh();
        key_colors_window::Refresh();
    }
}

//---------------------------------------------------------------------------------------------
// Audio's own notification icon

/// The audio icon and its flyout, made and shown (at the start with the setting on, or when
/// audio moves to its own icon)
void Controller::BuildAudioIcon()
{
    MicIndicatorFollows();
    if (!audio_tray) {
        // The glyph is drawn at run time: the volume of the default output, by level
        auto draw = [this](UINT, int width, int height, bool light) {
            return tray_glyph::FromFont(AudioGlyph(), width, height, light, 0xE995, AudioBar(), 255,
                                        mic_muted_shown ? 0xE81123u : 0u);
        };
        audio_tray = std::make_unique<Tray>(Tray::Wiring { window, kMsgAudioTrayIcon, kTimerAudioTrayRetry }, kAudioIconNumber,
                                            std::move(draw));
    }
    if (!audio_flyout) {
        Flyout::Callbacks on = FlyoutCallbacks();
        on.return_focus = [this] {
            if (audio_tray)
                audio_tray->ReturnFocus();
        };
        audio_flyout = std::make_unique<Flyout>(*brightness, lighting.get(), audio.get(), std::move(on), Flyout::Kind::Audio);
    }
    audio_glyph = AudioGlyph();
    audio_bar = AudioBar();
    audio_tray->Show(AudioTooltip());
    /* With the flyout closed only Windows' notifications move the icon, and where Windows' audio
     * service restarted they stop without a word: a check now and then finds that and reads the
     * devices again (see Service::Check) */
    SetCoalescableTimer(window, kTimerAudioCheck, kAudioCheckMs, nullptr, kAudioCheckMs / 4);
}

/* Audio moves to a notification icon of its own: the Lightswitch flyout closes (it loses its
 * Audio tab), the audio icon appears and its flyout opens at it, to show where audio went. Or
 * back: the audio icon and its flyout go, and the Lightswitch flyout opens on the Audio tab. */
void Controller::MoveAudio(bool to_own_icon)
{
    settings::SetAudioTray(to_own_icon);
    hdrlog::Write("Audio: %s", to_own_icon ? "moved to its own notification icon" : "moved back into the flyout");
    if (to_own_icon) {
        if (flyout) {
            flyout->Hide();
            flyout->SetAudioTab(false);
        }
        BuildAudioIcon();
        /* Only while Windows keeps the new icon under the ^ arrow does it need saying where it is
         * (queued, not dropped, when Windows can't show it now: Do Not Disturb, a full-screen
         * game). On the taskbar the flyout opening at the icon says it, and the balloon would
         * cover that flyout. */
        if (!audio_tray->Bounds())
            audio_tray->Notify(T(L"Audio has its own icon"), // lang: the title of a notification; max 60
                               T(L"Audio now has its own notification icon. Windows put it under the ^ arrow. "
                                 L"Drag it onto the taskbar to keep it in view."), // lang: max 250
                               NIIF_INFO, true);
        // At the icon, or at the pointer while the icon is under the ^ arrow
        OpenAudioFlyout();
        if (audio_flyout)
            audio_flyout->IgnoreClicksFor(GetDoubleClickTime());
        return;
    }
    if (wheel_icon == Icon::Audio)
        StopWheel();
    audio_flyout.reset();
    if (audio_tray) {
        KillTimer(window, kTimerAudioCheck);
        audio_tray->Hide();
        audio_tray.reset();
    }
    if (flyout) {
        flyout->SetAudioTab(true);
        flyout->SetTab(Flyout::kAudioTab);
        OpenFlyout();
        flyout->IgnoreClicksFor(GetDoubleClickTime());
    }
}

void Controller::OpenAudioFlyout(std::optional<POINT> click)
{
    if (!audio_flyout || !audio_tray)
        return;
    HideFlyouts(audio_flyout.get());
    audio_flyout->Show(AnchorAt(*audio_tray, click));
    // The Audio page has just read the devices again: the icon matches it
    AudioIconFollows();
}

/// The audio icon's right-click menu: back into Lightswitch, Windows' own sound pages, Quit
void Controller::AudioIconMenu(POINT at)
{
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    AppendMenuW(menu, MF_STRING, CMD_AUDIO_TRAY, T(L"&Back into Lightswitch")); // lang: the audio or lighting page goes back into the main window; menu audio icon; menu lighting icon
    AppendMenuW(menu, MF_STRING, CMD_SOUND_SETTINGS, T(L"&Sound settings…")); // lang: Windows' own page; menu audio icon
    AppendMenuW(menu, MF_STRING, CMD_VOLUME_MIXER, T(L"&Volume mixer…"));     // lang: Windows' own page; menu audio icon
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_QUIT, T(L"&Quit Lightswitch")); // lang: menu audio icon; menu lighting icon
    UINT chosen = 0;
    {
        modal::Scope menu_loop;
        chosen = Tray::Track(menu, window, at, Tray::Anchor::AtPoint);
    }
    DestroyMenu(menu);
    // Carried out later, as the main icon's menu does
    if (chosen)
        PostMessageW(window, WM_COMMAND, chosen, 0);
}

/// Windows reported a change in audio: the service takes it in, and what shows audio follows
void Controller::AudioChanged()
{
    if (!audio)
        return;
    /* A volume or mute change alone (keys, another mixer, the flyout's own slider) is not laid
     * out again, since doing that for every step of a dragged slider would make the drag stutter.
     * A page on screen is only drawn again: the new values are in the service already, so its own
     * reads about 30 times a second see no change and would not redraw it. */
    unsigned bits = audio->Update();
    AudioRetryFollows();
    if (bits & (audio::kDevices | audio::kHeadset))
        SceneDevicesChanged();
    if (bits & (audio::kDevices | audio::kHeadset)) {
        AudioShown();
        return;
    }
    if (flyout)
        flyout->OnAudioLevels();
    if (audio_flyout)
        audio_flyout->OnAudioLevels();
    AudioIconFollows();
}

/// The flyouts and the audio icon show the audio service's state as it is now
void Controller::AudioShown()
{
    if (flyout)
        flyout->OnAudioChanged();
    if (audio_flyout)
        audio_flyout->OnAudioChanged();
    AudioIconFollows();
}

/// The audio icon's glyph and tooltip, as the default output now is (each sent to the shell only
/// when it changed)
void Controller::AudioIconFollows()
{
    MicsFollow();
    MicIndicatorFollows();
    if (!audio_tray)
        return;
    wchar_t glyph = AudioGlyph();
    int bar = AudioBar();
    if (glyph != audio_glyph || bar != audio_bar) {
        audio_glyph = glyph;
        audio_bar = bar;
        audio_tray->RefreshGlyph();
    }
    audio_tray->SetTooltip(AudioTooltip());
}

/// Windows' own volume glyphs: the speaker with no, one, two or three waves by level, crossed out
/// when muted or when there is no output device
wchar_t Controller::AudioGlyph() const
{
    const audio::Device* output = audio ? audio->Default(audio::Flow::Output) : nullptr;
    if (!output || output->muted)
        return 0xE74F;
    if (!output->has_volume)
        return 0xE995;
    if (output->volume <= 0)
        return 0xE992;
    if (output->volume <= 33)
        return 0xE993;
    if (output->volume <= 66)
        return 0xE994;
    return 0xE995;
}

/// The volume the audio icon's bar shows: the default output's, 0 while muted or where there is
/// none to read
int Controller::AudioBar() const
{
    const audio::Device* output = audio ? audio->Default(audio::Flow::Output) : nullptr;
    if (!output || output->muted || !output->has_volume)
        return 0;
    return std::clamp(output->volume, 0, 100);
}

/// "Speakers (Realtek(R) Audio): 64%", within the 127 characters a tooltip can hold (the device's
/// name is shortened, never the volume)
std::wstring Controller::AudioTooltip() const
{
    const audio::Device* output = audio ? audio->Default(audio::Flow::Output) : nullptr;
    if (!output)
        return T(L"No output device"); // lang: for sound
    // Nova Lite's headset: its battery too
    std::optional<std::wstring> battery;
    bool charging = false;
    if (output->nova_lite)
        if (auto h = audio->NovaHeadset(); h && h->station && h->on != false && h->battery) {
            battery = lang::Percent(*h->battery);
            charging = h->charging == true;
        }
    auto line = [&](const std::wstring& name) {
        std::wstring text = output->muted ? lang::Fill(T(L"%1: muted"), { name }) // lang: %1 is a sound device
            : output->has_volume          ? lang::Fill(T(L"%1: %2"), { name, lang::Percent(output->volume) })
                                          : name;
        if (!battery)
            return text;
        return charging ? lang::Fill(T(L"%1, battery %2 (charging)"), { text, *battery }) // lang: after "Headset: 60%"; max 40
                        : lang::Fill(T(L"%1, battery %2"), { text, *battery });            // lang: after "Headset: 60%"; max 30
    };
    std::wstring name = output->full_name.empty() ? output->name : output->full_name;
    constexpr size_t kLimit = 127;
    if (size_t rest = line(L"").size(); name.size() + rest > kLimit)
        name = name.substr(0, rest < kLimit ? kLimit - rest - 1 : 0) + L"…";
    return line(name);
}

bool Controller::MicMuted() const
{
    const audio::Device* input = audio ? audio->Default(audio::Flow::Input, audio::Role::Audio) : nullptr;
    const audio::Device* calls = audio ? audio->Default(audio::Flow::Input, audio::Role::Communications) : nullptr;
    // (one whose mute can't be read isn't known to be muted)
    bool input_muted = input && input->has_volume && input->muted;
    bool calls_muted = calls && calls->has_volume && calls->muted;
    return mic_mute::ShownMuted(input ? &input_muted : nullptr, calls ? &calls_muted : nullptr);
}

/// The microphones in use, as the mute hotkey sees them
std::vector<mic_mute::Mic> Controller::Mics() const
{
    std::vector<mic_mute::Mic> mics;
    if (!audio)
        return mics;
    const audio::Device* input = audio->Default(audio::Flow::Input, audio::Role::Audio);
    const audio::Device* calls = audio->Default(audio::Flow::Input, audio::Role::Communications);
    for (const audio::Device& d : audio->Get().inputs)
        if (d.state == audio::State::Active)
            mics.push_back({ d.id, d.has_volume && d.muted, (input && input->id == d.id) || (calls && calls->id == d.id), d.has_volume });
    return mics;
}

/// A microphone that connects while the hotkey's mute holds is muted too, and that is said once
/// it is known for every one of them
void Controller::MicsFollow(bool waited)
{
    if (!audio || !audio->Get().available || !Drives())
        return;
    mic_mute::Held::Answer answer = mic_held.Look(Mics(), waited, audio->TakeLeft());
    if (!answer.mute.empty()) {
        for (const std::wstring& id : answer.mute)
            audio->SetMute(id, true);
        // (what counts is what Windows says after: one may take the call and stay on)
        audio->ReadMutes();
        size_t muted = 0;
        for (const mic_mute::Mic& m : Mics())
            if (std::find(answer.mute.begin(), answer.mute.end(), m.id) != answer.mute.end()) {
                bool ok = m.readable && m.muted;
                mic_held.Tried(m.id, ok);
                muted += ok ? 1 : 0;
            }
        if (muted)
            hdrlog::Write("Audio: %zu microphones muted that connected while muted with the hotkey", muted);
        mics_to_say |= muted > 0;
    }
    if (answer.given_up)
        hdrlog::Write("Audio: %zu microphones could not be muted with the others", answer.given_up);
    mics_to_say |= answer.given_up > 0;
    // (one that just connected may refuse, or not say, for a moment. A timer that runs is left
    // running: other changes meanwhile don't put it off.)
    const bool wait = !mic_held.pending.empty();
    if (wait && !mics_waiting)
        SetTimer(window, kTimerMics, kMicsRetryMs, nullptr);
    else if (!wait && mics_waiting)
        KillTimer(window, kTimerMics);
    mics_waiting = wait;
    KeepMicsMuted();
    if (!wait && std::exchange(mics_to_say, false) && mic_held.active) {
        size_t readable = 0, muted = 0, unreadable = 0;
        for (const mic_mute::Mic& m : Mics()) {
            (m.readable ? readable : unreadable)++;
            muted += m.readable && m.muted ? 1 : 0;
        }
        ShowNotice(mic_mute::Notice(true, readable, muted, unreadable));
    }
}

/// What the hotkey has muted is stored: it switches those on again after a restart too
void Controller::KeepMicsMuted()
{
    if (mic_held.own == mics_stored)
        return;
    mics_stored = mic_held.own;
    settings::SetMicsMuted({ mics_stored.begin(), mics_stored.end() });
}

void Controller::MicIndicatorFollows()
{
    bool muted = MicMuted();
    int light = settings::GetMicMuteLight();
    if (muted == mic_muted_shown && light == mic_light_shown)
        return;
    bool badge_changed = muted != mic_muted_shown;
    mic_muted_shown = muted;
    mic_light_shown = light;
    if (lighting) {
        std::optional<lighting::Group> group;
        if (muted && light == settings::mic_light_everything)
            group = lighting::Group::Count;
        // (Group::Smart has no number of its own here: it would be that of "everything")
        else if (muted && light > 0 && light < settings::mic_light_everything)
            group = lighting::Group(light - 1);
        lighting->SetAlert(group, 0xFF0000);
    }
    if (badge_changed && audio_tray)
        audio_tray->RefreshGlyph();
}

void Controller::ToggleMicMute()
{
    if (!audio)
        return;
    std::vector<std::wstring> active;
    size_t unreadable = 0, done = 0;
    auto look = [&] {
        active.clear();
        unreadable = 0;
        for (const audio::Device& d : audio->Get().inputs) {
            if (d.state != audio::State::Active)
                continue;
            if (!d.has_volume) {
                unreadable++;
                continue;
            }
            active.push_back(d.id);
        }
    };
    bool read_again = false;
    auto again = [&] {
        audio->Refresh();
        read_again = true;
        look();
    };
    // (as they are now: another program may have switched one on since)
    audio->ReadMutes();
    look();
    if (active.empty() || unreadable)
        again();
    const bool mute = mic_held.Mutes(Mics());
    std::vector<mic_mute::Mic> before = Mics();
    std::set<std::wstring> took;
    auto set = [&] {
        if (!mute)
            active = mic_held.ToUnmute(Mics());
        for (const std::wstring& id : active)
            if (audio->SetMute(id, mute))
                took.insert(id);
        // (a microphone may take the call and stay as it was: what counts is what Windows says after)
        audio->ReadMutes();
        for (const mic_mute::Mic& m : Mics())
            if (!m.readable || m.muted != mute)
                took.erase(m.id);
        done = size_t(std::count_if(active.begin(), active.end(), [&](const auto& id) { return took.count(id) != 0; }));
    };
    set();
    /* After Windows Audio has restarted (a driver update does that) every call fails until the
     * devices are read again: once more then, the same way */
    if (done < active.size() && !read_again) {
        again();
        for (const mic_mute::Mic& m : Mics())
            if (std::none_of(before.begin(), before.end(), [&](const auto& b) { return b.id == m.id; }))
                before.push_back(m); // (found only now)
        set();
    }
    hdrlog::Write("Hotkeys: microphone mute, %zu of %zu inputs now %s", done, active.size() + unreadable, mute ? "muted" : "on");
    mic_held.Pressed(mute, before, took);
    mics_to_say = false;
    KeepMicsMuted();
    // (Windows reports the change as well; the lights and the badge follow at once)
    MicIndicatorFollows();
    ShowNotice(mic_mute::Notice(mute, active.size(), done, unreadable));
    if (read_again)
        AudioShown();
}

remote::Answer Controller::SwitchMonitors(const char* origin, std::optional<bool> on)
{
    using monitor_switch::Offer;
    if (!settings::GetMonitorSwitch())
        return remote::Answer::MonitorsSwitchedOff;
    // On is never lost: one that can't be done now is done as soon as it can
    if (on.value_or(monitors.Now() == Offer::On) && monitors.OffByUs()) {
        monitors.Back(origin);
        MonitorsFollow();
        return remote::Answer::Done;
    }
    if (monitors.Busy())
        return remote::Answer::Refused;
    monitors.Look();
    const bool to = on.value_or(monitors.Now() == Offer::On);
    if (to != (monitors.Now() == Offer::On) && monitors.Now() != Offer::Nothing) {
        MonitorsFollow();
        return remote::Answer::Done; // (they are that way already)
    }
    if (monitors.Begin(to, origin)) {
        MonitorsFollow();
        return remote::Answer::Done;
    }
    MonitorsFollow();
    return monitors.OutOfReach() ? remote::Answer::NoMonitor : remote::Answer::NoVirtualDisplay;
}

void Controller::MonitorsSwitched(WPARAM wparam, LPARAM lparam)
{
    const auto was = monitors.Finish(wparam, lparam);
    MonitorsFollow();
    if (!was.fresh)
        return;
    if (!was.done)
        ShowNotice(was.on ? T(L"No monitor came on. It may be off at its own button, or not connected.") : T(L"Windows didn't switch the monitors off"));
    else if (!was.on && !settings::GetMonitorsUnasked())
        AskMonitorsStayOff();
}

/** On the virtual display, the only one now: whoever sees this can answer. Someone in front of the
 * dark monitors can't, and gets them back. */
void Controller::AskMonitorsStayOff()
{
    if (asking_monitors)
        return;
    constexpr int kSeconds = 15;
    enum { kStay = 1, kBack, kUnasked };
    info_window::Page page;
    page.heading = T(L"The monitors are off");
    page.text = lang::Fill(T(L"Keep them off? Without an answer they come back on in %1 seconds, in case nobody can see this."), { std::to_wstring(kSeconds) });
    page.percent = 100;
    page.small_print = T(L"They also come back on when this display goes, when Lightswitch quits and when the PC restarts.");
    page.choices = { { kUnasked, T(L"Don't ask again"), false } };
    page.buttons = { { kStay, T(L"Keep them off") }, { kBack, T(L"Turn them on") } };
    page.enter = page.closes = kBack;
    info_window::Window ask;
    if (!ask.Create(T(L"Lightswitch — Monitors"), 400)) {
        monitors.Back("the question that couldn't be asked");
        MonitorsFollow();
        return;
    }
    bool stay = false;
    const ULONGLONG began = GetTickCount64();
    ask.on_press = [&](int id) {
        if (id == kUnasked)
            return false;
        stay = id == kStay;
        if (stay && ask.Ticked(kUnasked))
            settings::SetMonitorsUnasked(true);
        return true;
    };
    ask.on_message = [&](UINT message, WPARAM, LPARAM) {
        if (message != WM_TIMER)
            return false;
        const int gone = int(std::min<ULONGLONG>(GetTickCount64() - began, kSeconds * 1000ull));
        ask.SetProgress(100 - gone / (kSeconds * 10), page.text);
        return gone >= kSeconds * 1000 || !monitors.OffByUs(); // (on again meanwhile: nothing left to ask)
    };
    ask.Set(page);
    SetTimer(ask.Handle(), 1, 250, nullptr);
    asking_monitors = true;
    ask.Run();
    asking_monitors = false;
    if (stay)
        hdrlog::Write("Monitors: they stay off (answered)");
    else {
        monitors.Back("the question whether they stay off, not answered with yes");
        MonitorsFollow();
    }
}

/// What Windows refused before may work now
void Controller::MonitorsAgain()
{
    if (!monitors.OffByUs())
        return;
    monitors.Again();
    MonitorsFollow();
}

void Controller::MonitorsFollow()
{
    // (experimental: without the option no display is asked, and no timer runs for it, but for monitors that
    // are still off: they come on first)
    if (!settings::GetMonitorSwitch()) {
        if (flyout)
            flyout->SetMonitors(false, true, false);
        if (monitors.OffByUs() && Drives())
            SetTimer(window, kTimerMonitors, monitors.Tries() >= 12 ? 60000 : 1500, nullptr);
        return;
    }
    monitors.Look();
    if (flyout)
        flyout->SetMonitors(monitors.Now() != monitor_switch::Offer::Nothing || monitors.OutOfReach(),
                            monitors.Now() == monitor_switch::Offer::Off, monitors.Busy(), monitors.OutOfReach());
    // (off, they are looked after: closely at first, and once a minute when nothing has helped for a while.
    // Not while somebody else is in front of the PC: see TakeBack)
    if (monitors.OffByUs() && Drives())
        SetTimer(window, kTimerMonitors, monitors.Tries() >= 12 ? 60000 : monitors.BackWanted() ? 1500 : 5000, nullptr);
}

void Controller::ShowNotice(const std::wstring& text, Tray* icon)
{
    if (!icon)
        icon = audio_tray && audio_tray->Visible() ? audio_tray.get() : &tray;
    std::optional<RECT> at = icon->Bounds();
    if (!at) {
        // Under the ^ arrow, where Windows 11 puts every new icon: by the clock's end of the
        // main taskbar instead, so that the hotkey never works without a word
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
        at = TrayTip::ByTheClock(mi.rcWork, mi.rcMonitor);
    }
    if (!notice_tip)
        notice_tip = std::make_unique<TrayTip>(window);
    notice_tip->Hide(); // (placed again, by the icon as it is now)
    notice_tip->Show(text, *at, icon->DarkTaskbar());
    SetTimer(window, kTimerNotice, 1500, nullptr);
}

/// A middle click on the audio icon: the default output's mute, on or off
void Controller::ToggleOutputMute()
{
    const audio::Device* output = audio ? audio->Default(audio::Flow::Output) : nullptr;
    if (!output)
        return;
    // (Windows reports the change too; the icon follows at once where the service has it already)
    std::wstring id = output->id;
    if (audio->SetMute(id, !output->muted))
        AudioShown();
}

//---------------------------------------------------------------------------------------------
// Lighting's own notification icon

/// The lighting icon and its flyout, made and shown (at the start with the setting on, or when
/// lighting moves to its own icon)
void Controller::BuildLightingIcon()
{
    if (!lighting)
        return;
    if (!lighting_tray) {
        // The Lighting tab's glyph, faint while the lighting is switched off
        auto draw = [this](UINT, int width, int height, bool light) {
            return tray_glyph::FromFont(kLightingGlyph, width, height, light, 0, -1, LightingAlpha());
        };
        lighting_tray = std::make_unique<Tray>(Tray::Wiring { window, kMsgLightingTrayIcon, kTimerLightingTrayRetry },
                                               kLightingIconNumber, std::move(draw));
    }
    if (!lighting_flyout) {
        Flyout::Callbacks on = FlyoutCallbacks();
        on.return_focus = [this] {
            if (lighting_tray)
                lighting_tray->ReturnFocus();
        };
        lighting_flyout = std::make_unique<Flyout>(*brightness, lighting.get(), nullptr, std::move(on), Flyout::Kind::Lighting);
        lighting_flyout->SetSeen(pc.Seen());
    }
    lighting_icon_state = LightingAlpha();
    lighting_tray->Show(LightingTooltip());
}

/* Lighting moves to a notification icon of its own, or back, as audio does (MoveAudio) */
void Controller::MoveLighting(bool to_own_icon)
{
    if (!lighting)
        return;
    settings::SetLightingTray(to_own_icon);
    hdrlog::Write("Lighting: %s", to_own_icon ? "moved to its own notification icon" : "moved back into the flyout");
    if (to_own_icon) {
        if (flyout) {
            flyout->Hide();
            flyout->SetLightingTab(false);
        }
        BuildLightingIcon();
        if (!lighting_tray->Bounds())
            lighting_tray->Notify(T(L"Lighting has its own icon"), // lang: the title of a notification; max 60
                                  T(L"Lighting now has its own notification icon. Windows put it under the ^ arrow. "
                                    L"Drag it onto the taskbar to keep it in view."), // lang: max 250
                                  NIIF_INFO, true);
        OpenLightingFlyout();
        if (lighting_flyout)
            lighting_flyout->IgnoreClicksFor(GetDoubleClickTime());
        return;
    }
    lighting_flyout.reset();
    if (lighting_tray) {
        if (wheel_icon == Icon::Lighting)
            StopWheel();
        lighting_tray->Hide();
        lighting_tray.reset();
    }
    if (flyout) {
        flyout->SetLightingTab(true);
        flyout->SetTab(Flyout::kLightingTab);
        OpenFlyout();
        flyout->IgnoreClicksFor(GetDoubleClickTime());
    }
}

void Controller::OpenLightingFlyout(std::optional<POINT> click)
{
    if (!lighting_flyout || !lighting_tray)
        return;
    HideFlyouts(lighting_flyout.get());
    lighting_flyout->Show(AnchorAt(*lighting_tray, click));
}

/// The lighting icon's right-click menu: back into Lightswitch, Lighting setup, Quit
void Controller::LightingIconMenu(POINT at)
{
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    AppendMenuW(menu, MF_STRING, CMD_LIGHTING_TRAY, T(L"&Back into Lightswitch"));
    AppendMenuW(menu, MF_STRING, CMD_LIGHTING_SETUP, T(L"Lighting &setup…")); // lang: opens a window; menu lighting icon
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_QUIT, T(L"&Quit Lightswitch"));
    UINT chosen = 0;
    {
        modal::Scope menu_loop;
        chosen = Tray::Track(menu, window, at, Tray::Anchor::AtPoint);
    }
    DestroyMenu(menu);
    if (chosen)
        PostMessageW(window, WM_COMMAND, chosen, 0);
}

/// What shows the lighting follows a change made here (the flyouts, and the lighting icon)
void Controller::LightingShown()
{
    if (flyout)
        flyout->OnLightingChanged();
    if (lighting_flyout)
        lighting_flyout->OnLightingChanged();
    LightingIconFollows();
}

void Controller::LightingIconFollows()
{
    if (!lighting_tray || !lighting)
        return;
    int state = LightingAlpha();
    if (state != lighting_icon_state) {
        lighting_icon_state = state;
        lighting_tray->RefreshGlyph();
    }
    lighting_tray->SetTooltip(LightingTooltip());
}

/// How bright the bulb is drawn: as bright as the lighting (faint at 0%, full at 100%), and
/// fainter still while the lighting is switched off
int Controller::LightingAlpha() const
{
    if (!lighting)
        return 255;
    if (!lighting->GetMaster())
        return 55;
    return tray_glyph::LevelAlpha(lighting->GetLook().brightness);
}

/// "Lighting: on, 80%" or "Lighting: off"
std::wstring Controller::LightingTooltip() const
{
    if (!lighting)
        return T(L"Lighting");
    if (!lighting->GetMaster())
        return T(L"Lighting: off");
    return lang::Fill(T(L"Lighting: on, %1"), { lang::Percent(lighting->GetLook().brightness) }); // lang: %1 is its brightness, "80%"
}

//---------------------------------------------------------------------------------------------
// Menus and commands

void Controller::PcChanged()
{
    using availability::Feature;
    pc.Note(Feature::Hdr, hdr.Current() != hdrctl::State::Unavailable);
    if (lighting) {
        const auto status = lighting->GetStatus();
        pc.Note(Feature::Lights, !status.devices.empty() || status.openrgb_installed);
        // (on USB now, switched off or not, or on its way back after a short drop: the flyout's
        // Screen tab is there just as long)
        pc.Note(Feature::Screen, status.ScreenShown());
        pc.Note(Feature::Razer, status.razer_present);
    }
    if (brightness)
        pc.Note(Feature::SeveralDisplays, brightness->GetState().size() > 1);
    for (Flyout* f : { flyout.get(), lighting_flyout.get() })
        if (f)
            f->SetSeen(pc.Seen());
}

menus::Shape Controller::MenuShape()
{
    PcChanged();
    menus::Shape shape;
    shape.hdr = pc.Of(availability::Hdr);
    shape.lights = pc.Of(availability::Lights);
    shape.screen = pc.Of(availability::Screen);
    shape.displays = pc.Of(availability::SeveralDisplays);
    MonitorsFollow();
    shape.monitors = settings::GetMonitorSwitch() && monitors.Now() != monitor_switch::Offer::Nothing && !monitors.Busy();
    shape.monitors_off = monitors.Now() == monitor_switch::Offer::On;
    shape.hdr_on = hdr.Current() == hdrctl::State::On;
    shape.hdr_switching = hdr.Switching();
    shape.night_light = nightlight::IsSupported();
    shape.lighting = lighting != nullptr;
    shape.audio_has_icon = settings::GetAudioTray();
    shape.lighting_has_icon = settings::GetLightingTray();
    const auto helper = settings::SensorHelperAvailability();
    shape.sensors_missing = helper != settings::SensorHelper::Available;
    shape.sensors_untrusted = helper == settings::SensorHelper::Untrusted;
    shape.sensors_on = settings::MemorySensorsInstalled();
    shape.helper_busy = sensor_helper_busy;
    shape.fans = settings::GetFanControl().unlocked;
    return shape;
}

/// The scale of the display a menu opens on
static UINT DpiAt(POINT at)
{
    UINT x = 96, y = 96;
    GetDpiForMonitor(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &x, &y);
    return x;
}

void Controller::TrayMenu(HWND owner, POINT at, Tray::Anchor anchor)
{
    const menus::Shape shape = MenuShape();
    // "Scenes" (the saved lighting set-ups and the ready ones), made fresh each time
    HMENU scenes = lighting && shape.lights != availability::State::Never ? presets_ui::BuildMenu(*lighting, DpiAt(at)) : nullptr;
    HMENU menu = menus::ForIcon(tray.Menu(), shape, scenes);
    if (!menu)
        return;
    UINT chosen = 0;
    {
        modal::Scope menu_loop;
        chosen = Tray::Track(menu, owner, at, anchor);
    }
    DestroyMenu(menu);
    // Carried out later: the owner may be the flyout, which some commands destroy
    if (chosen)
        PostMessageW(window, WM_COMMAND, chosen, 0);
}

/* The flyout's settings button: the settings windows and switches, and help. Nothing in it is a
 * way back to what the flyout shows already (HDR, the Lighting page, scenes); those stay in the
 * icon's right-click menu, whose Settings and Help submenus hold the same items. */
void Controller::SettingsMenu(HWND owner, POINT at)
{
    HMENU menu = menus::ForButton(tray.Menu(), MenuShape());
    if (!menu)
        return;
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
    HMENU menu = presets_ui::BuildMenu(*lighting, DpiAt(at));
    UINT chosen = 0;
    {
        modal::Scope menu_loop;
        chosen = Tray::Track(menu, owner, at, Tray::Anchor::BelowPoint);
    }
    DestroyMenu(menu);
    if (chosen)
        PostMessageW(window, WM_COMMAND, chosen, 0);
}

/// Another language: the flyouts, the menu and the tooltips are made again in it. (The windows
/// without a loop of their own are closed, but for Key colors, which may hold changes: it goes on
/// in the new language.)
void Controller::LanguageChanged()
{
    // Never while a menu or dialog, one of the flyout's own perhaps, has its loop on the stack
    if (modal::Active()) {
        SetTimer(window, kTimerLanguage, 250, nullptr);
        return;
    }
    KillTimer(window, kTimerLanguage);
    bool was_open = flyout && flyout->IsVisible();
    HideFlyouts();
    lighting_setup::Close();
    smart_lights_window::Close();
    key_colors_window::LanguageChanged();
    EndWheelTip();
    tray.ReloadMenu();
    int tab = flyout ? flyout->GetTab() : 0;
    flyout.reset();
    BuildFlyout();
    flyout->SetTab(tab);
    RefreshTooltip();
    if (audio_flyout) {
        audio_flyout.reset();
        BuildAudioIcon();
        audio_tray->SetTooltip(AudioTooltip());
    }
    if (lighting_flyout) {
        lighting_flyout.reset();
        BuildLightingIcon();
        lighting_tray->SetTooltip(LightingTooltip());
    }
    if (was_open)
        OpenFlyout();
}

void Controller::Command(UINT id)
{
    if (lang_menu::Chosen(id)) {
        LanguageChanged();
        return;
    }
    if (id >= CMD_MIC_LIGHT_BASE && id <= CMD_MIC_LIGHT_LAST) {
        settings::SetMicMuteLight(int(id - CMD_MIC_LIGHT_BASE));
        MicIndicatorFollows();
        return;
    }
    if (id >= presets_ui::first_id && id <= presets_ui::last_id) {
        if (!lighting)
            return;
        // A preset changes what the Lighting page shows; naming one opens a small dialog
        if (presets_ui::OpensDialog(id))
            HideFlyouts();
        presets_ui::Handle(id, window, *lighting, [this] { scenes_by_time.RulesChanged(); },
                           [this](const std::wstring& text) { Balloon(text); });
        LightingShown();
        lighting_setup::Refresh();
        key_colors_window::Refresh();
        return;
    }
    // Everything that opens a window of its own closes the flyouts first
    auto hide_flyout = [this] { HideFlyouts(); };
    if (id >= CMD_MISSING_HDR && id <= CMD_MISSING_DISPLAYS) {
        hide_flyout();
        for (const menus::Missing& m : menus::NotAvailable(MenuShape()))
            if (m.command == id) {
                using Buttons = std::vector<info_window::Page::Button>;
                const int answer = info_window::Ask(window, app_ids::product, T(L"Not available on this PC") + (L"\n\n" + m.detail),
                                                    m.forget ? Buttons { { IDYES, T(L"&Yes") }, { IDNO, T(L"&No") } } : Buttons { { IDNO, T(L"Close") } }, IDNO, IDNO);
                if (m.forget && answer == IDYES) {
                    PcChanged(); // (it may have come back while the question was open: then it stays)
                    pc.Forget(m.forget);
                    PcChanged();
                }
            }
        return;
    }
    switch (id) {
    case CMD_HDR:
        ToggleHdr("the menu");
        break;
    case CMD_MONITORS:
        hide_flyout();
        SwitchMonitors("the menu or the flyout");
        break;
    case CMD_SIGN_IN_START:
        settings::SetStartAtSignIn(!settings::StartsAtSignIn());
        break;
    case CMD_MEMORY_TEMPS:
        MemoryTemperaturesClicked();
        break;
    case CMD_FANS_BOARD:
    case CMD_FANS_QUIETER:
    case CMD_FANS_COOLER:
        FansClicked(int(id - CMD_FANS_BOARD));
        break;
    case CMD_AUDIO_REMEMBER: {
        // Switched on, the defaults in use now are the ones chosen
        bool on = !settings::GetAudioRemember();
        settings::SetAudioRemember(on);
        if (audio)
            audio->Remember(on, true);
        break;
    }
    case CMD_AUTO_DARK:
        settings::SetAutoDark(!settings::GetAutoDark());
        AwayChanged();
        break;
    case CMD_EXPERIMENTAL_MONITORS: {
        const bool on = !settings::GetMonitorSwitch();
        if (!on)
            monitors.PutBack(0); // (off now, there would be no switch left to turn them on)
        settings::SetMonitorSwitch(on);
        hdrlog::Write("Monitors: the experimental switch is %s", on ? "there" : "gone");
        if (on)
            settings::SetMonitorsUnasked(false); // (it asks again)
        KillTimer(window, kTimerMonitors);
        MonitorsFollow(); // (which goes on until they are)
        hotkeys::RegisterAgain();
        break;
    }
    case CMD_MONITOR_DARK:
        settings::SetMonitorDark(!settings::GetMonitorDark());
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
        if (lighting) {
            // The audio devices a rule can pick: those Windows lists now, working or not
            scene_times::AudioDevices devices;
            if (audio) {
                for (const auto& d : audio->Get().outputs)
                    devices.outputs.emplace_back(d.id, DeviceRowName(d, audio->Get().outputs));
                for (const auto& d : audio->Get().inputs)
                    devices.inputs.emplace_back(d.id, DeviceRowName(d, audio->Get().inputs));
            }
            scene_times::Show(window, *lighting, devices, [this] { scenes_by_time.RulesChanged(); },
                              pc.Of(availability::Lights) != availability::State::Never);
        }
        break;
    case CMD_LIGHTING_SETUP:
        hide_flyout();
        if (lighting)
            lighting_setup::Show(*lighting, pc.Seen());
        break;
    case CMD_SMART_LIGHTS:
        hide_flyout();
        if (lighting)
            smart_lights_window::Show(*lighting);
        break;
    case CMD_ZONE_SETUP:
        hide_flyout();
        if (lighting) {
            lighting_setup::Show(*lighting, pc.Seen());
            lighting_setup::SelectZone(setup_zone, setup_split);
        }
        break;
    case CMD_KEY_COLORS:
        hide_flyout();
        if (lighting)
            key_colors_window::Show(*lighting, key_colors_zone);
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
    // Only on this click, or once a week while "Tell me about new versions" is on, is GitHub asked
    case CMD_WEB_RELEASES:
        hide_flyout();
        // (a portable copy that was updated has started its new self, which waits for this one)
        if (update_window::Show([this] { new_versions.SettingChanged(); }))
            Quit();
        break;
    case CMD_TELL_VERSIONS:
        settings::SetTellVersions(!settings::GetTellVersions());
        new_versions.SettingChanged();
        break;
    case CMD_WEB_GUIDE:
        hide_flyout();
        if (!shell_run::OpenAsUser(app_ids::web_guide))
            hdrlog::Write("Menu: the browser couldn't be opened");
        break;
    case CMD_ABOUT:
        hide_flyout();
        about::Show(window);
        break;
    case CMD_GUIDE: {
        hide_flyout();
        bool first_time = !settings::GetGuideShown();
        settings::SetGuideShown();
        bool told = settings::GetTellVersions();
        first_run::Choice chosen;
        {
            modal::Scope guide_loop;
            chosen = first_run::Show(window, first_time, pc.Of(availability::Hdr) != availability::State::Never);
        }
        if (settings::GetTellVersions() != told)
            new_versions.SettingChanged();
        if (chosen == first_run::Choice::OpenFlyout)
            OpenFlyout();
        else if (chosen == first_run::Choice::ChooseLights && lighting)
            lighting_setup::Show(*lighting, pc.Seen());
        break;
    }
    case CMD_HOTKEYS: {
        hide_flyout();
        const auto saved = lighting ? lighting->ListPresets() : std::vector<std::wstring>();
        hotkeys::Show(window, pc.Seen(), lighting ? &saved : nullptr);
        MicIndicatorFollows(); // (a mute hotkey set or taken away: see GetMicMuteLight)
        break;
    }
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
        if (lighting_flyout) {
            OpenLightingFlyout();
        } else if (flyout) {
            flyout->SetTab(Flyout::kLightingTab);
            OpenFlyout();
        }
        break;
    case CMD_AUDIO_PAGE:
        if (audio_flyout) {
            OpenAudioFlyout();
        } else if (flyout) {
            flyout->SetTab(Flyout::kAudioTab);
            OpenFlyout();
        }
        break;
    case CMD_AUDIO_TRAY:
        // One of the flyouts goes: never while a menu or dialog (one of its own, perhaps) has its
        // loop on the stack, so a moment later then
        if (modal::Active())
            SetTimer(window, kTimerAudioMove, 250, nullptr);
        else
            MoveAudio(!settings::GetAudioTray());
        break;
    case CMD_LIGHTING_TRAY:
        if (modal::Active())
            SetTimer(window, kTimerLightingMove, 250, nullptr);
        else
            MoveLighting(!settings::GetLightingTray());
        break;
    case CMD_SOUND_SETTINGS:
        hide_flyout();
        audio::OpenSoundSettings();
        break;
    case CMD_VOLUME_MIXER:
        hide_flyout();
        audio::OpenVolumeMixer();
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
    // The icons go at once; the devices are handed back within 6 s (see EndProcessAfter)
    tray.Hide();
    if (audio_tray)
        audio_tray->Hide();
    if (lighting_tray)
        lighting_tray->Hide();
    EndProcessAfter(6000, "Quit");
    monitors.PutBack(3000);
    DestroyWindow(window);
}

/// A global shortcut: what the menu or the flyout would do, and what shows the lighting catches up
void Controller::HotkeyPressed(hotkeys::Action action)
{
    using hotkeys::Action;
    if (action == Action::MicMute) {
        ToggleMicMute();
        return;
    }
    if (action == Action::MonitorsOnOff) {
        hdrlog::Write("Hotkeys: %s", hotkeys::LogName(action));
        const remote::Answer answer = SwitchMonitors("the hotkey");
        if (answer == remote::Answer::NoMonitor)
            ShowNotice(T(L"The monitors are off at their own buttons, or not connected. Only their buttons can turn them on."));
        else if (answer == remote::Answer::NoVirtualDisplay)
            ShowNotice(T(L"The monitors can only be switched while a virtual display is used, by a remote desktop program for example"));
        return;
    }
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
    {
        // (with none saved, through the ready-made ones)
        const auto result = hotkeys::StepScene(*lighting, action == Action::NextScene ? 1 : -1);
        if (result == lighting::SceneResult::Failed)
            return;
        TellScene(result);
        hdrlog::Write("Hotkeys: %s", hotkeys::LogName(action));
        break;
    }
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
    LightingShown();
    lighting_setup::Refresh();
    key_colors_window::Refresh();
}

/// A scene that came on by a hotkey: which one it is (several may look alike), or why nothing is lit
void Controller::TellScene(lighting::SceneResult result)
{
    if (std::wstring text = presets_ui::NoticeFor(result, *lighting); !text.empty()) {
        Balloon(text);
        return;
    }
    const std::wstring scene = lighting->LastPreset();
    const auto ready = lighting::ready_scenes::Find(scene);
    ShowNotice(ready ? ready->name : scene, lighting_tray && lighting_tray->Visible() ? lighting_tray.get() : &tray);
}

/// The shortcut of one scene
void Controller::SceneHotkeyPressed(const std::wstring& stored)
{
    if (!lighting)
        return;
    const std::wstring scene = lighting::ready_scenes::Resolve(lighting->ListPresets(), stored);
    if (scene.empty()) {
        // (deleted by an earlier version, which doesn't know of its shortcut)
        hdrlog::Write("Hotkeys: a scene that is gone; its shortcut is free now");
        hotkeys::SceneDeleted(stored);
        return;
    }
    const auto result = lighting->ApplyPreset(scene);
    if (result == lighting::SceneResult::Failed)
        return;
    TellScene(result);
    hdrlog::Write("Hotkeys: a scene's own shortcut");
    LightingShown();
    lighting_setup::Refresh();
    key_colors_window::Refresh();
}

/// Scenes by time: a rule that has come into force is applied, and what shows the lighting catches up
void Controller::SceneTimeCheck()
{
    if (!lighting || !Drives() || !scenes_by_time.Check(*lighting, audio.get()))
        return;
    SceneApplied();
}

void Controller::SceneApplied()
{
    AudioShown();
    LightingShown();
    lighting_setup::Refresh();
    key_colors_window::Refresh();
}

/// Scenes on events: an audio device that has become usable since the last look sets off its rules
void Controller::SceneDevicesChanged()
{
    std::set<std::wstring> now;
    for (const auto* list : { &audio->Get().outputs, &audio->Get().inputs })
        for (const auto& d : *list)
            if (d.state == audio::State::Active)
                now.insert(d.id);
    // (the first look only learns what is there; Windows Audio not answering is no look)
    if (!audio->Get().available)
        return;
    std::vector<std::wstring> arrived = scene_devices.Look(
        now, [this](const std::wstring& id) { return audio->SwitchedOff(id); },
        [this](const std::wstring& id) { return audio->NotSeenOn(id); });
    bool applied = false;
    for (const auto& id : arrived)
        if (lighting && Drives())
            applied |= scenes_by_time.Happened(scene_times::Trigger::DeviceConnects, id, *lighting, audio.get());
    if (applied)
        SceneApplied();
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
    AskHelper(helper, turn_on ? L"install" : L"uninstall", kMsgSensorHelper, turn_on ? 1 : 0);
}

/// Runs the helper with one of its fixed words behind Windows' prompt, and posts `message` when it has ended:
/// `what`, 2 when it gave the exit code in lParam, 4 when it was started
void Controller::AskHelper(const std::wstring& helper, const wchar_t* verb, UINT message, WPARAM what)
{
    wchar_t system32[MAX_PATH] = {};
    UINT length = GetSystemDirectoryW(system32, MAX_PATH);
    std::wstring work_dir = length && length < MAX_PATH ? std::wstring(system32, length) : std::wstring();
    HWND reply_to = window;
    std::thread([reply_to, helper, work_dir, verb, message, what] {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch sensor helper prompt");
        unsigned long exit_code = ~0ul, start_error = 0;
        bool ended = shell_run::RunElevated(helper, verb, work_dir, true, true, 60000, &exit_code, &start_error);
        // 2: it ended and gave its exit code; 4: it was started (the prompt was answered yes)
        bool started = ended || start_error == 0;
        PostMessageW(reply_to, message, what | (ended ? 2 : 0) | (started ? 4 : 0), LPARAM(exit_code));
    }).detach();
}

/// Who runs the fans: the helper's word for it, which it keeps itself (common/FanSettings.h)
void Controller::FansClicked(int profile)
{
    std::wstring problem, helper;
    if (sensor_helper_busy || !settings::GetFanControl().unlocked
        || settings::SensorHelperAvailability(&problem, &helper) != settings::SensorHelper::Available) {
        if (!problem.empty())
            hdrlog::Write("Fans: the helper isn't used (%ls)", problem.c_str());
        return;
    }
    static const wchar_t* const verbs[] = { fansettings::verb_board, fansettings::verb_quieter, fansettings::verb_cooler };
    sensor_helper_busy = true;
    hdrlog::Write("Fans: asking for administrator rights for %ls", verbs[profile]);
    AskHelper(helper, verbs[profile], kMsgFans, WPARAM(profile) << 3);
}

void Controller::FansDone(int profile, bool started, unsigned long exit_code)
{
    sensor_helper_busy = false;
    hdrlog::Write("Fans: the helper's %s ended with %lu", profile == 0 ? "fans-board" : profile == 1 ? "fans-quieter" : "fans-cooler", exit_code);
    if (exit_code == 0) {
        Balloon(profile == 0 ? T(L"The board runs its fans again.") // lang: max 250
                             : T(L"Lightswitch runs the fans from now on, by the CPU's temperature. The pump stays with the board.")); // lang: max 250
        return;
    }
    // (the chip didn't answer while they were given back: only that calls for doing something)
    const wchar_t* text = exit_code == 14 ? T(L"The fans may still run at the speed Lightswitch set. Restart the PC to give them back to the board.") // lang: max 250
        : exit_code == 13                 ? T(L"Switch on Memory temperatures and CPU fan first, then choose again.") // lang: max 250
        : exit_code == 11                 ? T(L"The board still runs the fans: none can be taken now. Close other programs that set fans, then choose again.") // lang: max 250
        : exit_code == 12                 ? T(L"The fans' service couldn't be changed. Choose again to retry.") // lang: max 250
        : exit_code == ~0ul && started    ? T(L"The sensor helper didn't finish within a minute. Check Case and CPU fans in the menu, then choose again.") // lang: max 250
        : exit_code == ~0ul               ? T(L"Nothing was changed. Administrator rights were not granted.") // lang: max 250
                                          : T(L"The fans couldn't be changed. Check the diagnostics log for details."); // lang: max 250
    Balloon(text, NIIF_WARNING);
}

/// "Run the self-test": a second copy writes the report (the displays, the lighting devices
/// found, what is running) beside the log; it only reads. The report opens when it is done.
void Controller::SelfTestClicked()
{
    if (selftest_running)
        return;
    selftest_running = true;
    hdrlog::Write("Self-test: started from the menu");
    Balloon(T(L"The self-test is running. It only reads data and doesn't change any device. The report opens in about 30 seconds.")); // lang: max 250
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
        // (said on every PC: these are the only places that use them)
        // lang: max 250
        Balloon(now_on ? T(L"Memory temperatures and CPU fan are on. The Lian Li Universal Screen's stats page and the Heat effect "
                           L"(set to CPU) use them. The sensor helper also resets the screen's USB connection if it drops out.")
                       : T(L"Memory temperatures and CPU fan are off. The sensor helper and its scheduled task were removed.")); // lang: max 250
        return;
    }
    if (exit_code == ~0ul && started) {
        Balloon(wanted ? T(L"The sensor helper didn't finish within a minute. Memory temperatures and CPU fan may not have been "
                           L"switched on.") // lang: max 250
                       : T(L"The sensor helper didn't finish within a minute. Memory temperatures and CPU fan may not have been "
                           L"switched off."), // lang: max 250
                NIIF_WARNING);
        return;
    }
    // (the fans, which go back to the board with the helper and come back with it: FansDone's exit codes)
    if (exit_code == 12 || exit_code == 14) {
        FansDone(0, started, exit_code);
        return;
    }
    // (install: the setting could not be stored, and the task it had registered could not be removed)
    if (exit_code == 9) {
        Balloon(T(L"Memory temperatures and CPU fan couldn't be switched on. The setting couldn't be saved, and the sensor helper's "
                  L"scheduled task couldn't be removed. Choose it again to retry."), // lang: max 250
                NIIF_WARNING);
        return;
    }
    // (uninstall: the task is gone, but the setting that shows the tick could not be deleted)
    if (exit_code == 8 && !wanted) {
        Balloon(T(L"The sensor helper's task was removed, but its setting couldn't be deleted, so the menu still shows Memory "
                  L"temperatures and CPU fan as on. Choose it again to retry."), // lang: max 250
                NIIF_WARNING);
        return;
    }
    std::wstring reason = T(L"Administrator rights were not granted.");
    if (exit_code == 4)
        reason = T(L"The helper refused because non-administrators can change the program folder.");
    else if (exit_code == 5)
        reason = T(L"The Task Scheduler refused the change."); // lang: a part of Windows
    else if (exit_code == 8)
        reason = T(L"The setting couldn't be saved.");
    else if (exit_code == 0)
        reason = T(L"The setting didn't change.");
    else if (exit_code != ~0ul)
        reason = lang::Fill(T(L"The sensor helper exited with code %1."), { std::to_wstring(exit_code) });
    // lang: %1 is a sentence that says why
    Balloon(lang::Fill(now_on ? T(L"Memory temperatures and CPU fan are still on. %1") : T(L"Memory temperatures and CPU fan are still off. %1"),
                       { reason }),
            NIIF_WARNING);
}

void Controller::LookChanged()
{
    tray.FollowTaskbarLook();
    if (audio_tray)
        audio_tray->FollowTaskbarLook();
    if (lighting_tray)
        lighting_tray->FollowTaskbarLook();
    for (Flyout* f : { flyout.get(), audio_flyout.get(), lighting_flyout.get() })
        if (f)
            f->OnThemeChanged();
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
    // Every icon sees "TaskbarCreated" (each is added again), so each is asked
    bool for_icons = tray.Handles(message, wparam);
    if (audio_tray && audio_tray->Handles(message, wparam))
        for_icons = true;
    if (lighting_tray && lighting_tray->Handles(message, wparam))
        for_icons = true;
    if (for_icons)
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

    case WM_COPYDATA:
        // lsw asks for a scene, the lights or their brightness (it is let in by Windows only from
        // this program's integrity level or above, and checked: see RemoteControl.h)
        return remote::Carry(reinterpret_cast<HWND>(wparam), reinterpret_cast<const COPYDATASTRUCT*>(lparam), lighting.get(), [this] {
            // (posted: this message comes in the middle of whatever is waiting, a menu or a call to
            // Windows, and lsw waits for the answer)
            PostMessageW(window, kMsgLighting, 0, 0);
        }, [this](remote::Verb verb) {
            using remote::Verb;
            if (!settings::GetMonitorSwitch())
                return remote::Answer::MonitorsSwitchedOff;
            if (verb == Verb::MonitorsStatus) {
                monitors.Look();
                return monitors.OutOfReach()                           ? remote::Answer::NoMonitor
                    : monitors.Now() == monitor_switch::Offer::Nothing ? remote::Answer::NoVirtualDisplay
                    : monitors.Now() == monitor_switch::Offer::On        ? remote::Answer::MonitorsAreOff
                                                                          : remote::Answer::MonitorsAreOn;
            }
            return SwitchMonitors("lsw", verb == Verb::MonitorsToggle ? std::nullopt : std::optional(verb == Verb::MonitorsOn));
        });

    case WM_HOTKEY:
        if (std::optional<hotkeys::Action> action = hotkeys::FromId(wparam))
            HotkeyPressed(*action);
        else if (std::optional<std::wstring> scene = hotkeys::SceneFromId(wparam))
            SceneHotkeyPressed(*scene);
        return 0;

    case kMsgTrayIcon: {
        // Version 4 callbacks: the event in the low word of lParam, the position in wParam
        POINT at { GET_X_LPARAM(wparam), GET_Y_LPARAM(wparam) };
        // (a click or a menu: the wheel's own tooltip goes, the shell's comes back)
        if (LOWORD(lparam) != WM_MOUSEMOVE)
            EndWheelTip();
        switch (LOWORD(lparam)) {
        case WM_CONTEXTMENU:
            HideFlyouts();
            TrayMenu(window, at, Tray::Anchor::AtPoint);
            break;
        case NIN_SELECT:
        case NIN_KEYSELECT:
            IconClicked(Icon::Main, at);
            break;
        case WM_MBUTTONUP:
            // Middle click switches HDR straight away
            ToggleHdr("a middle click on the tray icon");
            break;
        case WM_MOUSEMOVE:
            WatchWheel(Icon::Main);
            break;
        case NIN_BALLOONUSERCLICK:
            if (std::exchange(balloon_opens_update, false))
                PostMessageW(window, WM_COMMAND, CMD_WEB_RELEASES, 0);
            break;
        default:
            break;
        }
        return 0;
    }

    case kMsgAudioTrayIcon: {
        // Version 4 callbacks, as for the main icon
        POINT at { GET_X_LPARAM(wparam), GET_Y_LPARAM(wparam) };
        // (a click or a menu: the wheel's own tooltip goes, the shell's comes back)
        if (LOWORD(lparam) != WM_MOUSEMOVE)
            EndWheelTip();
        switch (LOWORD(lparam)) {
        case WM_CONTEXTMENU:
            HideFlyouts();
            AudioIconMenu(at);
            break;
        case NIN_SELECT:
        case NIN_KEYSELECT:
            IconClicked(Icon::Audio, at);
            break;
        case WM_MBUTTONUP:
            // Middle click mutes or unmutes, as on Windows' own volume icon
            ToggleOutputMute();
            break;
        case WM_MOUSEMOVE:
            WatchWheel(Icon::Audio);
            break;
        default:
            break;
        }
        return 0;
    }

    case kMsgLightingTrayIcon: {
        // Version 4 callbacks, as for the main icon
        POINT at { GET_X_LPARAM(wparam), GET_Y_LPARAM(wparam) };
        // (a click or a menu: the wheel's own tooltip goes, the shell's comes back)
        if (LOWORD(lparam) != WM_MOUSEMOVE)
            EndWheelTip();
        switch (LOWORD(lparam)) {
        case WM_CONTEXTMENU:
            HideFlyouts();
            LightingIconMenu(at);
            break;
        case NIN_SELECT:
        case NIN_KEYSELECT:
            IconClicked(Icon::Lighting, at);
            break;
        case WM_MBUTTONUP:
            // Middle click switches the lighting on or off, as the hotkey does
            if (lighting) {
                lighting->SetMaster(!lighting->GetMaster());
                hdrlog::Write("Lighting icon: middle click, now %s", lighting->GetMaster() ? "on" : "off");
                LightingShown();
                lighting_setup::Refresh();
                key_colors_window::Refresh();
            }
            break;
        case WM_MOUSEMOVE:
            WatchWheel(Icon::Lighting);
            break;
        default:
            break;
        }
        return 0;
    }

    case kMsgIconWheel:
        // (cleared first: a turn from here on posts a new message)
        wheel_posted = false;
        if (int delta = wheel_sum.exchange(0))
            WheelTurned(delta);
        return 0;

    case kMsgAudio: {
        // Only the newest state matters: drop any that queued up behind this one
        MSG queued;
        while (PeekMessageW(&queued, window, kMsgAudio, kMsgAudio, PM_REMOVE)) {
        }
        AudioChanged();
        return 0;
    }

    case kMsgBrightness: {
        // Only the newest state matters: drop any that queued up behind this one
        MSG queued;
        while (PeekMessageW(&queued, window, kMsgBrightness, kMsgBrightness, PM_REMOVE)) {
        }
        // (a second display, connected or known only now)
        if (pc.Of(availability::SeveralDisplays) != availability::State::Here && brightness->GetState().size() > 1)
            PcChanged();
        if (flyout)
            flyout->OnBrightnessChanged();
        // While the flyout is open (a slider being dragged) the tooltip can't be seen anyway; how
        // bright the icon is drawn can
        if (!flyout || !flyout->IsVisible())
            RefreshTooltip();
        else
            DisplayLevelFollows();
        MonitorsChecked();
        return 0;
    }

    case kMsgMonitorsSwitched:
        MonitorsSwitched(wparam, lparam);
        return 0;

    case kMsgNewVersion:
        TellOfVersion(new_versions.OnMessage(lparam));
        return 0;

    case kMsgHdrSwitched:
        HdrSwitchDone(wparam, lparam);
        return 0;

    case kMsgSelfTestDone:
        selftest_running = false;
        hdrlog::Write("Self-test: %s", wparam ? "report written" : "no report");
        if (wparam)
            shell_run::OpenAsUser((wparam == 2 ? SelfTestTempFolder() : hdrlog::Folder()) + L"\\selftest.txt");
        else
            Balloon(T(L"The self-test didn't produce a report. Check the diagnostics log for details."), NIIF_WARNING);
        return 0;

    case kMsgSensorHelper:
        MemoryTemperaturesDone((wparam & 1) != 0, (wparam & 4) != 0, (wparam & 2) ? static_cast<unsigned long>(lparam) : ~0ul);
        return 0;

    case kMsgFans:
        FansDone(int(wparam >> 3), (wparam & 4) != 0, (wparam & 2) ? static_cast<unsigned long>(lparam) : ~0ul);
        return 0;

    case kMsgLighting:
        PcChanged();
        LightingShown();
        lighting_setup::Refresh();
        key_colors_window::Refresh();
        AwayChanged(); // (Lighting switched on or off: the monitors are asked again, or no longer)
        return 0;

    case WM_DISPLAYCHANGE:
        // The hidden window stays at the primary monitor's origin, so it keeps that monitor's DPI
        // whatever the new layout is
        SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        tray.FollowTaskbarDpi();
        if (audio_tray)
            audio_tray->FollowTaskbarDpi();
        if (lighting_tray)
            lighting_tray->FollowTaskbarDpi();
        if (hdr.OnDisplayChange())
            HdrChanged();
        if (settings::GetMonitorSwitch() || monitors.OffByUs())
            SetTimer(window, kTimerMonitors, 1500, nullptr); // (once the displays have settled)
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
            MonitorsAgain();
            // A rule whose time came while the PC slept
            SceneTimeCheck();
        } else if (wparam == PBT_APMSUSPEND) {
            // Many boards keep the USB ports powered while asleep, and the lights with them.
            // Windows waits a moment for this to return: time for the black frames to go out.
            suspending = true;
            // Nobody wakes a PC whose every screen stays dark: while asleep the virtual display may go
            const ULONGLONG began = GetTickCount64();
            const bool putting_back = monitors.OffByUs() || monitors.Busy();
            monitors.PutBack(0);
            AwayChanged();
            if (lighting && Drives() && (settings::GetAutoDark() || settings::GetMonitorDark()))
                Sleep(500);
            if (lighting)
                lighting->WaitForSmartLights(1000);
            // (Windows gives a program about two seconds)
            if (const ULONGLONG gone = GetTickCount64() - began; putting_back && gone < 1800)
                monitors.WaitBack(DWORD(1800 - gone));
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
        // (every session's changes come here; only this one's lock and unlock count below)
        if (sessions && sessions->OnMessage(wparam, lparam))
            LockChanged(wparam == WTS_SESSION_LOCK);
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
            HdrWishDue(); // (after a screen saver, whose end nothing tells)
            // An answer from the moment of signing in may have been early, and the unlock it waits
            // for is then never told: the lights must not stay dark for it
            if (wparam == kTimerHdrPoll && lock_asked && !sessions::Watch::Locked())
                LockChanged(false);
            // The regular read also brings the tooltip's brightness figures up to date
            if (wparam == kTimerHdrPoll && (!flyout || !flyout->IsVisible()))
                RefreshTooltip();
            return 0;
        }
        switch (wparam) {
        case kTimerSessions:
            if (sessions)
                sessions->OnTimer();
            break;
        case kTimerHdrPrograms:
            if (!Drives())
                break;
            // Switched the same way as the "Use HDR" command, so the flyout and tooltip follow, but
            // to the state wanted rather than a flip of one that may be a poll old
            if (std::optional<bool> to = hdr_for_programs.OnTimer(hdr.Current(), hdr.Switching());
                to && !ToggleHdr("HDR for programs", false, *to))
                hdr_for_programs.SwitchFinished(false, true);
            break;
        case kTimerSceneTimes:
            SceneTimeCheck();
            break;
        case kTimerScenePrograms:
            if (lighting && Drives() && scenes_by_time.LookAtPrograms(*lighting, audio.get()))
                SceneApplied();
            break;
        case kTimerNewVersion:
            TellOfVersion(new_versions.OnTimer());
            break;
        case kTimerAudioMove:
            KillTimer(window, kTimerAudioMove);
            PostMessageW(window, WM_COMMAND, CMD_AUDIO_TRAY, 0);
            break;
        case kTimerLightingMove:
            KillTimer(window, kTimerLightingMove);
            PostMessageW(window, WM_COMMAND, CMD_LIGHTING_TRAY, 0);
            break;
        case kTimerLanguage:
            LanguageChanged();
            break;
        case kTimerNotice:
            KillTimer(window, kTimerNotice);
            if (notice_tip)
                notice_tip->Hide();
            break;
        case kTimerIconWheel: {
            // The pointer has left the icon: its wheel is no longer read
            POINT at {};
            if (!GetCursorPos(&at) || !PtInRect(&wheel_bounds, at))
                StopWheel();
            else
                WheelTipFollows(); // (a value read back since, such as a display's brightness)
            break;
        }
        case kTimerMics:
            KillTimer(window, kTimerMics);
            mics_waiting = false;
            if (audio) {
                audio->Refresh();
                MicsFollow(true);
                AudioShown();
            }
            break;
        case kTimerAudioRetry:
            KillTimer(window, kTimerAudioRetry);
            if (audio) {
                if (audio->RereadWanted())
                    audio->Check();
                else if (audio->VolumesWaiting())
                    audio->RetryVolumes();
                AudioRetryFollows();
                AudioIconFollows(); // (what can be read only now: a microphone that connected muted, say)
            }
            break;
        case kTimerAudioCheck:
            // (an open Audio page reads the devices itself, far more often)
            if (audio && audio_tray && !(audio_flyout && audio_flyout->IsVisible()))
                audio->Check();
            break;
        case kTimerMonitors:
            KillTimer(window, kTimerMonitors);
            if (Drives())
                monitors.Check();
            MonitorsFollow();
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
