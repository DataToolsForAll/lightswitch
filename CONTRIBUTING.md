# Contributing to Lightswitch

Thank you for helping. The most useful thing most people can do is tell us how Lightswitch
behaves on their hardware.

## Reporting a device

Use the **Device report** form under [Issues](../../issues/new/choose). It asks for:

1. **The self-test report.** Right-click the tray icon and choose **Help and
   troubleshooting** > **Run the self-test**. After about half a minute, `selftest.txt` opens;
   it is in `%LOCALAPPDATA%\Lightswitch`, beside the log (or in `%TEMP%\Lightswitch` when that
   folder can't be written). Or run
   `"C:\Program Files\Lightswitch\Lightswitch.exe" --selftest "%USERPROFILE%\Desktop"` in a
   Command Prompt (for the portable copy, run `Lightswitch.exe --selftest "%USERPROFILE%\Desktop"`
   in its folder), and `selftest.txt` appears on your desktop. The self-test only reads: it
   sends nothing to any device. Read the file before you attach it.
   [docs/DEVICES.md](docs/DEVICES.md#reading-a-self-test-report) explains what is in it.
2. **The exact device model** and how it is connected (USB, a wireless receiver, a motherboard
   header, through OpenRGB).
3. **What you expected, and what happened.** For example: "the keyboard is listed but stays
   on Synapse's effect when I switch it on".
4. **Other lighting programs** running at the same time (iCUE, Armoury Crate, Synapse, G HUB,
   SignalRGB and so on), and the OpenRGB version if you use it.

If a device that goes through OpenRGB does not work, first check it in OpenRGB's own window
(quit Lightswitch first). If it fails there too, the problem is OpenRGB's; please report it to
[OpenRGB](https://gitlab.com/CalcProgrammer1/OpenRGB/-/work_items) instead.

Reports that a device **works** are welcome too. They are how the "tested" list in the README
grows.

## Reporting a bug or asking for a feature

Use the **Bug report** or **Feature request** form. For a bug, say what you did, what you
expected and what happened, and attach the self-test report or the end of the log
(`%LOCALAPPDATA%\Lightswitch\Lightswitch.log`, or Help and troubleshooting > "Open diagnostics
log" in the menu).

Security problems go through private reporting instead. See [SECURITY.md](SECURITY.md).

## Proposing a change

1. For anything larger than a small fix, open an issue first, so we can agree on the approach.
2. Build it as described in [docs/BUILDING.md](docs/BUILDING.md). The build must stay free of
   warnings.
3. Keep the change focused: one fix or feature per pull request.
4. Test it on your own hardware, and say in the pull request what you tested and on what. Run
   the self-test and check that nothing in it got worse.
5. Fill in the pull request template.

New source files start with `// SPDX-License-Identifier: GPL-3.0-or-later` and
`// Copyright (C) 2026 Lightswitch contributors`. Files adapted from another project keep that
project's notices (see CREDITS.md). By sending a pull request you agree that your contribution
is published under the GPL, version 3 or later.

## Rules for device code

These rules protect people's hardware. A pull request that breaks one of them cannot be merged.

- **Never write to a device that has not been identified.** A device is identified by its
  vendor and product id and by answering the way that device is known to answer, or by being
  in an explicit list of known devices. Listing devices only reads. Nothing is sent to a device
  until the user has switched it on.
- **Do not write to a device's stored settings** (its flash or saved profiles) unless that is
  the only way the device works, and then say so in the pull request.
- **Hand the device back** when it is switched off and when the program quits.
- **Read-only modes stay read-only.** `--selftest`, `--render-flyout` and `--render-stats` must
  never send anything to a device or change a setting.
- **The tray program never gets administrator rights.** Do not add a way for it to ask for
  them. Anything that truly needs them belongs in `lsw-sensors.exe`, which takes no input and
  does fixed jobs only: it reads the memory, mainboard and CPU sensors, it resets the one USB port
  the Universal Screen sits on when the screen drops off USB, at most 27 times in a day, and it
  holds fan control, which is [locked](docs/HOW-IT-USES-RIGHTS.md#fan-control-locked). Discuss
  it first.

## Where protocol knowledge comes from

Every device-protocol contribution must say, in the pull request and in a comment at the top of
the file, **where the protocol knowledge came from and under what licence**. For example:
"packet layout from OpenRGB's FooController (GPL-2.0-or-later)", or "captured from my own
device with USBPcap while the vendor app changed colors".

- Code adapted from another project must have a licence compatible with GPL-3.0-or-later, and
  its copyright notice must be kept. Add it to `CREDITS.md`, and to `THIRD-PARTY-NOTICES.txt`
  if it is not under the GPL.
- Do not submit code, keys, tables or firmware taken from a vendor's proprietary software or
  SDK unless its licence allows it. Lightswitch does not ship the Alienware AW2725QF key for this
  reason.
- Protocol facts learned from your own captures of your own device are fine. Say so.

## Translations

Lightswitch is in English for now. It is ready for other languages, and one is added as soon as its
texts are complete and a native speaker has read them. Help with that is very welcome.

Each language is one text file, `Lightswitch/lang/<code>.txt`. Under every English text (`en:`)
comes its translation; an empty one shows the English.

```
# a button
en: Look for displays again
de: Erneut nach Bildschirmen suchen
```

- `%1`, `%2` are values (a name, a number). Keep them all, in any order.
- `&` stands before the letter that opens a menu item with the keyboard. Choose a different one for
  each item of a menu.
- `one|many` has the forms for a number: as many as the top of your file says.
- Short is better than literal. Notes with `max 14` give the letters that fit.

**To try yours without building anything**, put the file in `%APPDATA%\Lightswitch\lang` and choose it
under **Language**, which then appears in the settings menu. After a change, choose it again. **Help and
troubleshooting** > **Open diagnostics log** lists the lines that have a mistake.

**To start a new language:** `python tools/lang.py new sv Svenska`. A finished one is named in
`LANGUAGES_FINISHED` in `Lightswitch/CMakeLists.txt`, and in `installer/Lightswitch.nsi`. `python tools/lang.py check` finds
mistakes, missing texts and texts that are probably too long.

In the source, every text people see is `T(L"...")`, with values through `lang::Fill`. See the top of
`Lang.hpp`, and run `python tools/lang.py update` after adding or changing one. The log, the self-test
report and `lsw` stay in English.
