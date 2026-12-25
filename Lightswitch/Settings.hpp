// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef SETTINGS_HPP_
#define SETTINGS_HPP_

#include "WinSdk.h"
#include "MemorySensors.h"

#include <string>
#include <utility>
#include <vector>

/**
 * Persistent settings (HKCU\Software\<product>), autostart and the rights model.
 *
 * Rights: this program never runs with administrator rights (it refuses to: see Main.cpp). The
 * one feature that needs them, the memory temperatures and CPU fan on the Universal Screen's stats page, is
 * a separate helper, lsw-sensors.exe, installed beside it and started by a machine-wide
 * scheduled task; this program only reads what the helper publishes. Switching the feature on
 * or off runs the helper's "install" or "uninstall" through one UAC prompt. Whether it is on
 * lives only in the task and an HKLM value the helper writes, never in HKCU.
 * Autostart is a per-user Run entry without elevation.
 */
namespace settings {

/// The language's code ("de", "en"); empty: Windows' display language (see LangUse.hpp)
std::string GetLanguage();
void SetLanguage(const std::string& code);

bool GetLinkDisplays();
void SetLinkDisplays(bool link);

/// Write an external monitor's backlight while HDR is on (off at first: most monitors ignore
/// it in HDR, so its slider is left out then)
bool GetBacklightInHdr();
void SetBacklightInHdr(bool on);

/// Lights out while the PC is locked or asleep (on unless switched off)
bool GetAutoDark();
void SetAutoDark(bool on);
/// Lights out while the monitors are off. Up to 0.11.1 that was part of the one above, so until it is
/// set by itself it is as that one is
bool GetMonitorDark();
void SetMonitorDark(bool on);

/// Experimental: the monitors can be switched off while a virtual display is used (MonitorSwitch.hpp).
/// Off unless switched on, and then nothing of it runs
bool GetMonitorSwitch();
void SetMonitorSwitch(bool on);

/// The monitors go off (MonitorSwitch.hpp) without asking whether they are to stay so. Of this PC: in no settings file
bool GetMonitorsUnasked();
void SetMonitorsUnasked(bool on);
/// The monitors are off by Lightswitch (a note about this PC, for a start after it was ended by force)
bool GetMonitorsLeftOff();
void SetMonitorsLeftOff(bool off);

/// Audio in a notification icon of its own instead of a tab of the flyout (off unless switched on)
bool GetAudioTray();
void SetAudioTray(bool on);
/// Remember audio devices: give the default devices someone chose their role back when they
/// return, and a device its volume (on unless switched off)
bool GetAudioRemember();
/**
 * Which lights turn red while the microphone is muted: 0 none, 1 + a lighting group's number
 * (lighting::Group), mic_light_everything for all of them. The keyboard at first.
 */
constexpr int mic_light_everything = 14;
int GetMicMuteLight();
void SetMicMuteLight(int value);
void SetAudioRemember(bool on);
/// The default devices chosen, newest first: `flow` 0 output, 1 input; `role` 0 the default
/// device, 1 the default communications device (device ids, as Windows names them)
std::vector<std::wstring> GetAudioChoices(int flow, int role);
void SetAudioChoices(int flow, int role, const std::vector<std::wstring>& ids);
/// The last volume (0-100) of each audio device, most recently changed first (at most 32)
std::vector<std::pair<std::wstring, int>> GetAudioVolumes();
/// The devices picked by hand and still in use, by flow and role (empty: the order decides);
/// false when nothing was stored yet, by an earlier version
bool GetAudioPicked(std::wstring (&picked)[2][2]);
void SetAudioPicked(const std::wstring (&picked)[2][2]);
/// The audio devices that could be used when Lightswitch last looked (a note about this PC, not in
/// the settings file); false when none was stored yet
bool GetAudioThere(std::vector<std::wstring>& ids);
void SetAudioThere(const std::vector<std::wstring>& ids);
void SetAudioVolumes(const std::vector<std::pair<std::wstring, int>>& volumes);
/// The Audio page's sections folded to their heading: 1 output, 2 input, 4 the volume mixer
unsigned GetAudioFolded();
void SetAudioFolded(unsigned sections);
/// Lighting in a notification icon of its own instead of a tab of the flyout (off unless switched on)
bool GetLightingTray();
void SetLightingTray(bool on);

/// Whether the first-start guide has been shown
bool GetGuideShown();
void SetGuideShown();

/// "Tell me about new versions" (off unless switched on: Lightswitch connects to nothing by itself)
bool GetTellVersions();
void SetTellVersions(bool on);
/// The version "Skip this version" was pressed for ("0.12.1"); empty for none
std::wstring GetSkippedVersion();
void SetSkippedVersion(const std::wstring& version);
/// What the look for new versions keeps on this PC. Not in the settings file.
enum class VersionNote
{
    Found,   ///< the newest version seen that is newer than the one that saw it
    Told,    ///< the last version a notice was shown for
    Looked,  ///< when GitHub last answered (Unix time)
    Running, ///< an update under way: "download 0.12.1", or "install 0.12.1" once they are being put in place
};
std::wstring GetVersionNote(VersionNote note);
/// An empty text removes the note
void SetVersionNote(VersionNote note, const std::wstring& text);

/// "HDR for programs" switched HDR on and has yet to switch it off again: kept so that it is still
/// done after Lightswitch, or the PC, was restarted meanwhile. Not in the settings file.
bool GetHdrOwed();
void SetHdrOwed(bool owed);

/// The microphones the mute hotkey has muted and nobody has switched on since (device ids), kept so
/// that it switches them on again after a restart too. Not in the settings file.
std::vector<std::wstring> GetMicsMuted();
void SetMicsMuted(const std::vector<std::wstring>& ids);

/// The scenes with a hotkey of their own, as scene_hotkeys stores them
std::vector<std::wstring> GetSceneHotkeys();
void SetSceneHotkeys(const std::vector<std::wstring>& texts);

/// This executable's full path
std::wstring ExePath();

/// The memory sensor helper (lsw-sensors.exe beside this program)
enum class SensorHelper
{
    Available,      ///< there, in a folder only administrators can change
    Missing,        ///< not there: the portable version
    Untrusted,      ///< there, but its folder can be changed by others (see `problem`)
};
/// When Available, `checked_path` gets the final path the check judged (drive-letter form, no
/// links on the way): the one path to start the helper by, never a rebuilt one
SensorHelper SensorHelperAvailability(std::wstring* problem = nullptr, std::wstring* checked_path = nullptr);
std::wstring SensorHelperPath();
/// Opens the helper's section (see MemorySensors.h) with `access`; nullptr when the helper isn't running
HANDLE OpenSensorSection(DWORD access);
/// The helper's task is installed (HKLM\SOFTWARE\Lightswitch\MemorySensors = 1, written by the helper)
bool MemorySensorsInstalled();

/// Fan control as the helper keeps it in HKLM (common/FanSettings.h); read when a menu opens, and changed
/// only by the helper itself
struct FanControl
{
    bool unlocked = false;      ///< without this it isn't shown anywhere
    int profile = 0;            ///< 0: the board decides, 1: quieter, 2: cooler
    bool other_program = false; ///< another program set the fans, so they were given back
    bool driving = false;       ///< Lightswitch sets them at the moment
    std::wstring state;         ///< in English, for the self-test's report
    std::vector<std::wstring> history;
};
FanControl GetFanControl(bool with_history = false);
/// What the helper's reset of the Universal Screen's USB port is doing, from its section (opened,
/// copied and closed again; every field judged by memsensors::ValidatePort). `running` is false
/// when no helper runs; `present` false in the result when it is one from before the port reset.
memsensors::PortReading ReadScreenPort(bool& running);

bool StartsAtSignIn();
/// Turns autostart (the per-user Run entry) on or off
void SetStartAtSignIn(bool enable);
/// At start: brings the Run entry in line with this copy (an entry left pointing at a moved
/// or deleted program, an older form without --autostart, a portable copy when this is the
/// installed one)
void RepairSignInEntry();

/// The registry hive of the logged-on user's settings: HKEY_CURRENT_USER, unless this process was
/// started in a way that leaves HKEY_CURRENT_USER pointing at the default hive (a scheduled task,
/// a service's launcher); then the user's own hive under HKEY_USERS.
HKEY UserHive();
/// The user's SID as a string ("S-1-5-21-...")
std::wstring UserSid();
} // namespace settings

#endif // SETTINGS_HPP_
