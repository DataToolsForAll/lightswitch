# Lightswitch

Lightswitch puts an HDR switch, a brightness slider for every display, a Night light switch,
audio controls and your PC's RGB lighting behind one tray icon. It can also show a live stats
page on a small USB display.

It is free and open source, with no account, no ads and no internet connection of its own.
Version 0.11 is a beta, tested on one PC. [Download it](#download-and-install).

<p>
  <a href="docs/images/display-page-dark.png"><img src="docs/images/display-page-dark.png" height="220" align="top" alt="The Display page: each monitor with its brightness slider, and the HDR, Night light and Lighting switches"></a>
  <a href="docs/images/lighting-page-dark.png"><img src="docs/images/lighting-page-top-dark.png" height="220" align="top" alt="The Lighting page: colors, effects and the first group of devices"></a>
  <a href="docs/images/lighting-setup.png"><img src="docs/images/lighting-setup.png" height="220" align="top" alt="The Lighting setup window: every device and zone with its switch and LED count"></a>
</p>

The Lighting page and Lighting setup show the developer's own PC.

## What it does

- **HDR switch** in the flyout, or middle-click the tray icon. **HDR for programs** turns HDR
  on while a program you list runs.
- **Brightness for every display.** Laptop screens, and monitors with DDC/CI. One slider each,
  or one for all.
- **Night light switch** for the Night light built into Windows.
- **Audio in the tray.** Volume, mute, default devices (remembered when they reconnect), per-app device routing, enhancements, spatial sound and each app's volume. In the flyout or in an icon of its own.
- **RGB lighting in one place.** Every device, grouped by type, with its own switch and color. Seven effects, among them **Screen** (follows the display) and **Heat** (follows the GPU or CPU temperature).
- **Scenes.** Save a lighting and audio set-up and bring it back from the menu, at a set time, or on events (a program starting or closing, lock/unlock, or an audio device connecting).
- **Lights out.** The lights go dark when the PC is locked or asleep or the displays go off, and
  come back when you return. Signing out and shutting down leave them dark too.
- **Hotkeys** for lighting, HDR, scenes and microphone mute, in every program.
- **Small USB display.** Show a picture, a GIF or a live stats page.
- **Export and import** all your settings as one text file.
- **Hands devices back.** Quit, and each device goes back to its own software.
- **`lsw` command** to switch HDR from scripts: `lsw hdr on`, `off`, `toggle` or `status`.

<p>
  <a href="docs/images/audio-page-dark.png"><img src="docs/images/audio-page-top-dark.png" height="260" align="top" alt="The Audio page: the output volume, Enhancements, Spatial sound and the output devices, with the default one marked"></a>
  <a href="docs/images/audio-page-dark.png"><img src="docs/images/audio-mixer-dark.png" height="260" align="top" alt="The volume mixer on the Audio page: a slider for each app playing sound, and System sounds"></a>
  <a href="docs/images/lighting-own-icon-dark.png"><img src="docs/images/lighting-own-icon-dark.png" height="260" align="top" alt="The Lighting page opened from a tray icon of its own, with Back into Lightswitch at the foot"></a>
</p>

The Audio page with its volume mixer, and Audio or Lighting in a tray icon of their own. The mouse wheel over an icon sets the volume, the lighting or the displays' brightness. New in 0.11: remembered audio devices, per-app routing, microphone levels and mute hotkey, Nova Lite headset controls, **Screen** colors, CPU **Heat**, event-driven scenes, and direct Razer brightness.

<img src="docs/images/stats-page.jpg" width="700" alt="The stats page on a small USB display, with sample readings: clock, CPU, graphics card, memory and network">

The stats page, with sample readings.

## Download and install

Get it from the [Releases page](../../releases/latest). It needs 64-bit Windows 10 (version 1803
or newer) or Windows 11.

- **`Lightswitch-<version>-Setup.exe`** installs for all users and asks for administrator rights
  once. It upgrades an earlier version in place.
- **`Lightswitch-<version>-portable.zip`** installs nothing: extract all its files to a folder
  and run `Lightswitch.exe`. It lacks only the sensor helper, which reads the memory and
  mainboard sensors for the stats page and resets the display's USB port when the
  screen drops off.

**Windows will warn you.** The files are not code-signed yet, so SmartScreen shows "Windows
protected your PC". Click **More info**, then **Run anyway**. It means Windows does not know the
publisher, not that anything bad was found.

To check a file, compare `Get-FileHash .\Lightswitch-<version>-Setup.exe` (in PowerShell) with
`SHA256SUMS.txt` on the release page, or [build it yourself](docs/BUILDING.md).

Lightswitch does not check for updates by itself. **Look for a new version** in its menu, under
**Help and troubleshooting**, opens the release page in your browser, or choose **Watch** >
**Custom** > **Releases** at the top of this page to hear of one. [How to update](docs/GUIDE.md#install-and-update).

## First start

Lightswitch sits in the notification area: a yellow sun while HDR is on, grey while it is off.
Click it for the flyout, middle-click to switch HDR, right-click for the menu.

**Nothing changes until you switch it on.** At first every lighting switch is off and each
device keeps its own lighting. Switch on the ones you want Lightswitch to drive.

The [guide](docs/GUIDE.md) explains every page and setting.

## What it works with

HDR works with any display that can do HDR; brightness with laptop screens and monitors with
DDC/CI turned on. Lighting works through Windows Dynamic Lighting, through
[OpenRGB](https://openrgb.org), and through Lightswitch's own drivers for some Razer, Lian Li and
Alienware devices. That covers most brands: check yours in [docs/DEVICES.md](docs/DEVICES.md).

**Tested during development:**

- **Razer:** BlackWidow V4 Pro, Mouse Dock Pro, Strider Chroma, Pro Type Ergo, Viper V3 Pro
  (through its wireless dongle), Basilisk V3 Pro
- **Alienware:** AW3225QF and AW2725QF monitors (lighting and brightness; the AW2725QF needs a
  key file from Alienware Command Center)
- **Lian Li:** Strimer Wireless with the SL V3 wireless receiver, and the 8.8 inch Universal
  Screen (its LED ring and its LCD)
- **Through OpenRGB:** a Gigabyte X870E Aorus Pro Ice motherboard, G.SKILL DDR5 memory and a
  Gigabyte GeForce RTX 5080 graphics card

OpenRGB is a separate project and is not included; the Lighting page offers to install it when
it is needed. Lightswitch is not affiliated with or endorsed by OpenRGB. If Lightswitch is useful
to you, please consider supporting OpenRGB, whose developers do the device work.

## If a device does not work

1. **Close other lighting programs** (iCUE, Armoury Crate, Synapse, L-Connect, SignalRGB). They
   fight Lightswitch for the device; this is the most common cause. The Lighting page names them.
2. **Try it in OpenRGB.** Quit Lightswitch and open OpenRGB. If it fails there too, report it to
   [OpenRGB](https://gitlab.com/CalcProgrammer1/OpenRGB/-/work_items).
3. **Send a self-test report.** Gear > **Run the self-test**. It only reads. Look through
   `selftest.txt`, then attach it to a [device report](../../issues/new/choose).
   [More on the self-test](docs/GUIDE.md#sending-a-self-test-report).

## Administrator rights

Lightswitch itself never runs with administrator rights. These ask for them:

- the installer and the uninstaller;
- **Memory temperatures and CPU fan**, an optional sensor helper (installed copy only), when you
  switch it on or off;
- **Reconnect** for the USB display, **Restart OpenRGB** for an OpenRGB service, and
  **Close them** for a lighting program's services, each time;
- **Install OpenRGB**, through winget, which asks for its own rights.

Details: [docs/HOW-IT-USES-RIGHTS.md](docs/HOW-IT-USES-RIGHTS.md). Security problems:
[SECURITY.md](SECURITY.md).

## Remove it

- **Installed:** Settings > Apps > Installed apps > Lightswitch > Uninstall.
- **Portable:** untick **Start when signing in** if you ticked it, quit, and delete the folder.

Both leave your settings and the log. [How to remove those too](docs/GUIDE.md#removing-it).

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

Releases are not signed yet; Data Tools for All intends to apply to SignPath Foundation for free
code signing of open-source projects once this first public release is out. Releases are built
only by this repository's GitHub Actions workflow, from the public source, on GitHub-hosted
runners. Data Tools for All is the author, reviewer and approver. This program will not
transfer any information to other networked systems unless specifically requested by the user or
the person installing or operating it. The full policy, with what was checked, is in
[docs/CODE-SIGNING-POLICY.md](docs/CODE-SIGNING-POLICY.md); what an unsigned download means is in
[docs/UNSIGNED-BUILDS.md](docs/UNSIGNED-BUILDS.md).

## Licence

Lightswitch is free software under the GNU General Public License, version 3 or (at your option)
any later version. See [LICENSE](LICENSE).

Contributions are welcome: see [CONTRIBUTING.md](CONTRIBUTING.md). Changes are listed in
[CHANGELOG.md](CHANGELOG.md).

## Support and contact

Lightswitch is made by [Data Tools for All](https://datatoolsforall.com) and is free.
Questions and problems: [open an issue](https://github.com/DataToolsForAll/lightswitch/issues) or
write to support@datatoolsforall.com.
