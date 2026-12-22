# Lightswitch guide

How to use Lightswitch, page by page. What it is, how to get it and what it works with are in
the [README](../README.md).

- [Install and update](#install-and-update)
- [First start](#first-start)
- [The features in detail](#the-features-in-detail)
- [The Lighting page](#the-lighting-page)
- [The color editor](#the-color-editor)
- [The Audio tab](#the-audio-tab)
- [The Screen tab](#the-screen-tab)
- [The stats page](#the-stats-page)
- [If the screen freezes or is not found](#if-the-screen-freezes-or-is-not-found)
- [The menus](#the-menus)
- [Keyboard and screen readers](#keyboard-and-screen-readers)
- [Settings](#settings)
- [OpenRGB](#openrgb)
- [Administrator rights in detail](#administrator-rights-in-detail)
- [Sending a self-test report](#sending-a-self-test-report)
- [Removing it](#removing-it)

## Install and update

The release has two files, plus `SHA256SUMS.txt` with their checksums:

- **`Lightswitch-<version>-Setup.exe`**, the installer. It installs for all users under Program
  Files and asks for administrator rights once (a UAC prompt) to do that. It upgrades an
  earlier version in place and adds an uninstaller to Settings > Apps.
- **`Lightswitch-<version>-portable.zip`**. Extract all its files to a folder anywhere, then run
  `Lightswitch.exe` there. Run from inside the zip, or copied out on its own, it starts without
  the Lian Li devices, which need `libusb-1.0.dll` next to it. Nothing is installed. Everything
  works except what the sensor helper (`lsw-sensors.exe`) does: memory temperatures, the CPU
  temperature, fan and pump speeds from the mainboard, and resetting the Universal Screen's USB
  port by itself when the screen drops off USB. The helper comes only with the installer (see
  [Administrator rights in detail](#administrator-rights-in-detail)).

**Updates.** Lightswitch does not check for updates. To hear of a new version, choose
**Watch** > **Custom** > **Releases** at the top of this repository's page on GitHub. The
installer upgrades an installed copy in place. To update the portable copy, quit Lightswitch,
then extract the new zip over the old folder (or delete the old folder first). Quit a portable
copy, and delete its folder, before you move to the installer too. The reason: with **Start when
signing in** on, the sign-in entry moves to a new copy only once the old copy's file is gone, so
an older copy that is still there keeps starting at sign-in.

## First start

Lightswitch appears as an icon in the notification area (you may need to open the arrow next to
the clock to see it). The icon is a yellow sun while HDR is on and the same sun in grey while
it is off.

- **Click** the icon to open the flyout. The **Display** page has the brightness sliders,
  Link displays and Redetect. The **Lighting** page lists the lighting devices that were found.
  The **Audio** page has the volume, devices and apps (see [The Audio tab](#the-audio-tab)).
  A **Screen** tab appears while a Lian Li Universal Screen is on USB (see
  [The Screen tab](#the-screen-tab)). The bar at the bottom has the HDR, Night light and
  Lighting switches, a button for Windows' display settings and the gear, which opens the
  settings menu.
- **Middle-click** switches HDR on or off.
- **The mouse wheel** over the icon sets the brightness of every display, as Link displays does
  (SDR content where HDR is on, the monitor backlight where it is off), 5% a notch. The sun is
  drawn brighter or dimmer with the primary display's brightness.
- **Right-click** opens the menu.

**Nothing is controlled until you switch it on.** On first start the master Lighting switch and
every device switch are off, and each device keeps its own lighting. Switch on the devices you
want Lightswitch to drive, or press **Switch on all** at the top of the Lighting page (not shown
while another lighting program that may hold them runs). A short guide is shown once, with buttons that open the flyout or the
list of lights; it offers to start Lightswitch when you sign in, and that box is not ticked.

<img src="images/lighting-first-start-dark.png" width="300" alt="The Lighting page on first start, with sample devices: devices grouped by type, every switch off">

Hold the pointer over a control that has only an icon (the color dot of a group or zone, a
saved-color slot, the gear) and a tooltip says what it does.

## The features in detail

- **HDR switch.** Click the tray icon and use the HDR switch in the flyout's bottom bar, or
  middle-click the icon.
  **HDR for programs** switches HDR on by itself while a program you list is running (see
  [Settings](#settings)).
- **Brightness for every display.** Laptop screens use the same control as Windows. External
  monitors use DDC/CI (the monitor's own backlight setting). Each display shows only the slider
  that changes its brightness now, named for what it sets: **SDR content** while HDR is on (the
  brightness Windows gives SDR pictures in HDR), **Monitor backlight** while it is off. When HDR
  switches, the sliders change with it. A display with no slider that works says why instead
  ("Not adjustable: turn on DDC/CI in the monitor's menu", "Not adjustable while HDR is on",
  "Not adjustable while displays are duplicated", "Not adjustable: a virtual display"). Next to each display's name is a tag with its HDR state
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
- **Audio.** The volume of the default output and microphone, default devices, enhancements,
  spatial sound and each app's volume, on the Audio tab or in an icon of its own (see
  [The Audio tab](#the-audio-tab)).
- **One place for RGB lighting.** Devices are listed by type (motherboard, memory, graphics
  card, fans and strips, keyboard, mouse and so on), each with its own switch. Seven effects:
  Static, Breathe, Cycle, Rainbow, Gradient, Heat and Screen. **Gradient** runs from a first
  color to a second along each zone. **Heat** follows the GPU or CPU temperature: the first
  color at 40 °C and below, the second at 70 °C and above, blended in between. Both
  temperatures can be changed under the effect.
  **Screen** follows the colors of the main display, left to right along each zone.
  To make something dark, switch it off or set its brightness to 0. A color can be set for
  everything, for a group or for one zone. See [The color editor](#the-color-editor).
- **Scenes.** A scene is a saved lighting set-up: colors, effects and which devices are on.
  Save one under a name and bring it back with **Scenes…** on the Lighting page, from the
  tray menu, with a hotkey, or at a time of day.
- **Lights out when nobody is looking.** When the PC is locked, the displays switch off, the
  PC goes to sleep or no display is on any more (the monitors switched off with their own
  buttons, or only a streaming program's virtual display left), everything that is switched
  on goes dark, and it comes back when you return. Signing out and shutting down leave the
  lights dark too. It is on at first; switch it off in the Settings menu.
- **Hotkeys** for lighting on or off, HDR on or off, the next and the previous scene,
  lighting brighter or dimmer, and microphone mute. They work in every program.
- **Lian Li Universal Screen.** Show a picture, a GIF or a live stats page (clock, CPU, graphics
  card, memory, network) on the 8.8 inch screen, from its own **Screen** tab in the flyout.
- **Export and import** of all your settings, as one text file, for a reinstall or a second
  PC.
- **Hands devices back.** When you quit from the menu, each device goes back to its own
  software (not at sign-out or shut-down: see Lights out above). A device you switch off goes
  dark (see [DEVICES.md](DEVICES.md)).
- **`lsw` command-line tool** to switch HDR from scripts: `lsw hdr on`, `lsw hdr off`,
  `lsw hdr toggle`, `lsw hdr status [-m short|long|exitcode]` (`hdr` may be left out). It is in
  the installation folder (`C:\Program Files\Lightswitch\lsw.exe`, not on the PATH) and in the
  portable zip. `on` and `off` exit with 1 when a display that can do HDR did not end up in the
  requested state. A switch that did not take says why in one line on stderr.

## The Lighting page

The Lighting card at the top has the master switch, and **Scenes…** next to it to save the
lighting as a scene or bring one back. Below it, devices are grouped by type. Each group,
device and zone has its own switch. A group's or a zone's color dot opens a color editor for
it alone; a small dot on it means it has a color of its own. The switches stay as you set them
when Windows numbers a USB device anew (after it goes into another port, or a hub or driver
above it changes).

<img src="images/lighting-many-devices-light.png" width="300" alt="The Lighting page in light mode with many sample devices, a notice about Corsair iCUE and one about Windows Dynamic Lighting">

A zone row has a **…** button when there is something to do with it (a right-click on the
button, or the menu key with it in focus, opens the same menu):

- **Identify (flash it for ten seconds)**, to find which LEDs it is, on a zone that is driven.
- **Number of LEDs…**, on a zone whose LED count can be set, such as an addressable header
  (most fans have 12 LEDs each).
- **Split into parts…**, to divide a header that chains several fans into a row per fan, each
  with its own switch and color.

The last two open **Lighting setup** at that zone (**Split into parts…** with its Split window
open). The link at the bottom of the page opens it too, and so does the gear's menu. It lists
every device and zone with its switch, LED count, connection and notes, and has the buttons to
switch a zone on or off, identify it, use the group's color, set its LED count (**Set**) and
split it (**Split…**), and the buttons **Rescan**, **Open the log** and **Run the self-test**.
What only some PCs have is shown only on those: a status line for OpenRGB, Razer and Lian Li
where they are there, the tick box **Drive Razer devices directly (not through Synapse’s Chroma
SDK)** with a Razer device, **Restart OpenRGB** (**Start OpenRGB** when Lightswitch has none to
restart) with OpenRGB installed, **Close them…** while a lighting program it can close is in
the way (see [Programs that get in the way](DEVICES.md#programs-that-get-in-the-way)), and
**Reconnect the screen** while a Universal Screen is on USB.

If OpenRGB stops answering, a **Restart OpenRGB** button also appears at the foot of the
Lighting page. A restart says how far it is: closing, starting again, "Initializing" with the
number of devices found so far, and "Restart complete" once OpenRGB has as many devices as
before the restart (the message stays for ten seconds), or that OpenRGB did not come back.

## The color editor

- **Ten base colors** in a row. A click on one makes it the color, at full saturation.
- **A second row**, the same in every color editor, with a name and two arrows above it. It
  shows **My colors**, ten slots for colors of your own, or one of eight ready-made
  palettes: Pastel, Neon, Gothic, Sunset, Ocean, Forest, Ice and White tones (from
  candlelight to daylight). The arrows go from one to the next.
- **My colors:** click an empty slot to save the current color; click a saved one to use
  it. A middle click on a slot puts the current color there, or empties the slot when it
  already holds that color. A right-click opens a menu with the same two choices.
- **A color bar** for any color, and **a saturation slider** that takes it from white to the
  full color.
- **The effects**: Static, Breathe, Cycle, Rainbow, Gradient, Heat and Screen. When
  the effect uses two colors (Gradient and Heat), a **First color / Second color** choice
  sits on top, and the color tools work on the one chosen.
- **Brightness**, and **Speed** for the effects that move (Screen follows the display instead).

**Heat** reads the graphics card's temperature every two seconds, and only while a look uses
the effect and the lights are on. It can follow the CPU instead: Windows offers no CPU
temperature, so that one comes from the sensor helper (**Memory temperatures and CPU fan**),
MSI Afterburner or LibreHardwareMonitor. When there is no reading, the first color shows, and
the editor says so.

**Screen** copies the main display's picture about 30 times a second, only while a look uses
the effect and the lights are on, and keeps nothing of it: each zone shows the colors from the
left of the picture to the right, the vivid parts counting most, eased so they don't flicker.
With HDR on, the picture is read in HDR and brought down to the display's SDR white.

## The Audio tab

Everything Windows' own sound settings and volume mixer offer most often, read from Windows and
written back to it. Lightswitch keeps only which devices you chose and their volume (see
**Remembering devices** below).

- **Output.** The heading has an **Enhancements** and a **Spatial** button. Under it, the volume,
  mute button and the name of the default output device. Below that, every output device, named
  by its hardware ("Arctis Nova Pro Wireless") where Windows' own name only says what kind it is,
  with a level bar along its bottom while sound goes through it. A click on a device makes it the
  default (the one sound plays through). Its icon mutes it when it is the default or the
  communications device, or is muted; on another device it makes it the default. The **star**
  is filled green on the default device; on another it makes that one the default. The
  **phone** is filled green on the default communications device (for calls); on another it
  makes that one the communications device. Clicked where it is filled, either gives the role
  to another device, which the tooltip names.
- **Enhancements** switches the device's audio enhancements on (tinted, with a tick) or off.
  **Spatial** names the spatial sound format in use; a click opens a menu of the formats Windows
  offers. A button is greyed where the device has no such setting.
- **The … menu** of a device sets or unsets either default, mutes it, switches enhancements and
  spatial sound, disables it, and opens its properties in Windows. **Default device
  order** and **Device order for calls** show the order the role comes back in (see below), this
  device ticked, with **Move up**, **Move down** and **Forget this device**.
- **Devices that can't be used now** (disabled, or with nothing plugged into their jack) fold
  into one line under the others. Opened, a disabled one has **Enable**.
- **Input.** The same for microphones. While the page is open, Lightswitch listens to each
  microphone so its level shows what it hears (Windows shows its microphone-in-use icon
  meanwhile). Bluetooth microphones are left alone: listening would switch the headset to call
  quality.
- **Volume mixer.** Each app playing sound, with its volume and mute. A right-click on an app
  has **Play through** and **Record from**, to send that app to another device than the
  default, or back. Windows keeps the choice for the program, as its own "App volume and device
  preferences" page does (the same undocumented interface).
- **Folding.** Under the devices of Output and Input, **Show only the device in use** folds the
  list to that device, with a line under it for the others (**2 more devices**) that opens it
  again. A click on **Volume mixer** folds the mixer to its heading, which then says how many apps
  it holds. Lightswitch remembers what is folded.
- **Sound settings** at the foot opens Windows' Sound settings.

**Nova Lite.** The SteelSeries Arctis Nova Pro Wireless base station tells Windows that its
volume can't change, so Windows' volume for it always reads 100% and setting it does nothing.
While Nova Lite (a controller program for that headset) runs and says it sets the volume of the
default output, the Output slider and the audio icon show the headset's real volume, and the
slider and the wheel over the icon set it through Nova Lite. Mute stays Windows' own. Without
Nova Lite, Windows' volume is used as before. Where Nova Lite also reports the headset, the
Output card shows its battery and the spare's, with **Noise control** (Off, Transparency, ANC)
and **Sidetone** (Off, Low, Medium, High), and the audio icon's tooltip says the battery.

**Remembering devices.** When the device you chose as the default (or for calls) is unplugged,
disabled or leaves Bluetooth range, Windows hands its role to another device, and often doesn't
give it back when the device returns. Lightswitch remembers the devices you choose, here or in
Windows' Sound settings, and gives the role back to the first one in that order that is usable
when a higher-priority device returns or Windows switches on its own. Switching to a device already
in the list keeps your order until you change it with **Move up**, **Move down** or **Forget this
device**. A newly connected Bluetooth device not yet in the list takes the role right away when
Windows switches to it, and a Nova Lite headset that reports itself powered off is skipped for
automatic switching (though you can still pick it yourself). A device that comes back at another
volume than it had when it left (some reset to full when they connect) gets its volume back too.
When Lightswitch starts, the device you picked last stays the default, or gets the role back;
only when that one isn't there does the order decide.
**Remember audio devices** in the Settings menu switches all of this off.

Setting a default device, disabling or enabling one, and switching enhancements and spatial sound
use the interface Windows' own Sound control panel uses. It is undocumented, unchanged since
Windows 7, and needs no administrator rights. A spatial format whose app is not installed or
licensed (Dolby Atmos, DTS) is refused by Windows, and the page says so.

**Its own icon.** The button at the right end of the Audio tab, or **Audio in its own
notification icon** in the Settings menu, moves the page to a tray icon of its own. Windows puts
a new icon under the ^ arrow next to the clock; drag it onto the taskbar to keep it in sight.
The icon's tooltip names the default output and its volume, and a bar at its right edge shows the
volume, empty while muted. With the pointer on the icon, the mouse wheel sets the volume (2% a
notch) and a middle click mutes or unmutes. Its right-click menu has **Back into Lightswitch**,
**Sound settings…**, **Volume mixer…** and **Quit Lightswitch**.

**Lighting in its own icon.** The Lighting tab has the same pop-out button, and the Settings menu
**Lighting in its own notification icon**. The bulb is drawn as bright as the lighting, and
fainter still while the lighting is off.
A middle click switches the lighting on or off, and the mouse wheel sets its brightness (10% a
notch, as the hotkeys do). **Back into Lightswitch** is at the foot of its page and in its
right-click menu. Display, and Screen while there is one, stay with the sun icon.

## The Screen tab

For the Lian Li Universal Screen: **Off**, **Picture** or **Stats**; **Picture…** to choose a
picture or GIF; **Background…** for the picture behind the stats page; **Stats page…** to
choose what the stats page shows and in what order, °C or °F, the clock and the colors;
**Rotation**; and **Backlight**. On the Lighting page, the screen's LCD row has only its
switch. The tab is there while the screen is on USB, also when it is switched Off, and through
a short drop that Lightswitch is bringing back (Reconnect, or the sensor helper's port reset). A
line under the screen's name says what is going on.

<img src="images/screen-tab-dark.png" width="300" alt="The Screen tab: Off, Picture or Stats, the picture, background and stats page buttons, rotation, backlight and Reconnect">

## The stats page

Five tiles, in the order you choose (**Stats page…** on the Screen tab): clock and date, CPU,
graphics card, memory and network.

- **Clock and date.** The time, in a 12-hour or 24-hour clock, and the date.
- **CPU, graphics card, memory.** Two rings: load, and temperature. The temperature stays in the
  tile's color while the part is calm, turns amber when warm and red when hot. Under it: the fan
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
the sensor helper on supported mainboards (see
[Administrator rights in detail](#administrator-rights-in-detail)); otherwise the CPU temperature
comes from MSI Afterburner, and the CPU fan and pump from LibreHardwareMonitor or Open Hardware
Monitor, when one of them is running.

## If the screen freezes or is not found

If the screen's picture freezes, or the screen is not found, press **Reconnect** on the Screen
tab (or **Reconnect the screen** in Lighting setup): it restarts the screen's USB connection,
like unplugging its cable and plugging it in again. Windows asks for administrator rights for
that. When the whole screen is gone from USB, Reconnect is greyed out and the line under the
screen's name says what to do instead; see below.

When the screen drops off USB by itself, the sensor helper resets the USB port the screen sits
on, without asking, while **Memory temperatures and CPU fan** is on (installed copy only, see
[Administrator rights in detail](#administrator-rights-in-detail)): the port goes down and comes
back, as if the cable were replugged. It tries 15 seconds after the drop (a minute when only the
LCD dropped off the screen's own hub), then after 1, 5 and 15 minutes and every hour, at most 27
times in a day; the log and the Screen tab say what it did. It leaves the screen alone while it
is disabled in Device Manager, and while anything else, such as a firmware updater, is on its
port.

If that does not bring the screen back, or the setting is off, switch the PC's power supply off
for a minute, or unplug the screen's USB cable and plug it in again. Restarting Windows does not
do it, since the USB ports keep their power.

## The menus

The gear in the flyout's bottom bar opens the settings menu: every settings window and switch,
and help, one click away.

- Lighting setup, Stats page (while a Universal Screen is on USB), HDR for programs, Scenes by
  time, Hotkeys.
- Start when signing in, Lighting off when locked or asleep, Audio in its own notification icon,
  Remember audio devices, Lighting in its own notification icon, Monitor backlight while HDR is on, Memory temperatures
  and CPU fan. See [Settings](#settings).
- Export settings, Import settings.
- Quick guide, Full guide and Look for a new version (both open a page in your browser), Run the
  self-test, Open diagnostics log.
- Quit Lightswitch.

A right-click on the tray icon opens the icon's menu: **Use HDR**, **Lighting…** (the flyout at
its Lighting page), **Audio…** (its Audio page, while audio has no icon of its own) and
**Scenes** (your saved scenes, and saving, updating, renaming and deleting them), then the same items as the gear's menu under **Settings** and **Help and
troubleshooting**, and **Quit Lightswitch**.

## Keyboard and screen readers

- **Tab** and **Shift+Tab** move through the flyout's controls, and so do the up and down arrows
  (on a display's slider they change it). **Space** or **Enter** presses the one with the frame.
- On a slider, the left and right arrows change it by 1 and **Page up** and **Page down** by 10. **Home** and
  **End** go to its ends.
- **Ctrl+Tab** and **Ctrl+Shift+Tab** go to the next and previous tab.
- The **menu key** or **Shift+F10** opens the menu of a saved color or an audio device. **Delete** empties a saved
  color.
- **Esc** closes the flyout.
- Screen readers such as Narrator and NVDA read the flyout's controls and can use them. Until
  one asks, nothing extra is loaded.

## Settings

In the order of the settings menu. **Lighting setup…** is described under
[The Lighting page](#the-lighting-page), **Stats page…** under
[The stats page](#the-stats-page).

- **HDR for programs…** is a list of programs, by file name. Add one from its open window
  (**Add a running program…**) or by its file (**Add a file…**). While one of them runs in
  your Windows session, HDR is switched on. When the last of them has ended, HDR goes back off,
  unless you switched HDR yourself in between or it was on already. With an empty list, nothing
  is looked at. If Lightswitch or the PC is restarted meanwhile, HDR is switched off once
  Lightswitch runs again and the program doesn't.
- **Scenes by time and event…** sets times of day at which a scene comes on, for example 07:00
  Day and 22:30 Night, with a sound device and a microphone to make the defaults then (**Sound**
  and **Mic**; either, both, or only those without a scene). Each comes on once when its time is
  reached, also when the PC was asleep or off at that moment. What you change by hand afterwards
  stays until the next time. A device that isn't connected at that time is left out. **When**
  can also be an event: a program starting or closing (pick a running one or type its file
  name, such as game.exe), the PC locking or unlocking, or an audio device connecting. Programs
  are looked for every two seconds, and only while a rule waits for one.
- **Hotkeys…** gives a keyboard shortcut to each of: lighting on or off, HDR on or off, next
  scene, previous scene, lighting brighter, lighting dimmer (in steps of 10), microphone mute.
  None is set at first. Microphone mute mutes every microphone, and one that connects
  while they are muted too. Pressed again, it switches those on that it muted, and always the
  default one; if it muted none, all of them. While muted, the audio icon has a red dot and the lights picked under **Light up
  when microphone is muted** in the Settings menu (the keyboard at first) turn red. A shortcut needs Ctrl or Alt; F13 to F24 also work alone. A shortcut that another
  program uses already is refused. They work in every program while Lightswitch runs.
- **Start when signing in** is off at first (the guide shown on first start offers it too).
  It starts Lightswitch when you sign in to Windows, for your account only.
- **Lighting off when locked or asleep** is on at first; what it does is described under
  [The features in detail](#the-features-in-detail). A monitor that has never answered DDC/CI
  cannot be told apart from one that is on, so while one is connected the lights stay on when
  the displays go off. How a display counts as off, and what happens at sign-out and shut-down,
  is in [DEVICES.md](DEVICES.md).
- **Audio in its own notification icon** and **Lighting in its own notification icon** are off at
  first. On, that page leaves the flyout for a tray icon of its own (see
  [The Audio tab](#the-audio-tab)).
- **Monitor backlight while HDR is on** is off at first. Most monitors ignore their backlight
  setting in HDR mode, so while HDR is on only the SDR content slider is shown. Tick this for a
  monitor that does act on it: its Monitor backlight slider is then shown in HDR too, under SDR
  content. A monitor that is then seen to ignore it loses that slider again.
- **Memory temperatures and CPU fan** is off at first and comes only with the installer: it
  brings the memory temperatures, and the CPU temperature and fan speeds from the mainboard, to
  the stats page, and resets the Universal Screen's USB port when the screen drops off USB. See
  [Administrator rights in detail](#administrator-rights-in-detail).
- **Export settings…** writes everything Lightswitch stores for you to one text file: the
  switches, colors, scenes, hotkeys, the HDR for programs list, the scenes by time and the
  other options. **Import settings…** reads such a file, replaces the current settings with it
  and restarts Lightswitch. The settings it replaces are first written to
  `%LOCALAPPDATA%\Lightswitch\Settings before import.txt` (a message says so when they cannot
  be), which Import settings… can read back.
  Not in the file: what this PC's Razer devices answered when they
  were first asked (it is learned again), what the network tile measured on this PC (its
  fastest speeds and today's traffic), which monitors have answered DDC/CI (also learned
  again), sign-in start, the Memory temperatures and CPU fan setting (it is the whole PC's),
  the Alienware AW2725QF key file and the log. Import checks the whole file before anything
  changes: a file that was cut short is refused (its last line counts what it holds), and a
  Universal Screen picture on a network share, a network drive or a device is left out (the
  import says so before it starts; you can choose the picture again afterwards). The file holds
  your devices' serial numbers and the full paths of the pictures you chose, so look through it
  before you post it anywhere.

## OpenRGB

For most hardware, Lightswitch does not talk to the device itself. It talks to
[OpenRGB](https://openrgb.org), a separate open-source project that supports thousands of
devices.

OpenRGB is not included. If Lightswitch finds hardware that only OpenRGB can reach and OpenRGB is
missing, the Lighting page offers **Install OpenRGB**. After you confirm, it runs
`winget install OpenRGB.OpenRGB` (or opens openrgb.org if winget is not there). If OpenRGB is
already running, Lightswitch connects to it. If it is installed under Program Files but not
running, Lightswitch starts it in the background, without a window, once you switch lighting on,
and stops that copy when Lightswitch quits (at sign-out or shut-down Windows ends it). That copy
listens on this PC only; an OpenRGB too old to be told so is not started (update it, or start its
server yourself). An OpenRGB you started yourself, or one that runs as a Windows service, is left
running.

**Is it an OpenRGB problem or a Lightswitch problem?** Quit Lightswitch and open OpenRGB's own
window. If the device is missing there, or does not change color from there, report it to
[OpenRGB](https://gitlab.com/CalcProgrammer1/OpenRGB/-/work_items). If it works in OpenRGB but
not in Lightswitch, report it
[here](https://github.com/DataToolsForAll/lightswitch/issues/new/choose).

How each route works, and the programs that get in the way, are in [DEVICES.md](DEVICES.md).

## Administrator rights in detail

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
  nothing that works. It is off by default and comes only with the installer. Ticking it in the
  menu shows one UAC prompt, which installs a scheduled task that starts the helper at sign-in;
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
[HOW-IT-USES-RIGHTS.md](HOW-IT-USES-RIGHTS.md). To report a security problem, see
[SECURITY.md](../SECURITY.md).

## Sending a self-test report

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
3. [Open a device report](https://github.com/DataToolsForAll/lightswitch/issues/new/choose) and
   attach `selftest.txt` (the pictures are not needed). Say what you expected and what happened.

[DEVICES.md](DEVICES.md#reading-a-self-test-report) explains what the report contains.

## Removing it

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
