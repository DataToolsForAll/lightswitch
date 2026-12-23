// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef AUDIO_HPP_
#define AUDIO_HPP_

#include "WinSdk.h"

#include "NovaLiteProtocol.hpp"

#include <memory>
#include <set>
#include <string>
#include <vector>

/**
 * Windows' audio devices and the apps playing sound, through Core Audio: the output and input
 * devices, which of them Windows uses by default for audio and for communications, their volume
 * and mute, their level, the volume of each app, and each device's enhancements and spatial
 * sound. Everything is read from Windows and written back to it; the one thing kept here is
 * which devices were chosen as the defaults and each device's last volume (Remember), in this
 * program's settings.
 *
 * Roles. Windows keeps a default device per direction for each of three roles: console and
 * multimedia (together "the default device" in Windows' own Sound settings, the device sound
 * plays through: here Role::Audio) and communications (calls: Role::Communications). Choosing a
 * device as the one to use sets Role::Audio; communications is set on its own.
 *
 * Setting a default device, disabling or enabling one and writing its enhancements and spatial
 * sound use the interface Windows' own Sound control panel uses (IPolicyConfig, undocumented,
 * unchanged since Windows 7); no administrator rights are needed.
 *
 * Threading: UI thread only (an apartment-threaded COM thread). Windows' notifications arrive on
 * its own threads; they only post `message` to `window`, at most one at a time until Update runs.
 */
namespace audio {

enum class Flow
{
    Output, ///< render: speakers, headphones, a monitor's speakers
    Input,  ///< capture: microphones, line in
};

enum class Role
{
    Audio,          ///< Windows' "default device" (its console and multimedia roles)
    Communications, ///< Windows' "default communications device"
};

/// What the device is, for its icon (Windows' endpoint form factor)
enum class Kind
{
    Speakers,
    Headphones,
    Headset,
    Microphone,
    Display, ///< a monitor or TV over HDMI / DisplayPort
    Digital, ///< S/PDIF
    LineLevel,
    Other,
};

enum class State
{
    Active,
    Disabled,  ///< switched off in Windows (here, or in Sound settings); can be enabled again
    Unplugged, ///< enabled, but nothing is plugged into its jack: can't be used, can be disabled
};

struct SpatialOption
{
    std::wstring id;   ///< empty: Off
    std::wstring name; ///< "Off", "Windows Sonic for Headphones", "Dolby Atmos for Headphones"
};

struct Device
{
    std::wstring id;        ///< Windows' endpoint id
    std::wstring name;      ///< what the device is called in Windows ("Speakers", "Headphones")
    std::wstring adapter;   ///< the hardware it is on ("Realtek(R) Audio"); may be empty
    std::wstring full_name; ///< "Speakers (Realtek(R) Audio)"
    std::wstring container; ///< Windows' id of the thing it is part of (a headset's output and microphone share it); empty inside the PC
    Flow flow = Flow::Output;
    Kind kind = Kind::Other;
    State state = State::Active;
    bool default_audio = false; ///< Windows' default device (console role) for its direction
    bool default_comms = false; ///< Windows' default communications device for its direction
    /// Active devices: the endpoint's master volume (0-100) and mute; has_volume false where it
    /// could not be read
    bool has_volume = false;
    int volume = 0;
    bool muted = false;
    /// The volume is Nova Lite's (a SteelSeries headset whose volume Windows can't set): read
    /// from it and set through it (the default output only, while Nova Lite runs and says so)
    bool nova_lite = false;
    /// The level of what plays (an output) or what the microphone hears (an input), 0-1; updated
    /// by Poll. An input's shows only while something records from it: an app, or this service
    /// while Listen is on.
    float peak = 0.f;
    /// On Bluetooth (an input there isn't listened to: see Listen)
    bool bluetooth = false;
    /// Audio enhancements ("Device Default Effects" in Windows 11): true on, false off;
    /// has_enhancements false where the device has no such setting or it can't be read
    bool has_enhancements = false;
    bool enhancements = false;
    /// Spatial sound formats Windows offers for this device, Off first; empty where it has none
    /// (inputs, or a device that does not support it)
    std::vector<SpatialOption> spatial_options;
    int spatial = -1; ///< index into spatial_options; -1 not known
};

/// An app playing sound (or able to: its session is open) on an output device: all of its
/// process's sessions on that device together, as Windows' volume mixer shows it
struct App
{
    std::wstring key;       ///< stable while the app runs: the device id, '|', the process id ("system" for system sounds)
    std::wstring name;      ///< the app's name ("Spotify", "System sounds")
    std::wstring exe_path;  ///< for its icon; empty for system sounds or where it can't be read
    std::wstring device_id; ///< the output device it plays on
    DWORD pid = 0;
    bool system_sounds = false;
    int volume = 100; ///< 0-100 (where its sessions differ: the first one's)
    bool muted = false;
    float peak = 0.f; ///< 0-1, updated by Poll
    bool playing = false; ///< a session of it is active (sound is going out or may at any moment)
};

struct Snapshot
{
    /// Core Audio answered (false: Windows Audio isn't running; everything else is empty)
    bool available = false;
    /// Active devices by name, then unplugged ones by name, then disabled ones by name: an order
    /// that doesn't change when a default moves, so rows stay under the mouse. Absent devices
    /// (driver gone) are left out.
    std::vector<Device> outputs;
    std::vector<Device> inputs;
    /// Apps on active output devices by name (an order that doesn't change while they play or
    /// pause), system sounds last; system sounds only for the default output (they play nowhere
    /// else)
    std::vector<App> apps;
};

/// What Update found changed (bits)
enum Changed : unsigned
{
    kNothing = 0,
    kDevices = 1, ///< devices came, went, were enabled or disabled, a default moved: re-read everything
    kLevels = 2,  ///< volume or mute of a device changed
    kHeadset = 4, ///< Nova Lite's headset info, controls or connection changed
};

class Service
{
public:
    /// Posts `message` (no parameters) to `window` when Windows reports a change; the receiver
    /// calls Update
    Service(HWND window, UINT message);
    ~Service();
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;

