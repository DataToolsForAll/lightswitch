// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_LIGHTING_HPP_
#define LIGHTING_LIGHTING_HPP_

#include "WinSdk.h"

#include <array>
#include "ClosePrograms.hpp"
#include "KeyColors.hpp"
#include "KeyLayout.hpp"
#include "ScreenPanel.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace net {
class Manager;
}

namespace lighting {

/**
 * Lighting groups, made from what is found: every device and zone goes into the group of its
 * type (as its protocol reports it), and a group with nothing in it isn't shown. Anything the
 * program can't classify goes under Other. The order is the order on the Lighting page.
 */
enum class Group : int
{
    Motherboard = 0,
    Memory,
    Graphics,
    Cooling,
    FansStrips,
    Case,
    Keyboard,
    Mouse,
    Mousemat,
    Headset,
    Monitor,
    Screen,     ///< the Lian Li Universal Screen
    Other,
    Smart,      ///< lights on the home network (lighting/net): the room's, not the PC's
    Count
};
constexpr int GroupCount = static_cast<int>(Group::Count);
/// In English, for the log and the report: T() where it is shown
const wchar_t* GroupName(Group group);
/// Stable name for the registry ("motherboard", "fans-strips", ...)
const wchar_t* GroupId(Group group);

/// The one effect set, rendered by Lightswitch and sent as plain colors on every backend
enum class Effect : int
{
    // (stored by number: the first four keep the numbers they had before)
    Static = 0,
    Breathing,
    ColorCycle,
    Rainbow,
    Off,
    Gradient,   ///< from the look's color to its second color along the zone
    Heat,       ///< from the color (cool) to the second color (hot) with the graphics card's temperature
    Screen,     ///< what the main display shows: the zone from left to right as the picture is
    Beat,       ///< the color pulses with the bass of what the PC plays, some beats in the second color
    Spectrum,   ///< low to high notes along the zone, from the color to the second one, as bright as they are loud
    Count
};
/// The order effects are offered in
/// The effects a look can be given. (Effect::Off is not among them: a switch, or brightness
/// 0, is how something is made dark. A stored look that says Off is read as brightness 0.)
inline constexpr Effect effect_order[] = { Effect::Static,   Effect::Breathing, Effect::ColorCycle, Effect::Rainbow,
                                           Effect::Gradient, Effect::Heat,      Effect::Screen,     Effect::Beat,
                                           Effect::Spectrum };
const wchar_t* EffectName(Effect effect);
/// Short form for the flyout's effect chips, in the language in use
const wchar_t* EffectShortName(Effect effect);
/// The effects that follow the sound the PC plays (see MusicMath.hpp)
inline bool IsMusic(Effect e) { return e == Effect::Beat || e == Effect::Spectrum; }
/// The effects that show something that happens now: a wireless device can't be given them as a loop
inline bool IsLive(Effect e) { return e == Effect::Screen || IsMusic(e); }
inline bool IsAnimated(Effect e)
{
    return e == Effect::Breathing || e == Effect::ColorCycle || e == Effect::Rainbow || IsLive(e);
}
/// The effects that show the look's second color too
inline bool UsesTwoColors(Effect e) { return e == Effect::Gradient || e == Effect::Heat || IsMusic(e); }
/// Heat: the first color up to this temperature, the second from that one on (degrees C)
/// Heat: the defaults for the first color's top and the second color's bottom (degrees C), and the
/// range the user can set them in (at least heat_min_gap apart)
constexpr int heat_cool_celsius = 40, heat_hot_celsius = 70;
constexpr int heat_min_celsius = 20, heat_max_celsius = 100, heat_min_gap = 5;
/// The temperature is not read at the moment (see EngineStatus::heat_celsius)
constexpr int heat_not_read = screen::temperature_not_read;

struct HeatRange
{
    int cool = heat_cool_celsius; ///< the first color at this and below
    int hot = heat_hot_celsius;   ///< the second color at this and above
    bool operator==(const HeatRange&) const = default;
};
/// What Heat follows
enum class HeatSource : int
{
    Gpu = 0,
    Cpu = 1,
};

/// Color, brightness, effect and speed: set once for everything, overridden per group (and,
/// rarely, per zone)
/// Colors the user saved for the color editors (the second row of swatches)
constexpr int custom_color_count = 10;
using CustomColors = std::array<std::optional<uint32_t>, custom_color_count>;

struct Look
{
    int brightness = 100;           ///< 0-100
    uint32_t color = 0xFFFFFF;      ///< 0xRRGGBB
    Effect effect = Effect::Static;
    int speed = 50;                 ///< 1-100 (Beat and Spectrum: Reaction, from calm to fast)
    uint32_t color2 = 0xFF0000;     ///< the second color (Gradient, Spectrum: the zone's far end; Heat: hot; Beat: the strong beats)
    /// Of a group's or zone's own look: only the brightness is its own; color, effect and speed are
    /// its parent's, whatever that shows (see adoption::Over)
    bool level_only = false;
    bool operator==(const Look&) const = default;
};

/// What came of applying a scene
enum class SceneResult
{
    Failed,    ///< there is no such scene, or it couldn't be read
    Applied,
    NothingOn, ///< the looks are set, but no device is switched on to show them
};

enum class Backend
{
    OpenRGB,
    Razer,      ///< Razer's protocol over USB, Lightswitch's own driver
    RazerSdk,   ///< Synapse's Chroma SDK
    LampArray,  ///< HID LampArray (the standard behind Windows Dynamic Lighting)
    LianLi,
    Alienware,
    Network,    ///< WLED, Hue, Nanoleaf, Govee (lighting/net)
};
/// In English, as GroupName
const wchar_t* BackendName(Backend backend);

struct ZoneView
{
    std::string key;            ///< device key + "|" + zone
    std::wstring name;
    Group group = Group::Other;
    unsigned leds = 0;          ///< 0: not known yet
    std::wstring layout;        ///< "single", "linear", "matrix 6 x 22", "backlight" (T() where it is shown)
    bool on = false;            ///< the zone's own switch
    bool driven = false;        ///< lit by Lightswitch right now (master, device and zone on)
    std::optional<Look> look;   ///< a color of its own (else the group's)
    bool resizable = false;     ///< OpenRGB addressable header: the LED count can be set
    unsigned leds_min = 0, leds_max = 0;
    bool backlight = false;     ///< the Universal Screen's LCD: a brightness, not colors
    unsigned index = 0;         ///< which of its device's zones (the parts of a split zone share it)
    bool splittable = false;    ///< an addressable chain of LEDs: can be split into parts
    // A part of a split zone: the whole zone's key, name and LED count, and the part's first LED
    std::string whole;
    std::wstring whole_name;
    unsigned whole_leds = 0, first = 0;
    unsigned rows = 1;          ///< the LEDs lie in this many equal rows (Razer, Lian Li, a smart light)
    bool key_colors = false;    ///< some of its LEDs have a color of their own (Engine::SetKeyColors)
    bool placed = false;        ///< a LampArray that has said where its lamps are (once it is switched on)
    bool operator==(const ZoneView&) const = default;
};

/**
 * One part of an addressable zone's LED chain (a fan on a header that chains several): parts
 * are listed in chain order and each is a row of its own, with its own switch, color and group.
 */
struct SplitPart
{
    std::wstring name;
    unsigned leds = 0;
    Group group = Group::FansStrips;
    bool operator==(const SplitPart&) const = default;
};
constexpr size_t max_split_parts = 64;

struct DeviceView
{
    std::string key;            ///< stable: backend, then controller name + serial/location, or VID/PID/serial
    std::wstring name;
    Backend backend = Backend::OpenRGB;
    std::wstring kind;          ///< the type its protocol reports ("Keyboard", "DRAM", ...), in English: T() where it is shown
    Group group = Group::Other; ///< where the device's row is (its zones may be elsewhere too)
    bool on = false;            ///< the device's switch
    bool supported = true;      ///< false: listed only (no switch)
    bool direct = true;         ///< takes Lightswitch's effects; false: its own modes only
    std::vector<std::wstring> modes; ///< built-in modes (devices without direct control)
    int mode = -1;              ///< the built-in mode chosen (index into modes)
    /// One short line: "Connected", "Busy: close L-Connect", ... (this and the note: T() where they
    /// are shown, as those of a list that is kept stay English)
    std::wstring state;
    std::wstring note;          ///< a longer hint (Windows controls it, also reachable another way)
    std::wstring vendor_app;    ///< a running vendor program that may hold this device
    bool can_identify = false;
    std::string id_hash;        ///< short hash of serial/path for reports (never the serial itself)
    /// Built from public documentation and never tried on a real one: only its own switch, or that
    /// of a group with nothing else in it, switches it on
    bool untested = false;
    std::vector<ZoneView> zones;
    bool operator==(const DeviceView&) const = default;
};

/// A smart light is sent at most this many colors along its length; one with more LEDs spreads them
inline constexpr unsigned most_smart_places = 1000;

/// Whether single LEDs of a zone can be given colors: it has several, and Lightswitch colors each
/// (not those of a smart light that is a matrix, which shows one row's colors in all its rows)
inline bool HasKeyColors(const DeviceView& d, const ZoneView& z)
{
    if (d.backend == Backend::Network && (z.rows > 1 || z.leds > most_smart_places))
        return false;
    return d.supported && d.direct && d.backend != Backend::RazerSdk && !z.backlight && z.leds > 1;
}

/// Whether its LEDs are called keys: not those of a keyboard with a few lights under all its keys,
/// unless it is one whose keys over each light are known (keylayout::FromRazer: the Pro Type Ergo)
inline bool HasKeys(const DeviceView& d, const ZoneView& z)
{
    if (d.kind == L"Keypad")
        return true;
    return (z.group == Group::Keyboard || d.kind == L"Keyboard")
        && (z.leds >= 40 || z.rows > 1 || d.key.find("pid_02c4") != std::string::npos || d.key.find("PID_02C4") != std::string::npos);
}

/// What the "Key colors" window works on
struct KeyZone
{
    std::string key;                ///< the whole zone's
    std::wstring device, name;      ///< as listed; the part's name for a part of a split zone
    bool keyboard = false;          ///< call them keys, not LEDs
    bool shown = false;             ///< switched on and lit: colors show on the device at once
    keylayout::Layout layout;       ///< of the zone or the part, with LED numbers of the whole zone
    keycolors::Colors colors;       ///< the stored colors of the whole zone
};

/// A vendor's lighting program that is running and may hold devices
struct Conflict
{
    std::wstring app;           ///< "Corsair iCUE"
    std::wstring holds;         ///< "Corsair devices, memory and coolers" (English: T() where it is shown)
    std::wstring advice;        ///< what to do, in plain words (the same)
    bool relevant = false;      ///< a device it may hold was found
    /// "is running", or "runs as background services (no window to quit)" when no window of
    /// it is open in this session (for the self-test's report: English)
    std::wstring running;
    bool closable = false;      ///< "Close them" closes it (Engine::ClosePrograms)
    size_t program = 0;         ///< its place in vendor_programs::Table()
    bool windowless = false;    ///< it runs as background services only
    bool several = false;       ///< "Close them" closes more than one program or service of it
    bool operator==(const Conflict&) const = default;
};

struct Status
{
    bool openrgb_installed = false;
    bool openrgb_connected = false;
    bool openrgb_service = false;       ///< Installed as a Windows service
    bool openrgb_unresponsive = false;  ///< Connected but not answering (hung)
    bool openrgb_restarting = false;    ///< A restart was asked for and is under way (openrgb_status says how far)
    int heat_celsius = heat_not_read;   ///< What the Heat effect follows (-1: there is no temperature; heat_not_read: not read now)
    bool screen_colors_failed = false;  ///< The Screen effect is on, and Windows gives no picture of the main display
    bool no_sound_to_follow = false;    ///< Beat or Spectrum is on, and there is no output whose sound can be followed
    bool screen_can_reconnect = false;  ///< The Universal Screen's hub is known: ReconnectScreen has something to restart
    /// ... and that restart was asked for a moment ago: until the ring or LCD is back, half a
    /// minute at most
    bool screen_reconnecting = false;
    /// The sensor helper's reset of the screen's USB port: 0 none (no helper does it), 1 resets
    /// are still to come, 2 it gave up
    int screen_port_reset = 0;
    /// The helper is resetting that port, and the screen was on USB less than half a minute ago:
    /// a short drop it is bringing back (a long outage, the helper retrying, is not this)
    bool screen_port_returning = false;
    bool openrgb_ours = false;          ///< Lightswitch started it (and stops it on quit)
    /// Lightswitch is about to start it, or has started it and it is coming up (it starts it once)
    bool openrgb_autostarting = false;
    /// The copy Lightswitch started ended at once: an OpenRGB too old to be started for this PC
    /// only, so it is not started again until its OpenRGB.exe changes (one the user starts is
    /// still used)
    bool openrgb_too_old = false;
    /// The OpenRGB server connected to (one Lightswitch did not start) listens on every network
    bool openrgb_all_networks = false;
    /// Lighting hardware that OpenRGB may reach was found and OpenRGB isn't installed
    bool openrgb_hint = false;
    std::wstring openrgb_hint_text;
    bool openrgb_install_failed = false; ///< ... and the last "Install OpenRGB" ended without it
    bool outputs_enabled = false;       ///< the master switch (and not diagnostics)
    bool master = false;                ///< the master switch as stored
    std::wstring openrgb_status;
    bool razer_active = false;
    std::wstring razer_status;
    std::wstring lianli_status;
    std::wstring screen_status;         ///< What the Universal Screen LCD shows ("Picture: cat.gif (24 frames)")
    bool screen_lcd = false;            ///< a Universal Screen LCD is there
    /// A Universal Screen is on USB now (its LED ring or its LCD): the flyout's Screen tab is shown
    /// only then, and during a short drop Lightswitch is bringing back (ScreenShown)
    bool screen_on_usb = false;
    /// A Universal Screen belongs to this PC: on USB now, or seen or set up before (remembered
    /// in the settings). Its Screen tab and "Stats page..." stay while it is off or off USB.
    bool screen_known = false;
    /// Windows Dynamic Lighting drives LampArray devices in the background (Lightswitch then
    /// leaves them to it)
    bool dynamic_lighting = false;
    std::vector<DeviceView> devices;    ///< sorted by group, then name
    std::vector<Conflict> conflicts;
    bool can_close = false;             ///< a conflict "Close them" closes is shown
    bool closing = false;               ///< "Close them" is under way (the prompt may be up)
    std::wstring close_result;          ///< what the last "Close them" did, for a few minutes afterwards
    bool razer_present = false;         ///< a Razer device is on USB (Lightswitch's own driver sees it)
    /// There is a choice between driving Razer devices directly and through Synapse: a Synapse runs
    /// that shows other programs' colors, or that way was chosen (and can be left)
    bool razer_way_offered = false;
    bool lianli_present = false;        ///< a Lian Li receiver, ring or LCD is there, or a wireless device was seen
    bool resizable_zones = false;       ///< a zone's LED count can be set (an addressable header)
    bool operator==(const Status&) const = default;

