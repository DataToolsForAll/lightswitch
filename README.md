# Lightswitch

Lightswitch is a small Windows tray program that puts an HDR switch, a brightness slider for each
display and your PC's RGB lighting in one place.

<p>
  <img src="docs/images/lighting-first-start-dark.png" width="300" alt="The Lighting page on first start: devices grouped by type, every switch off">
  <img src="docs/images/lighting-many-devices-light.png" width="300" alt="The Lighting page in light mode with many devices, a notice about Corsair iCUE and one about Windows Dynamic Lighting">
  <img src="docs/images/display-page-dark.png" width="300" alt="The Display page: a brightness slider per monitor, the Night light switch, the Universal Screen's content and the HDR switch">
</p>

Version 0.9.0 is a beta. It is free and open source under the GPL (version 3 or later).

## What it does

- **HDR switch.** Click the tray icon and use the switch at the bottom, or middle-click the icon.
- **Brightness for every display.** Laptop screens use the same control as Windows. External
  monitors use DDC/CI (the monitor's own backlight setting). With HDR on, the slider sets the
  brightness of SDR content instead, because most monitors lock their backlight in HDR mode.
- **Night light switch** on the Display page, for the Night light built into Windows. Windows
  has no documented way to switch it, so Lightswitch reads and writes the state Windows keeps
  in an undocumented registry value (CloudStore `bluelightreductionstate`). It only touches the
  value when it matches the layout known from Windows 11, and hides the switch otherwise, so a
  future Windows update may make the switch disappear. On some displays Night light has no
  visible effect while HDR is on; the switch says so.
- **One place for RGB lighting.** Devices are listed by type (motherboard, memory, graphics
  card, fans and strips, keyboard, mouse and so on), each with its own switch. Five effects:
  off, static colour, breathing, colour cycle and rainbow wave. A colour can be set for
  everything, for a group or for one zone; a saturation slider takes it from white to the
  full colour. Ten slots keep colours of your own, the same in every colour editor: click an
  empty slot to save the current colour, right-click a slot to replace or remove it. A header
  that chains several fans can be split into a row per fan (Lighting setup, **Split…**), each
  with its own switch and colour.
- **Presets.** Save the current lighting under a name and bring it back from the tray menu.
- **Lian Li Universal Screen.** Show a picture, a GIF or a live stats page (clock, CPU, graphics
  card, memory, network) on the 8.8 inch screen.
- **Hands devices back.** When you switch a device off, or quit, each device goes back to its
  own software.
- **`lsw` command-line tool** to switch HDR from scripts: `lsw hdr on`, `lsw hdr off`,
  `lsw hdr toggle`, `lsw hdr status`.

<img src="docs/images/stats-page.jpg" width="900" alt="The stats page on the Lian Li Universal Screen: clock, CPU, graphics card, memory and network tiles">

## Download and install

Get the latest version from the [Releases page](../../releases/latest). There are two files:

- **`Lightswitch-0.9.0-Setup.exe`**, the installer. It installs for all users under Program
  Files and asks for administrator rights once (a UAC prompt) to do that. It upgrades an
  earlier version in place and adds an uninstaller to Settings > Apps.
- **`Lightswitch-0.9.0-portable.zip`**. Unzip it anywhere and run `Lightswitch.exe`. Nothing is
  installed. Everything works except memory temperatures, whose helper comes only with the
  installer (see [Administrator rights](#administrator-rights)).

You need 64-bit Windows 10 version 1803 or newer, or Windows 11.

**The files are not signed.** Lightswitch has no code-signing certificate, so Windows SmartScreen
will show "Windows protected your PC" the first time you run the installer or the program. To
go ahead, click **More info**, then **Run anyway**. The warning means only that Windows does not
know who published the file. It does not mean that anything bad was found. If you would rather
check first:

- Compare the file's checksum with the SHA-256 shown next to it on the release page. In
  PowerShell: `Get-FileHash .\Lightswitch-0.9.0-Setup.exe`.
- Or build it yourself from this source: see [docs/BUILDING.md](docs/BUILDING.md). This
  repository's [GitHub Actions workflow](.github/workflows/build.yml) also builds the installer
  and the zip from source for every release tag, with public logs.

## First start

Lightswitch appears as an icon in the notification area (you may need to open the arrow next to
the clock to see it).

- **Click** the icon to open the flyout. The **Display** page has the brightness sliders. The
  **Lighting** page lists the lighting devices that were found.
- **Middle-click** switches HDR on or off.
- **Right-click** opens the menu: Lighting setup, presets, display options, start when signing
  in, memory temperatures, the diagnostics log, quit.

**Nothing is controlled until you switch it on.** On first start the master Lighting switch and
every device switch are off, and each device keeps its own lighting. Switch on the devices you
want Lightswitch to drive. A short guide is shown once; it offers to start Lightswitch when you
sign in, and that box is not ticked.

## What it works with

Lightswitch reaches hardware in four ways: Windows itself for displays, Windows Dynamic Lighting,
OpenRGB, and its own drivers for a few devices. [docs/DEVICES.md](docs/DEVICES.md) has the full
coverage page.

### Tested during development

These devices were used while Lightswitch was being written:

- **Razer:** BlackWidow V4 Pro, Mouse Dock Pro, Strider Chroma, Pro Type Ergo, Viper V3 Pro
  (through its wireless dongle), Basilisk V3 Pro
- **Alienware:** AW3225QF and AW2725QF monitors (lighting and brightness; the AW2725QF with its
  key file, see below)
- **Lian Li:** Strimer Wireless with the SL V3 wireless receiver, and the 8.8 inch Universal
  Screen (its LED ring and its LCD)
- **Through OpenRGB:** a Gigabyte X870E Aorus Pro Ice motherboard, G.SKILL DDR5 memory and a
  Gigabyte GeForce RTX 5080 graphics card

### Expected to work

These are not tested by us, but they go through the same code paths:

| Ecosystem | How Lightswitch reaches it |
|---|---|
| MSI, ASUS, Gigabyte / Aorus, ASRock motherboards and graphics cards | OpenRGB |
| Memory with RGB (most DDR4 and DDR5 kits) | OpenRGB |
| Corsair, SteelSeries, HyperX, NZXT, Cooler Master, Thermaltake, EVGA | OpenRGB |
| Logitech, ASUS ROG peripherals | OpenRGB; newer devices also through Windows Dynamic Lighting |
| Keychron and other QMK keyboards | OpenRGB |
| Razer keyboards, mice, mats and docks | Lightswitch's own Razer driver, Razer Synapse's Chroma SDK, or OpenRGB |
| Lian Li hubs and wired Strimers | OpenRGB |
| Alienware AW3423DWF monitor | Lightswitch's own driver |
| Any device that supports Windows Dynamic Lighting | Windows Dynamic Lighting |
| Any HDR display; any monitor with DDC/CI turned on | Windows (HDR, brightness) |

Check your device in [OpenRGB's supported device list](https://openrgb.org/devices.html). Some
limits apply:

- Devices that OpenRGB cannot set LED by LED (it calls this "direct control") can only run their
  own built-in effects. Lightswitch shows those effects for the device instead of its own five.
- Memory and motherboard lighting needs OpenRGB's low-level driver, which needs administrator
  rights on OpenRGB's side. See OpenRGB's own documentation.
- If a vendor program (Corsair iCUE, ASUS Armoury Crate, MSI Center, Gigabyte Control Center,
  Razer Synapse, Logitech G HUB, SteelSeries GG, NZXT CAM, Lian Li L-Connect, SignalRGB and
  others) is running, it fights Lightswitch for the device. This is the most common reason that
  "it doesn't work". Lightswitch names the program on the Lighting page when it sees one.

### Not supported, and known limits

- **Alienware AW2725QF:** its lighting needs a key file that comes with Alienware Command
  Center. Lightswitch does not ship it. It reads the file from an installed Alienware Command
  Center, or from `%APPDATA%\Lightswitch\keys\AW2725QF.bin` if you copy it there. Without it,
  the monitor is listed with no switch.
- **Smart lights** (Nanoleaf, Govee, WLED, Philips Hue and similar) are not supported.
- **One program per device.** Only one program can drive a device at a time. Switch a device on
  in Lightswitch or in its vendor program, not both.
- **One Lian Li wireless receiver.** A second SL V3 receiver pair is ignored.

## Device support comes from OpenRGB

For most hardware, Lightswitch does not talk to the device itself. It talks to
[OpenRGB](https://openrgb.org), a separate open-source project that supports thousands of
devices. **Lightswitch is not affiliated with or endorsed by OpenRGB.** If Lightswitch is useful
to you, please consider supporting OpenRGB, because its developers do the device work.

OpenRGB is not included. If Lightswitch finds hardware that only OpenRGB can reach and OpenRGB is
missing, the Lighting page offers **Install OpenRGB**. After you confirm, it runs
`winget install OpenRGB.OpenRGB` (or opens openrgb.org if winget is not there). If OpenRGB is
already running, Lightswitch connects to it. If it is installed under Program Files but not
running, Lightswitch starts it in the background, without a window, once you switch lighting on,
and stops that copy when Lightswitch quits. An OpenRGB you started yourself, or one that runs as
a Windows service, is left running.

**Is it an OpenRGB problem or a Lightswitch problem?** Quit Lightswitch and open OpenRGB's own
window. If the device is missing there, or does not change colour from there, report it to
[OpenRGB](https://gitlab.com/CalcProgrammer1/OpenRGB/-/work_items). If it works in OpenRGB but
not in Lightswitch, report it [here](../../issues/new/choose).

## What it does not do yet

- It is not code-signed (see above).
- No fan or pump speed control, no per-key lighting editor, no music or screen-reactive effects.
- No OpenRGB bundled in the installer. You install OpenRGB yourself, or with the button.
- Lightswitch leaves devices that Windows Dynamic Lighting is using to Windows. Turn Dynamic
  Lighting off for a device if you want Lightswitch to drive it.
- English only. Screen readers see only the window title, not the controls in the flyout.
- Memory temperatures on the stats page work only for DDR5 on AMD chipsets, with
  [PawnIO](https://pawnio.eu) and OpenRGB installed, and only in the installed version.

## Administrator rights

Lightswitch never runs with administrator rights. Started with "Run as administrator", it
starts itself again as you. Sign-in start is a plain per-user entry.

- **Memory temperatures** shows the memory temperature on the Universal Screen's stats page.
  Reading the memory sensors needs administrator rights, so it is done by a small separate
  helper, `lsw-sensors.exe`, that reads those sensors and nothing else. It is off by default and
  comes only with the installer. Ticking it in the menu shows one UAC prompt, which installs a
  scheduled task that starts the helper at sign-in; unticking it removes the task (one prompt).
  Lightswitch itself only reads the numbers the helper publishes.
- Restarting OpenRGB when OpenRGB runs as a Windows service asks for rights each time you press
  it.
- Installing and uninstalling need rights (one UAC prompt each). The uninstaller leaves your
  settings and log in place and tells you where they are.

Lightswitch makes no internet connections. It talks to OpenRGB on this PC only (127.0.0.1). The
only download is the OpenRGB install that you confirm, which winget does.

Details, including everything Lightswitch writes and where:
[docs/HOW-IT-USES-RIGHTS.md](docs/HOW-IT-USES-RIGHTS.md). To report a security problem, see
[SECURITY.md](SECURITY.md).

## If a device does not work

Please send a self-test report. It only reads: nothing is sent to any device and no setting
changes.

1. Open a Command Prompt.
2. Run the self-test. For the installed copy:

   ```
   "C:\Program Files\Lightswitch\Lightswitch.exe" --selftest "%USERPROFILE%\Desktop"
   ```

   For the portable copy, run `Lightswitch.exe --selftest "%USERPROFILE%\Desktop"` in its folder.
   Use a Command Prompt that is not "Run as administrator"; the self-test does not run with
   administrator rights.
3. Wait about half a minute. The flyout opens for a moment while it runs. A file
   `selftest.txt` appears on your desktop, with a few `selftest-*.png` preview pictures (drawn
   off screen: they show only Lightswitch's flyout).
4. Open `selftest.txt` and read it. Every line of it goes through one filter that removes user
   names, the PC name, paths under your user folder, account SIDs, serial numbers, MAC
   addresses, USB instance ids and device paths (only vendor and product ids are kept), but
   check before you share it.
5. [Open a device report](../../issues/new/choose) and attach `selftest.txt` (the pictures are
   not needed). Say what you expected and what happened.

[docs/DEVICES.md](docs/DEVICES.md#reading-a-self-test-report) explains what the report contains.

## Credits

Lightswitch builds on the work of others. The main ones:

- [OpenRGB](https://openrgb.org): device support for most hardware, the Alienware AW3423DWF
  login, and the protocol Lightswitch uses to talk to it.
- [openrgb-wireless-strimer-plugin](https://github.com/dejaeghered/openrgb-wireless-strimer-plugin)
  by dejaeghered: the Lian Li wireless receiver code.
- [lian-li-linux](https://github.com/sgtaziz/lian-li-linux) by sgtaziz: the Universal Screen
  protocol.
- [OpenRazer](https://github.com/openrazer/openrazer): the Razer protocol.
- [libusb](https://libusb.info) and [tinyuz](https://github.com/sisong/tinyuz).

The full list is in [CREDITS.md](CREDITS.md). Licence texts of the parts shipped with the program
are in [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt).

## Code signing policy

Releases are not signed yet; the project intends to apply for free code signing for open-source
projects. Releases are built only by this repository's GitHub Actions workflow, from the public
source, on GitHub-hosted runners. The maintainer, [Data Tools for All](https://datatoolsforall.com), is
the author, reviewer and approver. This program will not transfer any information to other
networked systems unless specifically requested by the user or the person installing or
operating it. The full policy, with what was checked, is in
[docs/CODE-SIGNING-POLICY.md](docs/CODE-SIGNING-POLICY.md).

## Licence

Lightswitch is free software under the GNU General Public License, version 3 or (at your option)
any later version. See [LICENSE](LICENSE).

Contributions are welcome: see [CONTRIBUTING.md](CONTRIBUTING.md). Changes are listed in
[CHANGELOG.md](CHANGELOG.md).