    const Snapshot& Get() const;
    /// Takes in what Windows reported since the last call (after `message`); returns Changed bits
    unsigned Update();
    /// Reads everything again (devices, defaults, volumes, effects, apps)
    void Refresh();
    /**
     * For a page on screen, about 30 times a second: the level of every active device and app,
     * and the volume and mute of devices and apps (changed elsewhere: keys, another mixer).
     * `with_apps`: also look for apps that started or stopped playing (about once a second).
     * Returns true when anything changed that is drawn; sets `relayout` when apps came or went.
     */
    bool Poll(bool with_apps, bool& relayout);
    /**
     * A cheap check, every few seconds while nothing else reads the devices (the separate audio
     * icon with its flyout closed): reads the default output's mute. Where Windows' audio service
     * restarted and the interfaces kept here are dead, it asks for a full re-read through `message`.
     */
    void Check();
    /// Windows Audio didn't answer and is to be asked again in a moment: Check does that
    bool RereadWanted() const;
    /// A device that is back hasn't taken its kept volume yet: RetryVolumes tries again (for the
    /// few seconds it is given)
    bool VolumesWaiting() const;
    void RetryVolumes();
    /// Every active device's volume and mute as they are now
    void ReadMutes();
    /// The devices that went since this was last asked, those that are back already too
    std::set<std::wstring> TakeLeft();

    /**
     * Windows measures a microphone only while something records from it. While on, the service
     * records from every active input itself (and throws the sound away), so their levels show
     * what they hear; Windows shows the program as using the microphone meanwhile. For a page on
     * screen: on when it shows, off when it goes (counted, so two pages can each ask). Bluetooth
     * inputs are left alone: recording from one switches the headset to call quality, its sound
     * included, for as long as it lasts.
     */
    void Listen(bool on);
    /// Whether the service records from this input now (Listen), so its level is what it hears
    bool Listening(const std::wstring& id) const;

    /**
     * Gives the default devices someone chose their role back when they return. Windows hands a
     * role on when its device leaves (unplugged, disabled, out of Bluetooth range), and when the
     * device comes back it goes by an order of its own that only its Sound settings change, so
     * it often doesn't come back to it. While on, a choice is remembered (newest first, a few
     * per direction and role, in the settings): one made here, or in Windows while the device
     * that had the role was still there. A move Windows made on its own is not one. Whenever the
     * devices change, the role goes to the newest choice that can take it, if it is elsewhere.
     * `adopt`: the defaults now are taken as chosen (switching it on); without it, they are
     * checked against the choices kept (a start: what changed while this program wasn't running
     * is put right). Off at first, so a service only for reading never writes.
     */
    void Remember(bool on, bool adopt);
    bool Remembering() const;
    /**
     * The choices kept for that direction and role, newest first: the order the role comes back
     * in (the first one there has it). Moving a device changes that order (`by` -1 sooner, +1
     * later), and the role goes where the new order says at once; forgetting one takes it out.
     */
    std::vector<std::wstring> Choices(Flow flow, Role role) const;
    bool MoveChoice(Flow flow, Role role, const std::wstring& id, int by);
    bool ForgetChoice(Flow flow, Role role, const std::wstring& id);
    /// `moved` was dragged on the page, whose usable devices are now in the order `shown`: that is
    /// the order from now on (for calls too, while both orders agreed). The device in use stays in use.
    void Arrange(Flow flow, const std::vector<std::wstring>& shown, const std::wstring& moved);
    /// A device's name for a list ("Headphones (Arctis Nova Pro Wireless)"), one Windows still
    /// knows but isn't connected too; empty when it knows none
    std::wstring NameOf(const std::wstring& id) const;