    /// Whether the flyout's Screen tab (and the menu's "Stats page…") is there: a Universal Screen
    /// is on USB, or Lightswitch is bringing it back after a short drop (Reconnect, or the sensor
    /// helper's port reset). Unplugged or not found for longer, it is not.
    std::wstring screen_name = L"Universal Screen"; ///< what the Screen tab calls it
    bool ScreenShown() const { return screen_on_usb || screen_lcd || screen_reconnecting || screen_port_returning; }

    /// Lightswitch can restart this OpenRGB: its service (wherever its program is), or a copy it started itself
    bool OpenRgbRestartable() const { return openrgb_service || openrgb_ours; }
    /// "Restart OpenRGB" at the foot of the Lighting page: its notice points to that button, so both ask here
    bool OpenRgbRowShown() const { return openrgb_restarting || (openrgb_unresponsive && OpenRgbRestartable()); }
};

/**
 * Lighting engine: keeps the switches and looks, renders effects and drives the backends
 * (OpenRGB, Razer, LampArray, Lian Li, Alienware) on worker threads. Nothing is written to a
 * device that was never switched on. Off means dark: the master switch off drives everything
 * that is switched on black, and a device or zone switched off by itself is made dark (see
 * Lighting.cpp). Quitting hands every device back to its own software (not the end of the
 * Windows session with the lights out: see EndSession).
 */
class Engine
{
public:
    /// With drive_outputs = false nothing is sent to devices and no setting is stored (diagnostics)
    /// `away`: nobody is looking from the start (see SetAway), so nothing lights up before the
    /// first SetAway(false)
    Engine(HWND notify_wnd, UINT notify_msg, bool drive_outputs = true, bool away = false);
    /// `start` false: as after LetGo, until TakeBack
    Engine(HWND notify_wnd, UINT notify_msg, bool drive_outputs, bool away, bool start);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    /**
     * Somebody else uses the PC now (another session, see SessionWatch.hpp): every device is
     * handed back to its own software, an OpenRGB this started is stopped, every thread ends.
     * Settings can still be read and changed; nothing is driven until TakeBack, which starts
     * afresh, as a start of the program does. Waits for the threads, as the destructor.
     */
    void LetGo();
    void TakeBack();

