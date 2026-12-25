// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// Numbers of the resources in Resources.rc. Plain #defines, because the resource compiler
// reads this file too.

#pragma once

// Icons. The program icon has the lowest number: Explorer shows that one for the executable.
#define ICO_PROGRAM                   1
// The notification icon says whether HDR is on: the yellow sun, or the same sun in grey
#define ICO_TRAY_HDR_ON_DARK          2 /* light glyph, for a dark or colored taskbar */
#define ICO_TRAY_HDR_ON_LIGHT         3 /* dark glyph, for a light taskbar */
#define ICO_TRAY_HDR_OFF_DARK         4
#define ICO_TRAY_HDR_OFF_LIGHT        5

// The notification icon's menu (its first popup is the menu that is shown)
#define MENU_TRAY                     20

// Menu commands, sent as WM_COMMAND. The installer posts CMD_QUIT to a running copy before it
// replaces the files: keep installer/Lightswitch.nsi in step if this number ever changes.
// (0x6000-0x65FF is taken by the lighting presets, see Presets.hpp.)
#define CMD_QUIT                      0x4001
#define CMD_HDR                       0x4010
// (the three display commands are no longer in the menu: the flyout's controls post them)
#define CMD_MONITORS                  0x4011 /* the monitors off, or on again, while a virtual display is used */
#define CMD_EXPERIMENTAL_MONITORS     0x4012 /* whether the monitors can be switched at all */
#define CMD_LINK_DISPLAYS             0x4020
#define CMD_REDETECT                  0x4023
#define CMD_WINDOWS_DISPLAY_SETTINGS  0x4024
#define CMD_SOUND_SETTINGS            0x4025 /* Windows' Sound settings, from the audio icon's menu */
#define CMD_VOLUME_MIXER              0x4026 /* Windows' volume mixer, from the audio icon's menu */
#define CMD_LIGHTING_PAGE             0x4030
#define CMD_LIGHTING_SETUP            0x4031
#define CMD_SCREEN_PICTURE            0x4032
#define CMD_SCREEN_BACKGROUND         0x4033
#define CMD_SCREEN_STATS              0x4034
#define CMD_AUDIO_PAGE                0x4035 /* the Audio tab, or the audio icon's flyout while audio has its own icon */
#define CMD_ZONE_SETUP                0x4038 /* the devices window, at the zone a flyout row asked for */
#define CMD_KEY_COLORS                0x4039 /* the Key colors window, for the zone a flyout row asked for */
#define CMD_SMART_LIGHTS              0x403A /* the lights on the home network: find, pair, add, forget */
#define CMD_GUIDE                     0x4040
#define CMD_OPEN_LOG                  0x4041
#define CMD_SELFTEST                  0x4042
#define CMD_WEB_GUIDE                 0x4043 /* the whole guide, in the browser */
#define CMD_WEB_RELEASES              0x4044 /* "Look for a new version": asks GitHub, in a window of the program's own */
#define CMD_ABOUT                     0x4045
#define CMD_SIGN_IN_START             0x4050
#define CMD_MEMORY_TEMPS              0x4051
#define CMD_HOTKEYS                   0x4052
#define CMD_HDR_PROGRAMS              0x4053
#define CMD_EXPORT_SETTINGS           0x4054
#define CMD_IMPORT_SETTINGS           0x4055
#define CMD_SCENE_TIMES               0x4056
#define CMD_AUTO_DARK                 0x4057
#define CMD_BACKLIGHT_IN_HDR          0x4058
#define CMD_AUDIO_TRAY                0x4059 /* audio in a notification icon of its own, or back */
#define CMD_LIGHTING_TRAY             0x405A /* lighting in a notification icon of its own, or back */
#define CMD_AUDIO_REMEMBER            0x405B /* give chosen default audio devices their role back */
#define CMD_TELL_VERSIONS             0x405C /* look for new versions once a week, and say so */
#define CMD_MONITOR_DARK              0x405D /* lights out while the monitors are off */
/* Which lights show a muted microphone in red: CMD_MIC_LIGHT_BASE + settings::GetMicMuteLight() */
#define CMD_MIC_LIGHT_BASE            0x4060
#define CMD_MIC_LIGHT_LAST            0x406E
/* Who runs the PC's fans (in the menu only while fan control is unlocked, see common/FanSettings.h) */
#define CMD_FANS_BOARD                0x4080
#define CMD_FANS_QUIETER              0x4081
#define CMD_FANS_COOLER               0x4082
#define CMD_FANS_STATE                0x4083 /* a line that says why the board runs them, never enabled */
/* "Not available on this PC" (menus::NotAvailable): each says what would make it available */
#define CMD_MISSING_HDR               0x4070
#define CMD_MISSING_LIGHTS            0x4071
#define CMD_MISSING_SCREEN            0x4072
#define CMD_MISSING_SENSORS           0x4073
#define CMD_MISSING_NIGHT             0x4074
#define CMD_MISSING_DISPLAYS          0x4075
/* The Language submenu (LangUse.hpp): Automatic, English, then the others by name */
#define CMD_LANGUAGE_FIRST            0x4100
#define CMD_LANGUAGE_LAST             0x413F

// Strings, by where they are shown
#define TXT_PRODUCT                   300
#define TXT_WINDOWS_TOO_OLD           301
// the notification icon: tooltip, balloon and menu
#define TXT_TIP_HDR_ON                310
#define TXT_TIP_HDR_OFF               311
#define TXT_TIP_NO_HDR                312
#define TXT_TIP_BRIGHTNESS_UNKNOWN    313
#define TXT_HDR_SWITCH_FAILED         314
#define TXT_TIP_SDR_NITS              315
#define TXT_TIP_BACKLIGHT             316
// the flyout
#define TXT_BRIGHTNESS                320
#define TXT_ALL_DISPLAYS              321
#define TXT_MONITOR_BACKLIGHT         324
#define TXT_SDR_NITS                  326
#define TXT_FIXED                     327
#define TXT_DDC_OFF                   328
#define TXT_DETECTING                 329
#define TXT_NO_DISPLAYS               330
#define TXT_HDR_LABEL                 331
#define TXT_STATE_ON                  332
#define TXT_STATE_OFF                 333
#define TXT_STATE_UNAVAILABLE         334
#define TXT_STATE_SWITCHING           335
#define TXT_SDR_CONTENT               336
#define TXT_TAG_HDR_ON                337
#define TXT_TAG_HDR_OFF               338
#define TXT_TAG_NO_HDR                339
#define TXT_FIXED_HDR_ON              340
#define TXT_DDC_OFF_ALL               341
#define TXT_PRIMARY                   342
#define TXT_SECONDARY                 343
#define TXT_MIXED                     344
#define TXT_LINK_DISPLAYS             345
#define TXT_REDETECT                  346
#define TXT_NIGHT_LIGHT               347
#define TXT_LIGHTING                  348
#define TXT_VIRTUAL                   349
#define TXT_VIRTUAL_ALL               350
#define TXT_DUPLICATED                352