    /// The default device for audio (Role::Audio) in that direction; nullptr where there is none
    const Device* Default(Flow flow, Role role = Role::Audio) const;
    const Device* Find(const std::wstring& id) const;
    /// A headset Nova Lite says is switched off, though Windows still lists its devices as there
    bool SwitchedOff(const std::wstring& id) const;
    /// ... or was when Nova Lite last said anything: nobody can say now whether it is on
    bool NotSeenOn(const std::wstring& id) const;

    /// Makes the device Windows' default for that role in its direction
    bool SetDefault(const std::wstring& id, Role role);
    /**
     * Takes the role away from the device: Windows always has one, so it goes to another device.
     * Communications goes to the default device for audio when that is another device, else to
     * the one that had it before, else to the first other active device. Audio goes to the one
     * that had it before, else the default communications device, else the first other active
     * device. False (and nothing changes) when there is no other active device.
     */
    bool UnsetDefault(const std::wstring& id, Role role);
    /// The device UnsetDefault would give the role to (for the page to say where it goes);
    /// nullptr when there is none
    const Device* UnsetTarget(const std::wstring& id, Role role) const;
    /// Whether UnsetDefault has another device to give the role to
    bool CanUnset(const std::wstring& id, Role role) const;
    /// Disables or enables the device in Windows (as Sound settings' Disable / Allow does)
    bool SetEnabled(const std::wstring& id, bool enabled);
    bool SetVolume(const std::wstring& id, int percent);
    /// What Nova Lite says about the headset (battery, noise control, sidetone), while it runs
    /// and says it; nullopt otherwise
    std::optional<nova::Headset> NovaHeadset() const;
    /// The headset's noise control ("off", "transparency", "anc") and sidetone (0-3), through Nova Lite
    void SetNovaAnc(const std::string& mode);
    void SetNovaSidetone(int level);
    bool SetMute(const std::wstring& id, bool mute);
    bool SetAppVolume(const std::wstring& key, int percent);
    bool SetAppMute(const std::wstring& key, bool mute);
    /**
     * The device an app plays through (Flow::Output) or records from (Flow::Input), as Windows'
     * "App volume and device preferences" keeps it: `device_id` a device's id, or empty for the
     * default. Windows keeps it for the program, across restarts. Undocumented in Windows: false
     * where this Windows has no such setting or refused.
     */
    bool SetAppDevice(const std::wstring& key, Flow flow, const std::wstring& device_id);
    /// The device chosen for the app that way: empty for the default (or where it can't be read)
    std::wstring AppDevice(const std::wstring& key, Flow flow) const;
    /// Whether this Windows lets an app's device be chosen (see SetAppDevice)
    bool AppDevicesSupported() const;
    /// Audio enhancements ("Device Default Effects") on or off
    bool SetEnhancements(const std::wstring& id, bool on);
    /**
     * One of the device's spatial_options (an index). Starts the change and returns at once (true:
     * started); Windows restarts the device's audio engine for it, which takes a moment. When it
     * is done the service posts `message`, and Update returns kDevices with the new setting read
     * back. Until then SpatialPending is true and further SetSpatial calls return false.
     */
    bool SetSpatial(const std::wstring& id, int option);
    bool SpatialPending() const;
    /// The device whose spatial sound is being switched (empty when none)
    std::wstring SpatialPendingId() const;
    /**
     * After a spatial change Windows refused (the format's app isn't installed or licensed, or the
     * device can't take it): the device and a short reason in plain words, handed out once; false
     * when there is none. Read after Update.
     */
    bool TakeSpatialRefusal(std::wstring& id, std::wstring& reason);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

/// An app's icon from its executable, about `size` pixels square, kept for the life of the
/// program (one per path); nullptr where it has none
HICON AppIcon(const std::wstring& exe_path, int size);

/// Opens Windows' own properties page for the device (its formats, levels and the rest of its
/// settings), as the user: Windows 11's page in Settings for that device where Windows has one,
/// else the device's tab in the Sound control panel. True when something was opened.
bool OpenProperties(const Device& device);
/// Opens Windows' Sound settings, or its volume mixer page
bool OpenSoundSettings();
bool OpenVolumeMixer();

} // namespace audio

#endif // AUDIO_HPP_