    // ---- Looks
    Look GetLook() const;
    void SetLook(const Look& look);
    /// A group's own look, if it has one, as it shows (level_only: its colors are the main look's)
    std::optional<Look> GetGroupLook(Group group) const;
    /// nullopt: back to the main look
    void SetGroupLook(Group group, std::optional<Look> look);
    /// What a group shows
    Look EffectiveLook(Group group) const;
    void SetZoneLook(const std::string& zone_key, std::optional<Look> look);
    /// The brightness alone: what has no colors of its own goes on following its parent's
    void SetGroupLevel(Group group, int percent);
    void SetZoneLevel(const std::string& zone_key, int percent);
    /// "Match all": every group and zone gives up its own look and shows the main one. Single keys'
    /// colors stay. Undone like a scene (UndoPreset).
    void MatchAll();
    /// Whether that was the last thing done to the looks, so that Undo brings back exactly it
    bool MatchUndoable() const;

    // ---- Colors of single keys or LEDs, on top of the zone's look (see KeyColors.hpp)
    /// A zone (or a part of one) with where its LEDs are; nullopt when it isn't listed or has no
    /// LEDs to color (HasKeyColors). Reads what is known; sends nothing.
    std::optional<KeyZone> GetKeyZone(const std::string& zone_key) const;
    /// Stores a whole zone's colors, by KeyZone::key; an empty list takes them all away
    void SetKeyColors(const std::string& whole_key, keycolors::Colors colors);
    /// Shows colors on a zone without storing them, while the window is open; nullopt: the stored
    /// ones again. One zone at a time.
    void PreviewKeyColors(const std::string& whole_key, std::optional<keycolors::Colors> colors);

