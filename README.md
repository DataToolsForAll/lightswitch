# Lightswitch

Lightswitch is a small Windows tray program that puts an HDR switch, a brightness slider for every
display and your PC's RGB lighting in one place. It can also show a live stats page (clock, CPU,
graphics card, memory, network) on a Lian Li Universal Screen, the 8.8 inch USB screen.

The 0.9 versions are betas. Lightswitch is free and open source (GPL, version 3 or later), has
no account and no ads, and makes no internet connection of its own. It needs 64-bit Windows 10
(version 1803 or newer) or Windows 11. The HDR switch works with any display that can do HDR,
brightness with laptop screens and with monitors that have DDC/CI turned on, and lighting with
the devices under [What it works with](#what-it-works-with). Made by
[Data Tools for All](https://datatoolsforall.com). [Download it](#download-and-install).

<p>
  <img src="docs/images/display-page-dark.png" width="200" align="top" alt="The Display page with HDR on: each monitor with its HDR tag, its role and its SDR content slider; Link displays and Redetect; the bottom bar with the HDR, Night light and Lighting switches">
  <img src="docs/images/lighting-first-start-dark.png" width="200" align="top" alt="The Lighting page on first start: devices grouped by type, every switch off">
  <img src="docs/images/screen-tab-dark.png" width="200" align="top" alt="The Screen tab: Off, Picture or Stats, the picture, background and stats page buttons, rotation, backlight and Reconnect">
  <img src="docs/images/lighting-many-devices-light.png" width="200" align="top" alt="The Lighting page in light mode with many devices, a notice about Corsair iCUE and one about Windows Dynamic Lighting">
</p>

<img src="docs/images/stats-page.jpg" width="900" alt="The stats page on the Lian Li Universal Screen, with sample readings: clock, CPU, graphics card, memory and network tiles">

The devices on the Lighting pictures are samples, and the stats page shows sample readings.

## What it does

- **HDR switch.** Click the tray icon and use the HDR switch in the flyout's bottom bar, or
  middle-click the icon.
  **HDR for programs** switches HDR on by itself while a program you list is running (see
  [Settings](#settings)).
- **Brightness for every display.** Laptop screens use the same control as Windows. External
  monitors use DDC/CI (the monitor's own backlight setting). Each display shows only the slider
  that changes its brightness now, named for what it sets: **SDR content** while HDR is on (the
  brightness Windows gives SDR pictures in HDR), **Monitor backlight** while it is off. When HDR
  switches, the sliders change with it. A display with no slider that works says why instead
  ("Not adjustable: turn on DDC/CI in its menu", "Not adjustable while HDR is on", "Not
  adjustable: a virtual display"). Next to each display's name is a tag with its HDR state
  and, with more than one display, Primary or Secondary. **Link displays** at the foot of the
  Display page sets all displays with one slider of each kind; with HDR on for some displays and
  off for others, SDR content sets those with HDR on and Monitor backlight those with it off.
  **Redetect** looks for displays again.
- **Night light switch** in the flyout's bottom bar, for the Night light built into
  Windows. Windows has no documented way to switch it, so Lightswitch reads and writes the
  state Windows keeps in an undocumented registry value (CloudStore
  `bluelightreductionstate`). It only touches the value when it matches the layout known from
  Windows 11, and hides the switch otherwise, so a future Windows update may make the switch
  disappear. On some displays Night light has no visible effect while HDR is on.
- **One place for RGB lighting.** Devices are listed by type (motherboard, memory, graphics
  card, fans and strips, keyboard, mouse and so on), each with its own switch. Six effects:
  Static, Breathe, Cycle, Rainbow, Gradient and Heat. **Gradient** runs from a first colour to
  a second along each zone. **Heat** follows the graphics card's temperature (NVIDIA or
  Radeon): the first colour at 40 °C or cooler, the second from 85 °C, in steps between.
  To make something dark, switch it off or set its brightness to 0. A colour can be set for
  everything, for a group or for one zone. See [The colour editor](#the-colour-editor).
- **Scenes.** A scene is a saved lighting set-up: colours, effects and which devices are on.
  Save one under a name and bring it back with **Scenes…** on the Lighting page, from the
  tray menu, with a hotkey, or at a time of day.
- **Lights out when nobody is looking.** When the PC is locked, the displays switch off, the
  PC goes to sleep or no display is on any more (the monitors switched off with their own
  buttons, or only a streaming program's virtual display left), everything that is switched
  on goes dark, and it comes back when you return. Signing out and shutting down leave the
  lights dark too. It is on at first; switch it off in the Settings menu.
- **Hotkeys** for lighting on or off, HDR on or off, the next and the previous scene, and
  lighting brighter or dimmer. They work in every program.
- **Lian Li Universal Screen.** Show a picture, a GIF or a live stats page (clock, CPU, graphics
  card, memory, network) on the 8.8 inch screen, from its own **Screen** tab in the flyout.
- **Export and import** of all your settings, as one text file, for a reinstall or a second
  PC.
- **Hands devices back.** When you quit from the menu, each device goes back to its own
  software (not at sign-out or shut-down: see Lights out above). A device you switch off goes
  dark (see [docs/DEVICES.md](docs/DEVICES.md)).
- **`lsw` command-line tool** to switch HDR from scripts: `lsw hdr on`, `lsw hdr off`,
  `lsw hdr toggle`, `lsw hdr status [-m short|long|exitcode]` (`hdr` may be left out). It is in
  the installation folder (`C:\Program Files\Lightswitch\lsw.exe`, not on the PATH) and in the
  portable zip. `on` and `off` exit with 1 when a display that can do HDR did not end up in the
  requested state. A switch that did not take says why in one line on stderr.

## Download and install

Get the latest version from the [Releases page](../../releases/latest). There are two files,
plus `SHA256SUMS.txt` with their checksums:

- **`Lightswitch-<version>-Setup.exe`**, the installer. It installs for all users under Program
  Files and asks for administrator rights once (a UAC prompt) to do that. It upgrades an
  earlier version in place and adds an uninstaller to Settings > Apps.
- **`Lightswitch-<version>-portable.zip`**. Extract all its files to a folder anywhere, then run
  `Lightswitch.exe` there. Run from inside the zip, or copied out on its own, it starts without
  the Lian Li devices, which need `libusb-1.0.dll` next to it. Nothing is installed. Everything
  works except what the sensor helper (`lsw-sensors.exe`) does: memory temperatures, the CPU
  temperature, fan and pump speeds from the mainboard, and resetting the Universal Screen's USB
  port by itself when the screen drops off USB. The helper comes only with the installer (see
  [Administrator rights](#administrator-rights)).

You need 64-bit Windows 10 version 1803 or newer, or Windows 11.

**Updates.** Lightswitch does not check for updates. To hear of a new version, choose
**Watch** > **Custom** > **Releases** at the top of this repository's page on GitHub. The
installer upgrades an installed copy in place. To update the portable copy, quit Lightswitch,
then extract the new zip over the old folder (or delete the old folder first). Quit a portable
copy, and delete its folder, before you move to the installer too. The reason: with **Start when
signing in** on, the sign-in entry moves to a new copy only once the old copy's file is gone, so
an older copy that is still there keeps starting at sign-in.

**The files are not signed.** Lightswitch has no code-signing certificate, so Windows SmartScreen
will show "Windows protected your PC" the first time you run the installer or the program. To
go ahead, click **More info**, then **Run anyway**. The warning means only that Windows does not
know who published the file. It does not mean that anything bad was found. If you would rather
check first:

- Compare the file's SHA-256 with the one in `SHA256SUMS.txt` on the release page. In
  PowerShell: `Get-FileHash .\Lightswitch-<version>-Setup.exe`, with the version of the file
  you downloaded.
- Or build it yourself from this source: see [docs/BUILDING.md](docs/BUILDING.md). This
  repository's [GitHub Actions workflow](.github/workflows/build.yml) also builds the installer
  and the zip from source for every release tag, with public logs.

## First start

Lightswitch appears as an icon in the notification area (you may need to open the arrow next to
the clock to see it). The icon is a yellow sun while HDR is on and the same sun in grey while
it is off.

- **Click** the icon to open the flyout. The **Display** page has the brightness sliders,
  Link displays and Redetect. The **Lighting** page lists the lighting devices that were found.
  A **Screen** tab appears once a Lian Li Universal Screen has been seen on this PC (see
  [The Screen tab](#the-screen-tab)). The bar at the bottom has the HDR, Night light and
  Lighting switches, a button for Windows' display settings and the gear, which opens the
  settings menu.
- **Middle-click** switches HDR on or off.
- **Right-click** opens the menu.

**Nothing is controlled until you switch it on.** On first start the master Lighting switch and
every device switch are off, and each device keeps its own lighting. Switch on the devices you
want Lightswitch to drive. A short guide is shown once; it offers to start Lightswitch when you
sign in, and that box is not ticked.

Hold the pointer over a control that has only an icon (the colour dot of a group or zone, a
saved-colour slot, the gear) and a tooltip says what it does.

## Using Lightswitch

### The Lighting page

The Lighting card at the top has the master switch, and **Scenes…** next to it to save the
lighting as a scene or bring one back. Below it, devices are grouped by type. Each group,
device and zone has its own switch. A group's or a zone's colour dot opens a colour editor for
it alone; a small dot on it means it has a colour of its own. The switches stay as you set them
when Windows numbers a USB device anew (after it goes into another port, or a hub or driver
above it changes).

A zone row has a **…** button when there is something to do with it (a right-click on the
button, or the menu key with it in focus, opens the same menu):

- **Identify (flash it for ten seconds)**, to find which LEDs it is, on a zone that is driven.
- **Number of LEDs…**, on a zone whose LED count can be set, such as an addressable header
  (most fans have 12 LEDs each).
- **Split into parts…**, to divide a header that chains several fans into a row per fan, each
  with its own switch and colour.

The last two open **Lighting setup** at that zone (**Split into parts…** with its Split window
open). The link at the bottom of the page opens it too, and so does the gear's menu. It lists
every device and zone with its switch, LED count, connection and notes, and has the buttons to
switch a zone on or off, identify it, use the group's colour, set its LED count (**Set**) and
split it (**Split…**), and the buttons **Rescan**, **Open the log** and **Run the self-test**.
What only some PCs have is shown only on those: a status line for OpenRGB, Razer and Lian Li
where they are there, the tick box **Drive Razer devices directly (not through Synapse’s Chroma
SDK)** with a Razer device, **Restart OpenRGB** (**Start OpenRGB** when Lightswitch has none to
restart) with OpenRGB installed, **Close them…** while a lighting program it can close is in
the way (see [Device support comes from OpenRGB](#device-support-comes-from-openrgb)), and
**Reconnect the screen** while a Universal Screen is on USB.

If OpenRGB stops answering, a **Restart OpenRGB** button also appears at the foot of the
Lighting page. A restart says how far it is: closing, starting again, "Initializing" with the
number of devices found so far, and "Restart complete" once OpenRGB has as many devices as
before the restart (the message stays for ten seconds), or that OpenRGB did not come back.

### The colour editor

- **Ten base colours** in a row. A click on one makes it the colour, at full saturation.
- **A second row**, the same in every colour editor, with a name and two arrows above it. It
  shows **My colours**, ten slots for colours of your own, or one of eight ready-made
  palettes: Pastel, Neon, Gothic, Sunset, Ocean, Forest, Ice and White tones (from
  candlelight to daylight). The arrows go from one to the next.
- **My colours:** click an empty slot to save the current colour; click a saved one to use
  it. A middle click on a slot puts the current colour there, or empties the slot when it
  already holds that colour. A right-click opens a menu with the same two choices.
- **A colour bar** for any colour, and **a saturation slider** that takes it from white to the
  full colour.
- **The effects**, in two rows of three: Static, Breathe, Cycle, Rainbow, Gradient, Heat. When
  the effect uses two colours (Gradient and Heat), a **First colour / Second colour** choice
  sits on top, and the colour tools work on the one chosen.
- **Brightness**, and **Speed** for the effects that move.

**Heat** reads the graphics card's temperature every two seconds, and only while a look uses
the effect. Windows offers no CPU temperature, so Heat follows the graphics card only. When
there is no reading, the first colour shows, and the editor says so.

### The Screen tab

For the Lian Li Universal Screen: **Off**, **Picture** or **Stats**; **Picture…** to choose a
picture or GIF; **Background…** for the picture behind the stats page; **Stats page…** to
choose what the stats page shows and in what order, °C or °F, the clock and the colours;
**Rotation**; and **Backlight**. On the Lighting page, the screen's LCD row has only its
switch. The tab stays once the screen has been seen on this PC: switched Off, or not on USB
(a line under its name says so, and what you set then applies when it is back).

### The stats page

Five tiles, in the order you choose (**Stats page…** on the Screen tab): clock and date, CPU,
graphics card, memory and network.

- **Clock and date.** The time, in a 12-hour or 24-hour clock, and the date.
- **CPU, graphics card, memory.** Two rings: load, and temperature. The temperature stays in the
  tile's colour while the part is calm, turns amber when warm and red when hot. Under it: the fan
  speed as a percentage with a fan mark, or in RPM, or the word "Temp" when only the temperature
  is known. On the CPU tile that is the fans and the pump (a drop mark); on the graphics card
  tile the fastest fan its driver lists; on the memory tile the case fans (a fan in a square
  frame). The memory ring shows the hottest module. Below the rings: the CPU's average and
  fastest core clock; the graphics card's core clock (MHz) and memory clock (GHz); the memory's
  speed (MT/s). Then a bar: one small bar per CPU thread ("3 of 16 busy"); video memory in use;
  memory in use, with the part that only holds a cache drawn paler. At the foot, a graph of the
  last minute's load.
- **Network.** Two rings for download and upload, each with its arrow, on a logarithmic scale in
  bits a second (Kb, Mb or Gb a second, two digits at most). A ring is full at the fastest speed
  this PC has reached in that direction, rounded up to a usual plan step, so it learns your
  connection. Under each ring: the same rate in MB/s. Then the last minute's peaks, a bar of
  today's download against upload with both totals (counted since midnight; traffic from before
  Lightswitch started is left out), and a graph of the last minute.

Where the numbers come from: the graphics card's from its driver and the clocks from Windows.
The memory temperatures, the CPU temperature, the CPU fan and pump and the case fans come from
the sensor helper on supported mainboards (see [Administrator rights](#administrator-rights));
otherwise the CPU temperature comes from MSI Afterburner, and the CPU fan and pump from
LibreHardwareMonitor or Open Hardware Monitor, when one of them is running.

### If the screen freezes or is not found

If the screen's picture freezes, or the screen is not found, press **Reconnect** on the Screen
tab (or **Reconnect the screen** in Lighting setup): it restarts the screen's USB connection,
like unplugging its cable and plugging it in again. Windows asks for administrator rights for
that. When the whole screen is gone from USB, Reconnect is greyed out and the line under the
screen's name says what to do instead; see below.

When the screen drops off USB by itself, the sensor helper resets the USB port the screen sits
on, without asking, while **Memory temperatures and CPU fan** is on (installed copy only, see
[Administrator rights](#administrator-rights)): the port goes down and comes back, as if the
cable were replugged. It tries 15 seconds after the drop (a minute when only the LCD dropped off
the screen's own hub), then after 1, 5 and 15 minutes and every hour, at most 27 times in a day;
the log and the Screen tab say what it did. It leaves the screen alone while it is disabled in
Device Manager, and while anything else, such as a firmware updater, is on its port.

If that does not bring the screen back, or the setting is off, switch the PC's power supply off
for a minute, or unplug the screen's USB cable and plug it in again. Restarting Windows does not
do it, since the USB ports keep their power.

### The menus

The gear in the flyout's bottom bar opens the settings menu: every settings window and switch,
and help, one click away.

- Lighting setup, Stats page (when there is a Universal Screen), HDR for programs, Scenes by
  time, Hotkeys.
- Start when signing in, Lights out when locked or asleep, Monitor backlight while HDR is on,
  Memory temperatures and CPU fan. See [Settings](#settings).
- Export settings, Import settings.
- Quick guide, Run the self-test, Open diagnostics log.
- Quit Lightswitch.

A right-click on the tray icon opens the icon's menu: **Use HDR**, **Lighting…** (the flyout at
its Lighting page) and **Scenes** (your saved scenes, and saving, updating, renaming and
deleting them), then the same items as the gear's menu under **Settings** and **Help and
troubleshooting**, and **Quit Lightswitch**.

### Settings

In the order of the settings menu. **Lighting setup…** is described under
[The Lighting page](#the-lighting-page), **Stats page…** under
[The stats page](#the-stats-page).

- **HDR for programs…** is a list of programs, by file name. Add one from its open window
  (**Add a running program…**) or by its file (**Add a file…**). While one of them runs, HDR
  is switched on. When the last of them has ended, HDR goes back off, unless you switched HDR
  yourself in between or it was on already. With an empty list, nothing is looked at.
- **Scenes by time…** sets times of day at which a scene comes on, for example 07:00 Day and
  22:30 Night. Each comes on once when its time is reached, also when the PC was asleep or off
  at that moment. What you change by hand afterwards stays until the next time.
- **Hotkeys…** gives a keyboard shortcut to each of: lighting on or off, HDR on or off, next
  scene, previous scene, lighting brighter, lighting dimmer (in steps of 10). None is set at
  first. A shortcut needs Ctrl or Alt; F13 to F24 also work alone. A shortcut that another
  program uses already is refused. They work in every program while Lightswitch runs.
- **Start when signing in** is off at first (the guide shown on first start offers it too).
  It starts Lightswitch when you sign in to Windows, for your account only.
- **Lights out when locked or asleep** is on at first; what it does is described under
  [What it does](#what-it-does). A monitor that has never answered DDC/CI cannot be told apart
  from one that is on, so while one is connected the lights stay on when the displays go off.
  How a display counts as off, and what happens at sign-out and shut-down, is in
  [docs/DEVICES.md](docs/DEVICES.md).
- **Monitor backlight while HDR is on** is off at first. Most monitors ignore their backlight
  setting in HDR mode, so while HDR is on only the SDR content slider is shown. Tick this for a
  monitor that does act on it: its Monitor backlight slider is then shown in HDR too, under SDR
  content. A monitor that is then seen to ignore it loses that slider again.
- **Memory temperatures and CPU fan** is off at first and comes only with the installer: it
  brings the memory temperatures, and the CPU temperature and fan speeds from the mainboard, to
  the stats page, and resets the Universal Screen's USB port when the screen drops off USB. See
  [Administrator rights](#administrator-rights).
- **Export settings…** writes everything Lightswitch stores for you to one text file: the
  switches, colours, scenes, hotkeys, the HDR for programs list, the scenes by time and the
  other options. **Import settings…** reads such a file, replaces the current settings with it
  and restarts Lightswitch. Not in the file: what this PC's Razer devices answered when they
  were first asked (it is learned again), what the network tile measured on this PC (its
  fastest speeds and today's traffic), which monitors have answered DDC/CI (also learned
  again), sign-in start, the Memory temperatures and CPU fan setting (it is the whole PC's),
  the Alienware AW2725QF key file and the log. Import checks the whole file before anything
  changes: a file that was cut short is refused (its last line counts what it holds), and a
  Universal Screen picture on a network share, a network drive or a device is left out (the
  import says so before it starts; you can choose the picture again afterwards). The file holds
  your devices' serial numbers and the full paths of the pictures you chose, so look through it
  before you post it anywhere.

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
  own built-in effects. Lightswitch shows those effects for the device instead of its own six.
- Memory and motherboard lighting needs OpenRGB's low-level driver, which needs administrator
  rights on OpenRGB's side. See OpenRGB's own documentation.
- If a vendor program (Corsair iCUE, ASUS Armoury Crate, MSI Center, Gigabyte Control Center,
  Razer Synapse, Logitech G HUB, SteelSeries GG, NZXT CAM, Lian Li L-Connect, SignalRGB and
  others) is running, it fights Lightswitch for the device. This is the most common reason that
  "it doesn't work". Lightswitch names the program on the Lighting page when it sees one, and
  says whether a window of it is open or only its background services run (Windows services,
  which have no window to quit). For a program that keeps the devices to itself with no setting
  to let go of them (Lian Li L-Connect, SignalRGB), the notice and Lighting setup have **Close
  them**: it lists what it will close and what else stops with it (L-Connect's fan and pump
  curves), asks the program's windows to close (and ends them after 5 seconds), and stops its
  services with one UAC prompt. Nothing is uninstalled or switched off for good: the services
  start again when Windows restarts, a program when it is started again. A program where you can
  turn its lighting off, and that also keeps your buttons, fan curves or profiles (Synapse, iCUE,
  Armoury Crate, G HUB and others), is not closed; the notice says what to do instead. The list
  is in [docs/DEVICES.md](docs/DEVICES.md#programs-that-get-in-the-way).

What is not supported, and the other limits, are under [Known limits](#known-limits).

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
and stops that copy when Lightswitch quits (at sign-out or shut-down Windows ends it). That copy
listens on this PC only; an OpenRGB too old to be told so is not started (update it, or start its
server yourself). An OpenRGB you started yourself, or one that runs as a Windows service, is left running.

**Is it an OpenRGB problem or a Lightswitch problem?** Quit Lightswitch and open OpenRGB's own
window. If the device is missing there, or does not change colour from there, report it to
[OpenRGB](https://gitlab.com/CalcProgrammer1/OpenRGB/-/work_items). If it works in OpenRGB but
not in Lightswitch, report it [here](../../issues/new/choose).

## Known limits

- **Alienware AW2725QF:** its lighting needs a key file that comes with Alienware Command
  Center. Lightswitch does not ship it. It reads the file from an installed Alienware Command
  Center, or from `%APPDATA%\Lightswitch\keys\AW2725QF.bin` if you copy it there. Without it,
  the monitor is listed with no switch.
- **Alienware monitors switched off at their own button** leave USB, usually within seconds,
  sometimes only minutes later (an AW3225QF once stayed about five minutes). Once one has left,
  Lightswitch cannot change its lights until it is back, lights out included. What the lights
  show while the monitor is off is set in the monitor's own menu (AlienFX Lighting). On the
  AW3225QF, Dell's firmware M2B105 or later fixes a power-button LED that comes back on after a
  lighting change from the PC.
- **Smart lights** (Nanoleaf, Govee, WLED, Philips Hue and similar) are not supported.
- Windows refuses an HDR switch (error 5, access denied), usually while the lock screen or a
  screen saver is showing.
- **One program per device.** Only one program can drive a device at a time. Switch a device on
  in Lightswitch or in its vendor program, not both.
- **Close them** has not been tried on a PC with Lian Li L-Connect or SignalRGB running. If the
  program is still there afterwards, quit it yourself.
- Lighting is meant for one signed-in user at a time. With two users signed in and both running
  Lightswitch, each copy writes to the same devices.
- A monitor that answered DDC/CI before and no longer does (DDC/CI switched off in its menu, or
  a KVM switch, dock or adapter that does not pass it on) is taken to be switched off, so the
  lights can go out once for about two minutes while you use the PC. After that the monitor is
  no longer counted and the lights come back. It is counted again once it answers DDC/CI.
- Lightswitch does not run on an administrator account with User Account Control switched off,
  or on Windows' built-in Administrator account. Every program there has administrator rights,
  and Lightswitch never runs with them: it shows a message and leaves.
- **One Lian Li wireless receiver.** A second SL V3 receiver pair is ignored.
- Only the 8.8 inch Lian Li Universal Screen is supported as a display; other Lian Li screens
  have not been tried.
- No fan or pump speed control, no per-key lighting editor, no music or screen-reactive effects.
- No OpenRGB bundled in the installer. You install OpenRGB yourself, or with the button.
- Lightswitch leaves devices that Windows Dynamic Lighting is using to Windows. Turn Dynamic
  Lighting off for a device if you want Lightswitch to drive it.
- English only. Screen readers see only the window title, not the controls in the flyout.
- The settings windows (Lighting setup and its Split window, Hotkeys, HDR for programs, Scenes
  by time, Stats page, Screen background) keep the text size of the monitor they opened on.
  Dragged to a monitor with another scale, they look too small or too large there; close the
  window and open it again on that monitor.
- Memory temperatures on the stats page work only for DDR5 on AMD chipsets, and need
  [PawnIO](https://pawnio.eu) (a separate driver for hardware access) and OpenRGB installed, and
  the installed version of Lightswitch.
- The CPU temperature, fan and pump on the stats page come from the mainboard's sensor chip on
  many Gigabyte boards and a few others (ITE chips; the list is in
  [docs/DEVICES.md](docs/DEVICES.md#reading-a-self-test-report), part 6). On other boards they
  need MSI Afterburner, LibreHardwareMonitor or Open Hardware Monitor running; the stats page
  shows "--" otherwise.

## Administrator rights

Lightswitch never runs with administrator rights. Started with "Run as administrator", it
starts itself again as you. Sign-in start is a plain per-user entry.

- **Memory temperatures and CPU fan** shows the memory temperature, and from the mainboard's
  sensor chip the CPU's temperature and the CPU fan's and pump's speed and percentage, on the
  Universal Screen's stats page. Reading the memory sensors and the mainboard's sensor chip
  needs administrator rights, so it is done by a small separate helper, `lsw-sensors.exe`, that
  reads those; it never sets a fan's speed. The helper also resets the Lian Li Universal
  Screen's USB port when the screen drops off USB (see
  [If the screen freezes or is not found](#if-the-screen-freezes-or-is-not-found)): it finds
  that one port itself in Windows' device list, next to the screen's own USB hub (or, once
  Windows' entries for the screen are uninstalled, where it last saw that hub), and resets
  nothing else. It is off by default and comes only with the installer. Ticking it in the menu
  shows one UAC prompt, which installs a scheduled task that starts the helper at sign-in;
  unticking it removes the task (one prompt).
  Lightswitch itself only reads what the helper publishes and sends it nothing.
  `lsw-sensors.exe look`, run in a command prompt without administrator rights, prints which
  port the helper would reset right now and why, and changes nothing.
- Restarting OpenRGB when OpenRGB runs as a Windows service asks for rights each time you press
  it.
- **Reconnect** for the Universal Screen asks for rights each time you press it, for Windows'
  own `pnputil.exe`, which restarts the screen's USB hub.
- **Close them** asks for rights each time you confirm it and a program's Windows services (or
  a window of it that runs with administrator rights) are to be closed, for Windows' own
  `cmd.exe` with `sc.exe`, `timeout.exe` and `taskkill.exe`. The command line holds only names
  built into Lightswitch and the ids of the processes found, ends each process by its id, and
  stops services without disabling them. On an account that is not an administrator, Windows
  asks for an administrator's password.
- **Install OpenRGB** starts winget, which asks for its own rights.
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

1. Run the self-test: click the gear in the flyout, then **Run the self-test** (or right-click
   the tray icon, then **Help and troubleshooting** > **Run the self-test**, or the button in
   Lighting setup). It runs a second copy of
   Lightswitch that only reads. After about half a minute the report, `selftest.txt`, opens.
   It is in `%LOCALAPPDATA%\Lightswitch`, beside the log, with a few `selftest-*.png` preview
   pictures (drawn off screen: they show only Lightswitch's flyout). When that folder can't be
   written, they go to `%TEMP%\Lightswitch` instead, and the report opens from there.

   Or from a Command Prompt that is not "Run as administrator" (the self-test does not run
   with administrator rights). For the installed copy:

   ```
   "C:\Program Files\Lightswitch\Lightswitch.exe" --selftest "%USERPROFILE%\Desktop"
   ```

   For the portable copy, run `Lightswitch.exe --selftest "%USERPROFILE%\Desktop"` in its folder.
   The report and the pictures then appear on your desktop.
2. Open `selftest.txt` and read it. Every line of it goes through one filter that removes user
   names, the PC name, paths under your user folder, account SIDs, serial numbers, MAC
   addresses, USB instance ids and device paths (only vendor and product ids are kept), but
   check before you share it.
3. [Open a device report](../../issues/new/choose) and attach `selftest.txt` (the pictures are
   not needed). Say what you expected and what happened.

[docs/DEVICES.md](docs/DEVICES.md#reading-a-self-test-report) explains what the report contains.

## Remove it

- **Installed copy:** Settings > Apps > Installed apps > Lightswitch > Uninstall (one UAC
  prompt). It removes the program, its shortcuts, the sensor helper's scheduled task and its
  note of where the screen's port is, and the sign-in entry of the account that runs the
  uninstaller. On an account without administrator rights, untick **Start when signing in**
  first: the uninstaller runs as the administrator whose password is typed, so your own
  sign-in entry would stay. It leaves your settings and log; to remove them too, delete the
  registry key `HKEY_CURRENT_USER\Software\Lightswitch` and the folder
  `%LOCALAPPDATA%\Lightswitch`, for each account that used it. Two more folders exist only if
  they were used: `%APPDATA%\Lightswitch`, if you copied the Alienware AW2725QF key file there,
  and `%TEMP%\Lightswitch`, if the self-test ever wrote its report there.
- **Portable copy:** if you ticked **Start when signing in**, untick it in the Settings menu
  (otherwise the sign-in entry stays), then quit Lightswitch from its menu and delete the
  folder. Your settings, log and the other folders stay as above.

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
