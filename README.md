# Lightswitch

Lightswitch puts an HDR switch, a brightness slider for every display, a Night light switch,
audio controls and your PC's RGB lighting behind one tray icon. It can also light the smart lights
in your room and show a live stats page on a small USB display.

It is free and open source, with no account, no ads and no tracking. It connects to the
internet only to look for a new version, when you ask it to or let it do so once a week
([details](#what-it-connects-to)).
Version 0.12 is a beta, tested on one PC. [Download it](#download-and-install).

<p>
  <a href="docs/images/display-page-dark.png"><img src="docs/images/display-page-dark.png" height="220" align="top" alt="The Display page: each monitor with its brightness slider, and the HDR, Night light and Lighting switches"></a>
  <a href="docs/images/lighting-page-dark.png"><img src="docs/images/lighting-page-top-dark.png" height="220" align="top" alt="The Lighting page: colors, effects and the first group of devices"></a>
  <a href="docs/images/lighting-setup.png"><img src="docs/images/lighting-setup.png" height="220" align="top" alt="The Lighting setup window: every device and zone with its switch and LED count"></a>
</p>

The Lighting page and Lighting setup show the developer's own PC.

## What it does

- **HDR switch** in the flyout, or middle-click the tray icon. **HDR for programs** turns HDR
  on while a program you list runs.
- **Brightness for every display.** Laptop screens, and most monitors (they need DDC/CI, a setting
  in the monitor's own menu that is usually on). One slider each, or one for all.
- **Night light switch** for the Night light built into Windows.
- **Audio in the tray.** Volume, mute, default devices (remembered when they reconnect), per-app
  device routing, enhancements, spatial sound and each app's volume. In the flyout or in an icon of
  its own.
- **RGB lighting in one place.** Every device, grouped by type, with its own switch and color. Nine
  effects, among them **Screen** (follows the display) and **Heat** (follows the GPU or CPU
  temperature).
- **Music effects.** **Beat** and **Spectrum** follow whatever plays on the PC, from any app.
- **Key colors.** Give single keys, or single LEDs, a color of their own.
- **Smart lights.** WLED, Philips Hue, Nanoleaf and Govee lights on your home network, without a
  cloud service. Tried with simulated lights only so far.
- **Scenes.** Nine ready-made ones, and your own. They come on from the menu, at a set time, or on
  events (a program starting or closing, lock and unlock, or an audio device connecting).
- **Lights out.** The lights go dark when the PC is locked or asleep or the displays go off, and
  come back when you return. Signing out and shutting down leave them dark too.
- **Hotkeys** for lighting, HDR, scenes and microphone mute, in every program.
- **Small USB display.** Show a picture, a GIF or a live stats page.
- **Export and import** all your settings as one text file.
- **Hands devices back.** Quit, and each device goes back to its own software.
- **`lsw` command** for scripts: `lsw hdr on`, `lsw scene "Warm white"`, `lsw lights off`,
  `lsw brightness 40`.
- **Screen readers** such as Narrator and NVDA can read and use the flyout.

<p>
  <a href="docs/images/audio-page-dark.png"><img src="docs/images/audio-page-top-dark.png" height="260" align="top" alt="The Audio page: the output volume, Enhancements, Spatial sound and the output devices, with the default one marked"></a>
  <a href="docs/images/audio-page-dark.png"><img src="docs/images/audio-mixer-dark.png" height="260" align="top" alt="The volume mixer on the Audio page: a slider for each app playing sound, and System sounds"></a>
  <a href="docs/images/lighting-own-icon-dark.png"><img src="docs/images/lighting-own-icon-dark.png" height="260" align="top" alt="The Lighting page opened from a tray icon of its own, with Back into Lightswitch at the foot"></a>
  <a href="docs/images/key-colors-dark.png"><img src="docs/images/key-colors-dark.png" height="260" align="top" alt="The Key colors window: a keyboard with single keys in colors of their own"></a>
</p>

The Audio page with its volume mixer, and Audio or Lighting in a tray icon of their own. The mouse
wheel over an icon sets the volume, the lighting or the displays' brightness.

<img src="docs/images/stats-page.jpg" width="700" alt="The stats page on a small USB display, with sample readings: clock, CPU, graphics card, memory and network">

The stats page, with sample readings.

## Download and install

Get it from the [Releases page](../../releases/latest). It needs 64-bit Windows 10 (version 1803
or newer) or Windows 11.

- **`Lightswitch-<version>-Setup.exe`** is the one to take if you are not sure. It installs for all
  users and asks for administrator rights once. It upgrades an earlier version in place.
- **`Lightswitch-<version>-portable.zip`** installs nothing: extract all its files to a folder
  and run `Lightswitch.exe`. It lacks only the sensor helper, which reads the memory and
  mainboard sensors for the stats page and resets the display's USB port when the
  screen drops off.

**Windows may warn you.** The files are signed from 0.12.1 on, but SmartScreen can still show "Windows
protected your PC" until enough people have used a new version. Click **More info**, then **Run
anyway**. Windows names the person behind Overbuilt Works as the publisher
([why](docs/CODE-SIGNING-POLICY.md#who-the-signature-names-and-what-updates-check)). Your browser may hold the download back for the same
reason; in Edge, choose **Keep** in the download's **…** menu.

To check a file, compare `Get-FileHash .\Lightswitch-<version>-Setup.exe` (in PowerShell) with
`SHA256SUMS.txt` on the release page, or [build it yourself](docs/BUILDING.md).

To update, choose **Look for a new version** in the menu, under **Help and troubleshooting**. It
shows what is new and can install it. Lightswitch does not look by itself unless you tick **Tell me
about new versions**. [How to update](docs/GUIDE.md#install-and-update).

## First start

Lightswitch sits in the notification area: a yellow sun while HDR is on, grey otherwise.
Windows 11 puts it behind the **^** arrow next to the clock at first; drag it onto the taskbar to
keep it in sight.

- **Click** it for the brightness sliders, sound and lighting.
- **Turn the mouse wheel** over it to set the brightness of all displays at once.
- **Right-click** it for the menu.
- **Middle-click** it to switch HDR, on a PC with an HDR display.

**Nothing changes until you switch it on.** At first every lighting switch is off and each
device keeps its own lighting. Switch on the ones you want Lightswitch to drive.

The [guide](docs/GUIDE.md) explains every page and setting.

## What it works with

HDR works with any display that can do HDR; brightness with laptop screens and monitors with
DDC/CI turned on. Lighting works through Windows Dynamic Lighting, through
[OpenRGB](https://openrgb.org), and through Lightswitch's own drivers for some Razer, Lian Li and
Alienware devices and for WLED, Philips Hue, Nanoleaf and Govee lights. That covers most brands:
check yours in [docs/DEVICES.md](docs/DEVICES.md).

**Tested during development:**

- **Razer:** BlackWidow V4 Pro, Mouse Dock Pro, Strider Chroma, Pro Type Ergo, Viper V3 Pro
  (through its wireless dongle), Basilisk V3 Pro
- **Alienware:** AW3225QF and AW2725QF monitors (lighting and brightness; the AW2725QF needs a
  key file from Alienware Command Center)
- **Lian Li:** Strimer Wireless with the SL V3 wireless receiver, and the 8.8 inch Universal
  Screen (its LED ring and its LCD)
- **Through OpenRGB:** a Gigabyte X870E Aorus Pro Ice motherboard, G.SKILL DDR5 memory and a
  Gigabyte GeForce RTX 5080 graphics card

**Tried with simulated devices only:** the smart lights, several Lian Li receivers or Universal
Screens on one PC, and the sensor helper on mainboards with a Nuvoton chip, on Intel PCs' memory and
on DDR4. **Key colors** has been used on one keyboard only, and **Beat** and **Spectrum** have
followed only a test beat. If you have one of these, a report that it works is as welcome as one
that it doesn't.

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

## What it connects to

- **By itself: nothing outside your PC.** It talks to OpenRGB on this PC, if you use it.
- **GitHub**, when you choose **Look for a new version** or **Update now** (a signed copy then also has
  Windows check that the signing certificate wasn't revoked). Tick **Tell me about new
  versions** and it also asks once a week. That is off at first.
- **Your smart lights**, on your home network only, after you press **Find smart lights** or enter
  an address. Then it talks to the lights you added, while they are switched on in Lightswitch.

It sends nothing about you or your PC, and there are no usage statistics or crash reports.
Pages open in your browser, and OpenRGB is downloaded by Windows' winget, only when you click for
it. The full list is in [HOW-IT-USES-RIGHTS.md](docs/HOW-IT-USES-RIGHTS.md#what-it-connects-to).

While the Audio page is open, Windows shows Lightswitch as using your microphone: the page shows
how loud each one is. It records nothing, and stops when the page closes.

## Administrator rights

Lightswitch itself never runs with administrator rights. These ask for them:

- the installer (also when **Update now** starts it) and the uninstaller;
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

Releases from 0.12.1 on are signed with Microsoft's Azure Artifact Signing. The programs are built by this repository's GitHub Actions workflow, from the public
source, on GitHub-hosted runners. Overbuilt Works is the author, reviewer and approver. This program will not
transfer any information to other networked systems unless specifically requested by the user or
the person installing or operating it. The full policy, with what was checked, is in
[docs/CODE-SIGNING-POLICY.md](docs/CODE-SIGNING-POLICY.md); what that means for earlier, unsigned versions is in
[docs/UNSIGNED-BUILDS.md](docs/UNSIGNED-BUILDS.md).

## Licence

Lightswitch is free software under the GNU General Public License, version 3 or (at your option)
any later version. See [LICENSE](LICENSE).

Contributions are welcome: see [CONTRIBUTING.md](CONTRIBUTING.md). Changes are listed in
[CHANGELOG.md](CHANGELOG.md).

## Support and contact

Lightswitch is free. Built by [Overbuilt Works](https://overbuiltworks.com).
Questions and problems: [open an issue](https://github.com/OverbuiltWorks/lightswitch/issues) or
write to support@overbuiltworks.com.