    /// The saved colors, the same in every color editor. nullopt: an empty slot
    CustomColors GetCustomColors() const;
    void SetCustomColor(int slot, std::optional<uint32_t> color);
    /// Which row of colors the editors show under the base colors: 0 the saved colors,
    /// above that one of the ready-made palettes (the editors know which there are)
    int GetColorPalette() const;
    void SetColorPalette(int palette);
    /// Heat follows the graphics card's temperature or the CPU's (saved)
    HeatSource GetHeatSource() const;
    void SetHeatSource(HeatSource source);
    /// The temperatures Heat goes from the first color to the second between (saved)
    HeatRange GetHeatRange() const;
    void SetHeatRange(HeatRange range);

    // ---- Switches
    bool GetMaster() const;
    void SetMaster(bool on);
    /// Switching a device, zone or group on also switches the master on
    void SetDeviceOn(const std::string& device_key, bool on);
    void SetZoneOn(const std::string& zone_key, bool on);
    void SetGroupOn(Group group, bool on);
    /// A device without direct control: which of its own modes it shows
    void SetDeviceMode(const std::string& device_key, int mode);
    /**
     * A signal shown on a group's lights over whatever they show (the microphone muted: red on
     * the keyboard); Group::Count for every group but the smart lights (the room's lamps don't
     * turn red with the microphone). Only what is switched on and lit shows it;
     * nullopt takes it away.
     */
    void SetAlert(std::optional<Group> group, uint32_t color = 0xFF0000);
    /// The Universal Screen's LCD backlight, 0-100
    int GetScreenBacklight() const;
    void SetScreenBacklight(int percent);

    /**
     * Drive Razer devices with Lightswitch's own driver (the default) instead of Synapse's
     * Chroma SDK (for when Synapse doesn't show app lighting). Stored as RazerViaOpenRGB.
     */
    bool GetRazerViaOpenRGB() const;
    void SetRazerViaOpenRGB(bool on);
    /// What the Lian Li Universal Screen's LCD shows
    screen::Settings GetScreen() const;
    void SetScreen(const screen::Settings& settings);

    // ---- Presets: the lighting saved under a name (master switch, looks, every device and
    // zone switch, built-in modes). Applying one switches off whatever it doesn't name.
    std::vector<std::wstring> ListPresets() const;
    /// Overwrites a preset of the same name (names compare without case). `with_switches` false: a
    /// preset of looks only, which leaves every device and zone switched as it is when applied.
    bool SavePreset(const std::wstring& name, bool with_switches = true);
    /// Whether a saved preset holds the device and zone switches too
    bool PresetHasSwitches(const std::wstring& name) const;
    /* A saved preset by its name, or a ready scene by its reference (ReadyScenes.hpp). One that sets
     * looks only never touches a device's or zone's switch: it switches the lights on when some
     * device is switched on, and says so when none is. */
    SceneResult ApplyPreset(const std::wstring& name);
    /// The scene that came on last, as ApplyPreset was given it (this session only; empty: none yet)
    std::wstring LastPreset() const;
    /// A copy of a saved or ready scene under a name of its own (a ready one's holds looks only)
    bool CopyPreset(const std::wstring& from, const std::wstring& to);
    /// The scene UndoPreset takes back (its looks, and the switches it changed); empty when there is
    /// nothing to take back. Kept in memory: the program ending forgets it.
    std::wstring UndoablePreset() const;
    bool UndoPreset();
    /// Whether any device's switch is on (as stored: a device may not have been found yet)
    bool AnyDeviceSwitchedOn() const;
    bool RenamePreset(const std::wstring& from, const std::wstring& to);
    bool DeletePreset(const std::wstring& name);
    /// Control characters out, spaces trimmed, at most 60 characters
    static std::wstring CleanPresetName(const std::wstring& name);

    Status GetStatus() const;
    void ResizeZone(const std::string& zone_key, unsigned leds);
    /// The parts a zone is split into (empty: it is one row). `zone_key` is the whole zone's key.
    std::vector<SplitPart> GetZoneSplit(const std::string& zone_key) const;
    /// Split a zone's LEDs into parts in chain order, or (empty) make it whole again. LEDs left
    /// over after the last part form a part of their own.
    void SetZoneSplit(const std::string& zone_key, std::vector<SplitPart> parts);
    /// Flash a device or zone (switched on ones only) so it can be found
    void Identify(const std::string& key);

    /// The master switch, as the first-run guide calls it
    void EnableOutputs();
    bool OutputsEnabled() const;

    /// Start OpenRGB in the background (SDK server, no window), or restart its service
    bool StartOpenRGB();
    /// winget install OpenRGB (unelevated, winget asks for its own rights); falls back to
    /// opening openrgb.org. The UI asks the user first.
    bool InstallOpenRGB();
    void Reconnect();
    /// A USB device came or went (WM_DEVICECHANGE, resume): look for peripherals again
    void DevicesChanged();
    /// The PC resumed from sleep: reopen the USB devices and have OpenRGB look for its devices
    /// again once things have settled
    void Resumed();
    /**
     * The Universal Screen is frozen or gone from USB: restart the USB hub inside it, which
     * takes its LCD and ring off the bus and puts them back, as unplugging its cable does for
     * the data side (whether the screen also loses power for a moment depends on the hub).
     * Needs administrator rights: Windows asks. Returns at once: the restart and the prompt
     * run on a thread of their own, and the log says how it went. False when there is no
     * screen to restart or a restart is already under way.
     */
    bool ReconnectScreen();
    /// Nobody is looking (the PC is locked, asleep, its displays are off, no display is on, or
    /// the session is ending): everything that is switched on goes dark, as with the master
    /// switch, until this is taken back. The master switch itself and what is stored are not
    /// touched.
    void SetAway(bool away);
    /**
     * The PC goes to sleep or the session ends (and false: it is back, and somebody at it, see
     * net::PcGone). Until then smart lights
     * stay as they are while nobody looks at the PC (they light the room, not the PC); now they
     * are given back, or switched off where the user wants them dark with the PC.
     */
    void SetPcGone(bool gone);
    /// Waits until the smart lights in use have been told that, `ms` at most; at once without any
    void WaitForSmartLights(DWORD ms);
    /// The smart lights the user added, and the search for them (never nullptr). Nothing goes on
    /// the network before one of its functions is called.
    std::shared_ptr<net::Manager> SmartLights() const;
    /// Gives a smart light back and forgets it, with its switch and color
    void ForgetSmartLight(const std::string& key);
    /// Somebody is back (an unlock, a wake, the displays on, or a display on again), whether or
    /// not the lights went dark meanwhile: Razer devices driven directly are painted again while
    /// Synapse sets them up anew (razer_direct::Devices::Reassert)
    void SomebodyBack();
    /**
     * The Windows session ends (signing out, shutting down) with the lights out: everything
     * that is switched on is driven dark, as with SetAway, and that stays its last state.
     * From now on nothing is handed back to its own software, not even when the engine is
     * destroyed; the caller leaves the engine running until Windows ends the process instead
     * (destroying it waits for its threads). Waits `ms` at most for the dark frame to reach
     * the devices. Returns what was left dark and what goes back to its own software anyway,
     * for the log.
     */
    std::string EndSession(DWORD ms);
    /// The Rescan button: look for every device again, reconnect, check for vendor programs
    void RescanDevices();
    /**
     * "Close them": closes what `plan` names (see ClosePrograms.hpp; the UI shows the plan and
     * asks first), then looks for every device again. Returns at once: the closing, Windows'
     * prompt and the wait for what comes back run on a thread of their own, and the status says
     * how it went (Status::closing, close_result). An empty plan (what was in the way has gone
     * meanwhile) looks for every device again and says so. False when a close is already under
     * way.
     */
    bool ClosePrograms(close_programs::Plan plan);
    /// Opens Windows' Dynamic Lighting settings (Settings > Personalization > Dynamic Lighting)
    static void OpenDynamicLightingSettings();

    /// Design aid for --render-flyout only (an engine made with drive_outputs = false): show
    /// this status instead of what was found
    void SetPreviewStatus(const Status& status);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    void End(unsigned smart_ms = 1500);
};

} // namespace lighting

#endif // LIGHTING_LIGHTING_HPP_
