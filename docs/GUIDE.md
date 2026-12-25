# Lightswitch guide

How to use Lightswitch, page by page. What it is, how to get it and what it works with are in
the [README](../README.md).

- [Install and update](#install-and-update)
- [First start](#first-start)
- [The features in detail](#the-features-in-detail)
- [The Lighting page](#the-lighting-page)
- [The color editor](#the-color-editor)
- [Key colors](#key-colors)
- [Smart lights](#smart-lights)
- [The Audio tab](#the-audio-tab)
- [The Screen tab](#the-screen-tab)
- [The stats page](#the-stats-page)
- [If the screen freezes or is not found](#if-the-screen-freezes-or-is-not-found)
- [The menus](#the-menus)
- [Keyboard and screen readers](#keyboard-and-screen-readers)
- [Settings](#settings)
- [OpenRGB](#openrgb)
- [What Lightswitch connects to](#what-lightswitch-connects-to)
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

**Updates.** Choose **Look for a new version** in the menu, under **Help and troubleshooting**.
Lightswitch asks GitHub for the latest release and shows what is new. **Update now** then:

- for an **installed copy**, downloads the installer, checks it and starts it. Windows asks for
  administrator rights once. Lightswitch closes and starts again by itself.
- for a **portable copy**, downloads the zip, checks it, replaces the program's files in their
  folder and starts again. Other files in the folder are left alone. If the folder can't be changed
  (a read-only drive, say), Lightswitch says so.
- for a copy from **Scoop**, there is no **Update now**. The window shows the command to run: quit
  Lightswitch, then `scoop update lightswitch`.

Your settings stay. If something goes wrong, you keep the version you have, and the window says
why. **Skip this version** keeps quiet about this one until the next is out.

The check compares the file's size and its SHA-256 checksum with `SHA256SUMS.txt` on the release
page and with the checksum GitHub itself keeps. It shows that the file is the one on the release
page. It can't show that the release itself is genuine: for that the files would have to be code
signed, which they are not yet (see [UNSIGNED-BUILDS.md](UNSIGNED-BUILDS.md)).

Lightswitch doesn't look by itself. Tick **Tell me about new versions** in the settings menu and it
asks GitHub once a week, 15 to 30 minutes after its start at the earliest, and shows one notice for
a new version. It never downloads by itself.

**By hand.** The installer upgrades an installed copy in place. For a portable copy, quit
Lightswitch, then extract the new zip over the old folder. An installer replaces every file or
none: if another program is using one of them, it names the file and lets you try again, and if you
cancel, the version you had stays.

**From portable to installed.** Run the installer and leave **Start Lightswitch now** ticked on its
last page. It quits the portable copy and starts the installed one, which takes over **Start when
signing in** too. Then delete the portable folder.

**Going back** to an earlier version: run its installer. Your settings stay, and what the earlier
version doesn't know is still there when you update again. Meanwhile an effect it doesn't have shows
as another one.

**Silent installs.** `Lightswitch-<version>-Setup.exe /S` shows nothing. `/NOSTARTMENU` leaves out
the Start menu shortcut and `/DESKTOP` adds one on the desktop. An update keeps the shortcuts as
they are unless one of these, or `/STARTMENU` or `/NODESKTOP`, says otherwise.
`/D=C:\Program Files\<folder>`, last and without quotes, chooses the folder of a first install.

| Exit code | Meaning |
|---|---|
| 0 | Installed |
| 1 | Cancelled |
| 2 | The folder was refused |
| 3 | This Windows is too old |
| 4 | Another installer or uninstaller of Lightswitch is open |
| 5 | Lightswitch could not be closed |
| 6 | Installed, but **Memory temperatures and CPU fan** is off and has to be switched on again |
| 8 | A file was in use or could not be written; the version that was there is back |
| 9 | Not enough room on the drive; nothing was changed |

## First start

Lightswitch appears as an icon in the notification area (you may need to open the arrow next to
the clock to see it). The icon is a yellow sun while HDR is on and the same sun in grey
otherwise.

- **Click** the icon to open the flyout. The **Display** page has the brightness sliders and
  Redetect, and Link displays on a PC that has had more than one display. The **Lighting** page
  lists the lighting devices that were found. Its colors, effects and scenes are there from the
  first device on.
  The **Audio** page has the volume, devices and apps (see [The Audio tab](#the-audio-tab)).
  A **Screen** tab appears while a Lian Li Universal Screen is on USB (see
  [The Screen tab](#the-screen-tab)). The bar at the bottom has the HDR, Night light and
  Lighting switches, a button for Windows' display settings and the gear, which opens the
  settings menu. The HDR and Lighting switches are there once Lightswitch has seen an HDR display
  or a lighting device on this PC.
- **Middle-click** switches HDR on or off. Without an HDR display it says so.
- **The mouse wheel** over the icon sets the brightness of every display, as Link displays does
  (SDR content where HDR is on, the monitor backlight where it is off), 5% a notch. The sun is
  drawn brighter or dimmer with the primary display's brightness.
- **Right-click** opens the menu.

**Nothing is controlled until you switch it on.** On first start the master Lighting switch and
every device switch are off, and each device keeps its own lighting. Switch on the devices you want
Lightswitch to drive, or press **Switch on all** at the top of the Lighting page (there with two or
more devices, but not while another lighting program that may hold them runs). A short guide is
shown once, with buttons that open the flyout or the list of lights. It offers to start Lightswitch
when you sign in and to tell you about new versions, and neither box is ticked.

<img src="images/lighting-first-start-dark.png" width="300" alt="The Lighting page on first start, with sample devices: devices grouped by type, every switch off">

Hold the pointer over a control that has only an icon (the color dot of a group or zone, a
saved-color slot, the gear) and a tooltip says what it does.

## The features in detail

- **HDR switch.** Click the tray icon and use the HDR switch in the flyout's bottom bar, or
  middle-click the icon.
  **HDR for programs** switches HDR on by itself while a program you list is running (see
  [Settings](#settings)). Windows refuses to switch HDR while the lock screen or a screen saver
  shows. Lightswitch then does it once, when the desktop is back.
- **Brightness for every display.** Laptop screens use the same control as Windows. External
  monitors use DDC/CI (the monitor's own backlight setting). Each display shows only the slider that
  changes its brightness now, named for what it sets: **SDR content** while HDR is on (the
  brightness Windows gives SDR pictures in HDR), **Monitor backlight** while it is off. When HDR
  switches, the sliders change with it. A display with no slider that works says why instead ("Not
  adjustable: turn on DDC/CI in the monitor's menu", "Not adjustable while HDR is on", "Not
  adjustable while displays are duplicated", "Not adjustable: a virtual display"). Next to each
  display's name is a tag with its HDR state and, with more than one display, Primary or Secondary.
  **Link displays** at the foot of the Display page sets all displays with one slider of each kind;
  with HDR on for some displays and off for others, SDR content sets those with HDR on and Monitor
  backlight those with it off. A display that can't be set is named under the slider, with the
  reason. **Redetect** looks for displays again, and is greyed while it does.
  If a display's note asks for DDC/CI: open the monitor's own menu with the buttons on the monitor, switch
  **DDC/CI** on (often under System or Other), then click **Redetect**. Some docks and adapters don't
  pass it on; try a direct cable then.
- **Night light switch** in the flyout's bottom bar, for the Night light built into
  Windows. Windows has no documented way to switch it, so Lightswitch reads and writes the
  state Windows keeps in an undocumented registry value (CloudStore
  `bluelightreductionstate`). It only touches the value when it matches the layout known from
  Windows 11, and hides the switch otherwise, so a future Windows update may make the switch
  disappear. **Not available on this PC** in the settings menu then says so. If Night light was
  never used on the PC, switch it on once in Windows' own settings first. On some displays Night
  light has no visible effect while HDR is on.
- **Audio.** The volume of the default output and microphone, default devices, enhancements,
  spatial sound and each app's volume, on the Audio tab or in an icon of its own (see
  [The Audio tab](#the-audio-tab)).
- **One place for RGB lighting.** Devices are listed by type (motherboard, memory, graphics
  card, fans and strips, keyboard, mouse, smart lights and so on), each with its own switch. Nine
  effects: Static, Breathe, Cycle, Rainbow, Gradient, Heat, Screen, Beat and Spectrum.
  **Gradient** runs from a first
  color to a second along each zone. **Heat** follows the GPU or CPU temperature: the first
  color at 40 °C and below, the second at 70 °C and above, blended in between. Both
  temperatures can be changed under the effect.
  **Screen** follows the colors of the main display, left to right along each zone.
  **Beat** pulses with the bass of whatever plays, and **Spectrum** shows low to high notes along
  each zone.
  To make something dark, switch it off or set its brightness to 0. A color can be set for
  everything, for a group or for one zone (see [The color editor](#the-color-editor)), and for
  single keys or LEDs (see [Key colors](#key-colors)).
- **Smart lights.** WLED, Philips Hue, Nanoleaf and Govee lights on your home network (see
  [Smart lights](#smart-lights)).
- **Scenes.** A scene is a lighting set-up under a name. **Scenes…** on the Lighting page and
  **Scenes** in the icon's menu list yours first, then nine ready-made ones: Warm white, Focus
  (cool white), Evening, Night (dim red), Ocean, Forest, Sunset, Neon and Rainbow.
  - A ready-made scene changes colors, effect, speed and brightness for everything, and never
    switches a device or zone on or off. Colors that a group or zone had of its own go with it.
    The colors of single keys stay, and so does a built-in mode chosen for a device.
  - **Undo** in the same menu brings back the lighting from before a scene, yours or ready-made,
    until you quit. After several scenes in a row it is the lighting from before the first.
  - **Save the current lighting as a scene…** saves your own, with the colors of single keys.
    **Also remember which devices are on** is ticked at first. Unticked, the scene holds colors
    only, and the devices' switches and built-in modes stay as they are.
  - **Save a copy** makes one of your own from any scene. **Update with the current lighting**,
    **Rename** and **Delete** are for your own; updating and deleting ask first.
  - A scene switches the lighting on if it is off. If no device is switched on, Lightswitch says
    what to do.
  - Scenes also come on with a hotkey, at a time of day, on an event, or with `lsw`.
- **Lights out when nobody is looking.** Everything that is switched on goes dark, and comes back
  when you return. Two options in the settings menu, under **Lighting options**, say when; both are
  on at first. **Lighting off when locked or asleep**: when the PC is locked or goes to sleep;
  signing out and shutting down leave the lights dark too. **Lighting off when the monitors are
  off**: when Windows switches the displays off, or no display is on any more (the monitors
  switched off with their own buttons, or only the virtual display of a streaming or remote desktop
  program left). Untick that one to see your lights while you use the PC from afar. Smart lights light the room, so they have a rule of their own (see
  [Smart lights](#smart-lights)).
- **Experimental: monitors off while you use the PC from afar.** Off at first; switch it on in the
  settings menu under **Experimental**. While a remote desktop or streaming program shows the PC on
  a virtual display, the Display page then has a **Monitors** switch. Off, the PC's own monitors
  leave Windows' desktop and go to sleep, and everything is on the virtual display. A question there
  asks whether they are to stay off; without an answer they come back after 15 seconds. They also come
  back when the virtual display goes, before the PC sleeps, when Lightswitch quits and when the PC
  restarts, each where it was. When Windows refuses that, on the lock screen for example, Lightswitch goes
  on trying, and at once when you unlock. The switch is also in the icon's menu, as a hotkey and as `lsw monitors off`. Leave the
  monitors switched on when you go: one that is off at its own button can't be turned on by any
  program, and the switch then says so. In front of dark monitors, **Win+P** brings them back too.
  Windows' own Remote Desktop needs none of this: it blanks the monitors itself. It has not been
  tried with real monitors yet.
- **Hotkeys** for lighting on or off, HDR on or off, the next and the previous scene, single
  scenes, lighting brighter or dimmer, and microphone mute. They work in every program.
- **Lian Li Universal Screen.** Show a picture, a GIF or a live stats page (clock, CPU, graphics
  card, memory, network) on the 8.8 inch screen, from its own **Screen** tab in the flyout.
- **Export and import** of all your settings, as one text file, for a reinstall or a second
  PC.
- **Hands devices back.** When you quit from the menu, each device goes back to its own
  software (not at sign-out or shut-down: see Lights out above). A device you switch off goes
  dark (see [DEVICES.md](DEVICES.md)).
- **Two people signed in.** Only the Lightswitch of whoever uses the PC drives the lights, sound
  devices, HDR and scenes. The other one hands everything back until its user returns.
- **`lsw` command-line tool** for scripts, shortcuts and Stream Deck buttons. It is in the
  installation folder (`C:\Program Files\Lightswitch\lsw.exe`, not on the PATH) and in the portable
  zip. `lsw --help` lists everything.
  - **HDR:** `lsw hdr on`, `lsw hdr off`, `lsw hdr toggle`,
    `lsw hdr status [-m short|long|exitcode]` (`hdr` may be left out). `on` and `off` exit with 1
    when a display that can do HDR did not end up in the requested state. A switch that did not
    take says why in one line on stderr.
  - **Lighting:** `lsw scene list`, `lsw scene "Warm white"`, `lsw lights on`, `off`, `toggle` or
    `status`, `lsw brightness 0-100`, and
    for the monitors `lsw monitors off`, `on`, `toggle` or `status`. These need Lightswitch to be running, signed in as the
    same user. A saved scene comes before a ready-made one of the same name, and the ready-made
    ones answer to their English names in any language. `lsw brightness` moves the main
    brightness: a group or zone with a color of its own keeps its own.
  - **Exit codes for the lighting:** 0 done, 1 done but no lighting device is switched on, 3 the
    command line was not understood, 4 Lightswitch isn't running or doesn't answer, 5 no scene of
    that name.

## The Lighting page

The Lighting card at the top has the master switch, and **Scenes…** next to it to save the
lighting as a scene or bring one back. Below it, devices are grouped by type. Each group,
device and zone has its own switch. A Razer keyboard can also be turned to 0 with its own
brightness keys: Lightswitch's level for it goes to 0 too, and a key up or the slider lights it
again. A group's or a zone's color dot opens a color editor for
it alone; a small dot on it means it has a color of its own. Its brightness slider alone gives it
no color: it goes on following the main color and effect, at that brightness. In a group with a
single light, the group's editor and the light's change the same thing. A line that differs from
what it follows has an arrow: click it to follow again. **Match all** at the top does that for every
light (colors of single keys stay), and **Undo**, in its place right after, brings the looks back.
The chevron before a device with several zones hides them; one with more than four starts closed. The switches stay as you set them
when Windows numbers a USB device anew (after it goes into another port, or a hub or driver
above it changes).

<img src="images/lighting-many-devices-light.png" width="300" alt="The Lighting page in light mode with many sample devices, a notice about Corsair iCUE and one about Windows Dynamic Lighting">

Devices of the same name, such as four memory modules, have a number behind it. **Identify** shows
which is which. When several headers of one device were split, a part's name says which header it is on
if another has a part of that name.

When two or more lighting programs that may hold your devices run, one line at the top of the page
names them, and Lighting setup says what to do about each.

A zone row has a **…** button when there is something to do with it (a right-click on the
button, or the menu key with it in focus, opens the same menu):

- **Identify (flash for 10 seconds)**, to find which LEDs it is, on a zone that is driven.
- **Key colors…** (**LED colors…** on a zone without keys), to give single keys or LEDs a color of
  their own (see [Key colors](#key-colors)). A tick shows that some have one.
- **Number of LEDs…**, on a zone whose LED count can be set, such as an addressable header
  (most fans have 12 LEDs each).
- **Split into parts…**, to divide a header that chains several fans into a row per fan, each
  with its own switch and color.

The last two open **Lighting setup** at that zone (**Split into parts…** with its Split window
open). **Lighting setup…** at the bottom of the page opens it too, and so does the gear's menu.
Beside that link is **Find smart lights…** (**Smart lights…** once you added one). The window lists
every device and zone with its switch, LED count, connection and notes, and has the buttons to
switch a zone on or off, identify it, use the group's color, set its LED count (**Set**), split it
(**Split…**) and color its keys or LEDs (**Key colors…** or **LED colors…**). It also has **Smart
lights…**, **Rescan**, **Open diagnostics log** and **Run the self-test**. What only some PCs have is
shown only on those: a status line for OpenRGB, Razer and Lian Li where they are there, the tick box
**Drive Razer devices directly (not through Synapse’s Chroma SDK)** with a Razer device and Synapse 3
running (Synapse 4 doesn't show other programs' colors, so there is no choice with it), **Restart
OpenRGB** (**Start OpenRGB** when Lightswitch has none to restart) with OpenRGB installed, **Close
them…** while a lighting program it can close is in the way (see
[Programs that get in the way](DEVICES.md#programs-that-get-in-the-way)), and **Reconnect the
screen** while a Universal Screen is on USB.

If OpenRGB stops answering, a **Restart OpenRGB** button also appears at the foot of the
Lighting page. A restart says how far it is: closing, starting again, "Initializing" with the
number of devices found so far, and "Restart complete" once OpenRGB has as many devices as
before the restart (the message stays for ten seconds), or that OpenRGB did not come back.

With two or more Lian Li wireless receivers, the cables of all of them are in one row, **Lian Li
wireless receiver**. A second Universal Screen shows the same picture as the first, at the same
brightness, and its ring and its LCD are **LED ring 2** and **LCD 2**. This was tried with simulated
receivers and screens only.

**Untested** in a row means that Lightswitch can drive the device from what is publicly known about
it, but nobody has tried it yet. It stays off until you switch it on, **Switch on all** leaves it
alone, and so does the switch of a group that has other devices too. If you try one, please say on
GitHub whether it works, with [a self-test report](#sending-a-self-test-report).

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
- **The effects**: Static, Breathe, Cycle, Rainbow, Gradient, Heat, Screen, Beat and Spectrum. When
  the effect uses two colors (Gradient, Heat, Beat and Spectrum), a **First color / Second color**
  choice sits on top, and the color tools work on the one chosen.
- **Brightness**, and **Speed** for the effects that move. Screen follows the display instead. On
  Beat and Spectrum it is **Reaction**, from calm to fast.

**Heat** reads the graphics card's temperature every two seconds, and only while a look uses
the effect and the lights are on. It can follow the CPU instead: Windows offers no CPU
temperature, so that one comes from the sensor helper (**Memory temperatures and CPU fan**),
MSI Afterburner or LibreHardwareMonitor. When there is no reading, the first color shows, and
the editor says so.

**Screen** copies the main display's picture about 30 times a second, only while a look uses
the effect and the lights are on, and keeps nothing of it: each zone shows the colors from the
left of the picture to the right, the vivid parts counting most, eased so they don't flicker.
With HDR on, the picture is read in HDR and brought down to the display's SDR white. On some
laptops with two graphics cards Windows doesn't allow that, and the picture is taken five times a
second. When there is no picture to follow, the lights show the look's color and the editor says
so. When the picture flashes more than three times a second, the lights don't follow the flashing:
the part of the picture that flashes becomes an even light until it stops. Cuts and movement
come through as they are.

**Beat** and **Spectrum** follow the sound of the default output, from any app, only while a look
uses one of them and the lights are on. They listen to the output, never to a microphone, and keep
and send nothing. They were tried with a test beat so far, not with much music.

- **Beat** pulses with the bass, in the second color on strong beats.
- **Spectrum** goes from low notes in the first color to high notes in the second. A zone with a
  single LED shows the overall loudness.
- Slow devices (memory, most graphics cards and mainboards, Alienware monitors and wireless Lian Li
  devices) show the overall loudness, smoothed.
- The lights adapt to how loud the music is, so the volume sliders may change little. In silence
  they keep a low glow.
- No light flashes more than three times a second, so with fast music (above about 176 beats a
  minute) a pulse is left out now and then.
- If a program has the sound output for itself (exclusive mode), or no output is connected, the
  editor says so and the lights show the first color.

## Key colors

**Key colors** gives single keys of a keyboard, or single LEDs of any zone, a color of their own.
The rest keeps the look, whatever its effect. The colors follow the look's brightness and go dark
with it. Open the window with the **Keys** or **LEDs** button beside a zone's name on the Lighting
page, from its **…** button or from Lighting setup. Of keyboards, only the Razer Pro Type Ergo has
been tried so far, so please report a key that is in the wrong place on yours.

<img src="images/key-colors-dark.png" width="600" alt="The Key colors window with a sample keyboard: WASD in red, the numbers in yellow, the F keys in purple and the arrows in blue, buttons that select a group of keys, and the color choices below">

- **Select:** click a key, or drag a box around several. With **Ctrl**, a click adds or takes out
  one and a box adds what is in it; **Shift** selects up to the one you click. The buttons above
  select many at once: All, Letters, Numbers, WASD, Arrows, F keys, Modifiers and Number pad on a
  keyboard; All, Every other, First half and Second half on other zones; and on both **Colored**,
  everything with a color of its own. With **Ctrl** they add to the selection.
- **Press a key** selects the keys you press, until you click or a few seconds after the last one.
- **Color:** the base colors, black (the key stays dark), your saved colors or a palette, and the
  hue and saturation bars. The arrow at the end of the second row chooses what that row shows.
- **Clear** gives the selected keys back to the look, **Clear all** every key, whatever is selected.
  **Undo** and **Redo** go through what you did.
- **Clear all key colors…** (**Clear all LED colors…**) in a zone's **…** menu on the Lighting page
  does it for the whole device, all its zones, without opening the window. It asks first.
- The device shows the colors while you choose, if it is switched on. **Save** keeps them, and
  **Cancel** drops them.

A keyboard shows its keys where OpenRGB, Razer or the keyboard itself says where they are, named as
your Windows keyboard layout prints them. On a Razer keyboard the picture is the full size one, so
a smaller model has places in it without a key. The Razer Pro Type Ergo has 19 lights under all its
keys: keys that share a light are selected and change together. A keyboard that doesn't say shows numbered LEDs,
without **Press a key**. One driven through Windows Dynamic Lighting may say it only once it is
switched on.

Key colors are not there for zones run through Razer's Chroma SDK (Synapse), for devices with
built-in modes only, and for a screen's backlight. At most 256 zones and 4,096 LEDs in each can have
them.

## Smart lights

Lightswitch can light WLED, Philips Hue, Nanoleaf and Govee lights on your home network along with
the PC. This was tried with simulated lights only so far, so please report how yours do.

1. Press **Find smart lights…** at the foot of the Lighting page, then **Find smart lights** in the
   window. The search takes about ten seconds and stays inside your network. Windows may ask whether
   Lightswitch may use the network. Only Govee lights need a yes, for private networks.
2. Select what was found.
   - **WLED:** press **Add**. In WLED, **Receive UDP realtime** (Config > Sync Interfaces) has to be
     on, as it is at first.
   - **Govee:** turn on **LAN Control** for the light in the Govee Home app first, then press
     **Add**. Not every Govee model has it.
   - **Philips Hue:** press **Pair**, then the round button on the bridge, within a minute. Then
     select the lamps you want (**Ctrl+A** selects all) and press **Add**.
   - **Nanoleaf:** press **Pair**, then hold the controller's power button for 5 to 7 seconds, until
     its light flashes.
3. On the Lighting page, switch the light on under **Smart lights**. Until then it is left alone.
   The switch of the group is for all of them at once.

A light has the name it has in its own app. Rename it there, and Lightswitch follows the next time it
connects to the light.

**Not found?** Type its address and press **Look there**. The light's own app or your router's list of
devices shows the address. Only addresses on a home network are taken. If the router gives a light
another address later, Lightswitch finds it again.

**When you are away from the PC.** Smart lights light the room, so they stay as they are while the
PC is locked or its displays are off. (With the Screen effect, the last colors stay.) When Lighting
is switched off, the PC sleeps or shuts down, or Lightswitch quits, each light goes back to what it
showed before. After sleep the lights come on again once you have unlocked the PC. Tick **Dark with
the PC (locked, asleep, shut down)** to have a light go off with the PC's own lights instead.

**Forget** asks first, then gives the light back and removes it from this PC, with its key when no
other lamp needs it. A Hue Bridge keeps
Lightswitch in its list of apps, where you can remove it in the Hue app.

What to expect:

- Up to 64 lights. Hue and Govee lamps take only a few changes a second, so fast effects look calmer
  on them.
- A Govee light shows one color for the whole light. A scene that was running on it can't be
  started again. Its on and off, brightness and color come back.
- The brightness limit set in WLED may still apply on top.
- Another program that sends colors to the same light, such as a Hue Sync session, competes with
  Lightswitch.
- **Light up when microphone is muted** leaves smart lights out, also with **All lighting**.

What goes over the network is under [What Lightswitch connects to](#what-lightswitch-connects-to).

## The Audio tab

Everything Windows' own sound settings and volume mixer offer most often, read from Windows and
written back to it. Lightswitch keeps only which devices you chose and their volume (see
**Remembering devices** below).

- **Output.** The heading has an **Enhancements** and a **Spatial** button. Under it, the volume,
  mute button and the name of the default output device. Below that, every output device, named
  by its hardware ("Arctis Nova Pro Wireless") where Windows' own name only says what kind it is
  (speakers and headphones on one sound chip keep their own names),
  with a level bar along its bottom while sound goes through it. A click on a device makes it the
  default (the one sound plays through). Its icon mutes it when it is the default or the
  communications device, or is muted; on another device it makes it the default. The **star**
  is filled green on the default device; on another it makes that one the default, for calls too
  while one device has both roles. The
  **phone** is filled green on the default communications device (for calls); on another it
  makes that one the communications device. Clicked where it is filled, either gives the role
  to another device, which the tooltip names.
- **Order.** Drag a device up or down to put the list in your order. It is also the order in which
  devices take over when the one in use leaves or a better one comes back (see **Remembering
  devices** below); dragging alone doesn't switch the sound. A device with both an output and a
  microphone, such as a headset, moves in both lists. The order for calls follows, unless you gave
  calls their own.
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
  meanwhile). It records nothing. Bluetooth microphones are left alone: listening would switch the
  headset to call quality.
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
in the list keeps your order until you drag a device or use **Move up**, **Move down** or **Forget
this device**. A newly connected Bluetooth device not yet in the list takes the role right away when
Windows switches to it, and a Nova Lite headset that reports itself powered off is skipped for
automatic switching (though you can still pick it yourself). A device that comes back at another
volume than it had when it left (some reset to full when they connect) gets its volume back too.
When Lightswitch starts, the device you picked last stays the default, or gets the role back;
only when that one isn't there does the order decide.
**Remember audio devices** in the settings menu, under **Audio options**, switches all of this off.

Setting a default device, disabling or enabling one, and switching enhancements and spatial sound
use the interface Windows' own Sound control panel uses. It is undocumented, unchanged since
Windows 7, and needs no administrator rights. A spatial format whose app is not installed or
licensed (Dolby Atmos, DTS) is refused by Windows, and the page says so.

**Its own icon.** The button at the right end of the Audio tab, or **Audio in its own
notification icon** in the settings menu, under **Audio options**, moves the page to a tray icon of
its own. Windows puts
a new icon under the ^ arrow next to the clock; drag it onto the taskbar to keep it in sight.
The icon's tooltip names the default output and its volume, and a bar at its right edge shows the
volume, empty while muted. With the pointer on the icon, the mouse wheel sets the volume (2% a
notch) and a middle click mutes or unmutes. Its right-click menu has **Back into Lightswitch**,
**Sound settings…**, **Volume mixer…** and **Quit Lightswitch**.

**Lighting in its own icon.** The Lighting tab has the same pop-out button, and the settings menu
has **Lighting in its own notification icon** under **Lighting options**. The bulb is drawn as
bright as the lighting, and fainter still while the lighting is off. A middle click switches the
lighting on or off, and the mouse wheel sets its brightness (10% a notch, as the hotkeys do). **Back
into Lightswitch** at the foot of its page, or **Back into Lightswitch** in its right-click menu,
returns it. Display, and Screen while there is one, stay with the sun icon.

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
the sensor helper (see [Administrator rights in detail](#administrator-rights-in-detail)) on
mainboards with an ITE or a Nuvoton sensor chip. On others the CPU temperature comes from MSI
Afterburner, and the CPU fan and pump from LibreHardwareMonitor or Open Hardware Monitor, while one
of them runs.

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
port. With two screens it looks after each of them, once both were connected at the same time. If you don't have
the screen any more, say so under **Not available on this PC**: the helper then leaves the port alone.

If that does not bring the screen back, or the setting is off, switch the PC's power supply off
for a minute, or unplug the screen's USB cable and plug it in again. Restarting Windows does not
do it, since the USB ports keep their power.

## The menus

The gear in the flyout's bottom bar opens the settings menu:

- **Lighting setup…**, **Scenes by time and event…**, **Stats page…**, **HDR for programs…**,
  **Hotkeys…**
- **Start when signing in**, **Tell me about new versions**, **Monitor backlight while HDR is on**
- **Lighting options**: Lighting off when locked or asleep, Lighting off when the monitors are off,
  Lighting in its own notification icon,
  Memory temperatures and CPU fan
- **Audio options**: Remember audio devices, Light up when microphone is muted, Audio in its own
  notification icon
- **Export and import**: Export settings…, Import settings…
- **Experimental**: Switch the monitors off while a virtual display is used
- **Help and troubleshooting**: Quick guide…, Full guide (opens your browser), Look for a new
  version… (it reads **New version** and its number once a newer one was found), Run the self-test,
  Open diagnostics log, About Lightswitch…
- **Not available on this PC**
- **Quit Lightswitch**

[Settings](#settings) explains each one.

Items for something this PC has never had (an HDR display, lighting, a Lian Li Universal Screen, the
sensor helper of an installed copy), and Night light where Windows' setting can't be read, are under
**Not available on this PC**. Click one to read what it needs. It appears in its place once
Lightswitch sees such a device. Something that was there before and isn't now, such as a monitor that
is switched off, stays in its place, greyed, and says why. If you don't have it any more, choose it
under **Not available on this PC**: Lightswitch asks, and takes its controls away until one is
connected again.

A right-click on the tray icon opens the icon's menu: **Use HDR**, **Lighting…** (the flyout at
its Lighting page), **Scenes**, **Audio…** (its Audio page, while audio has no icon of its own),
then the same items as the gear's menu under **Settings** and **Help and troubleshooting**, and
**Quit Lightswitch**. **Not available on this PC** is at the end of **Settings** there.

## Keyboard and screen readers

- **Tab** and **Shift+Tab** move through the flyout's controls, and so do the up and down arrows
  (on a display's slider they change it). **Space** or **Enter** presses the one with the frame.
- On a slider, the left and right arrows change it by 1 and **Page up** and **Page down** by 10.
  **Home** and **End** go to its ends.
- **Ctrl+Tab** and **Ctrl+Shift+Tab** go to the next and previous tab.
- The **menu key** or **Shift+F10** opens the menu of a zone's **…** button, a saved color or an audio
  device. **Delete** empties a saved
  color.
- **Esc** closes the flyout.
- Screen readers such as Narrator and NVDA read the flyout's controls and can use them. Until
  one asks, nothing extra is loaded.
- In **Key colors**, **Tab** goes from one group of controls to the next and the arrow keys move over
  the keys. **Space** selects, **Shift** with an arrow key selects several, **Ctrl+A** all.
  **Delete** clears, **Ctrl+Z** and **Ctrl+Y** undo and redo, and **Esc** closes and asks if
  something isn't saved. Screen readers read each key with its color and whether it is selected.
- The Smart lights window reads out what to do next ("Press the round button on the Hue Bridge now")
  when it changes.

## Settings

**Lighting setup…** is described under [The Lighting page](#the-lighting-page), **Stats page…**
under [The stats page](#the-stats-page). Where each item is in the menu is under
[The menus](#the-menus).

- **HDR for programs…** is a list of programs, by file name. Add one from its open window
  (**Add a running program…**) or by its file (**Add a file…**). While one of them runs in
  your Windows session, HDR is switched on. When the last of them has ended, HDR goes back off,
  unless you switched HDR yourself in between or it was on already. With an empty list, nothing
  is looked at. If Lightswitch or the PC is restarted meanwhile, HDR is switched off once
  Lightswitch runs again and the program doesn't.
- **Scenes by time and event…** sets times of day at which a scene comes on, for example 07:00
  Day and 22:30 Night, with a sound device and a microphone to make the defaults then (**Sound**
  and **Mic**; either, both, or only those without a scene). Ready-made scenes can be picked too,
  marked (ready-made). Each comes on once when its time is
  reached, also when the PC was asleep or off at that moment. What you change by hand afterwards
  stays until the next time. A device that isn't connected at that time is left out. **When**
  can also be an event: a program starting or closing (pick a running one or type its file
  name, such as game.exe), the PC locking or unlocking, or an audio device connecting. Programs
  are looked for every two seconds, and only while a rule waits for one.
- **Hotkeys…** gives a keyboard shortcut to each of: lighting on or off, HDR on or off, next scene,
  previous scene, lighting brighter, lighting dimmer (in steps of 10), microphone mute. None is set
  at first. Next and previous scene go on from the scene that came on last and say its name by the
  icon; with no scene saved, they go through the ready-made ones. Up to eight scenes, your own or
  ready-made, can have a shortcut each: on the right, choose the scene, then press the keys in the box
  beside it. A scene you rename keeps its shortcut, and one you delete frees it. A PC
  without HDR or lighting shows only the shortcuts it can use. Microphone mute mutes every
  microphone, and one that connects while they are muted too. Pressed again, it switches those on
  that it muted, and always the default one; if it muted none, all of them. While muted, the audio
  icon has a red dot and the lights picked under **Light up when microphone is muted** (in the
  settings menu under **Audio options**; the keyboard at first) turn red. A shortcut needs Ctrl or
  Alt; F13 to F24 also work alone. A shortcut that another program uses already is refused. They
  work in every program while Lightswitch runs.
- **Start when signing in** is off at first (the guide shown on first start offers it too).
  It starts Lightswitch when you sign in to Windows, for your account only.
- **Tell me about new versions** is off at first. It asks GitHub once a week for the latest version
  and shows one notice when there is a newer one (see [Install and update](#install-and-update)).
- **Lighting off when locked or asleep** and **Lighting off when the monitors are off** are on at
  first; what they do is described under [The features in detail](#the-features-in-detail). Up to
  0.11.1 they were one option; an update sets both as that one was. A monitor that has never answered DDC/CI
  cannot be told apart from one that is on, so while one is connected the lights stay on when
  the displays go off. How a display counts as off, and what happens at sign-out and shut-down,
  is in [DEVICES.md](DEVICES.md). With another person signed in and using the PC, your Lightswitch
  hands its lights back until you return, whatever these settings say.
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
- **Export settings…** writes everything Lightswitch stores for you to one text file: the switches,
  colors, scenes, hotkeys, the HDR for programs list, the scenes by time and the other options.
  **Import settings…** reads such a file, replaces the current settings with it and restarts
  Lightswitch. The settings it replaces are first written to
  `%LOCALAPPDATA%\Lightswitch\Settings before import.txt` (a message says so when they cannot be),
  which Import settings… can read back. The files of earlier imports stay there under their date and
  time. An import that is interrupted is taken back at the next start. Not in the file:
  - the keys of Hue and Nanoleaf lights, because anyone who has them could control the lights (on
    another PC, pair them again under Smart lights), and what each smart light showed before;
  - what Lightswitch learns again by itself: what this PC's Razer devices answered when they were
    first asked, and which monitors have answered DDC/CI;
  - what the network tile measured on this PC (its fastest speeds and today's traffic);
  - sign-in start, and the Memory temperatures and CPU fan setting (it is the whole PC's);
  - the Alienware AW2725QF key file and the log.

  Import checks the
  whole file before anything changes: a file that was cut short is refused (its last line counts
  what it holds), and a Universal Screen picture on a network share, a network drive or a device is
  left out (the import says so before it starts; you can choose the picture again afterwards). The
  file holds your devices' serial numbers, the names and addresses of your smart lights and the full
  paths of the pictures you chose, so look through it before you post it anywhere.

## OpenRGB

For most hardware, Lightswitch does not talk to the device itself. It talks to
[OpenRGB](https://openrgb.org), a separate open-source project that supports thousands of
devices.

OpenRGB is not included. If Lightswitch finds hardware that only OpenRGB can reach and OpenRGB is
missing, the Lighting page offers **Install OpenRGB**. After you confirm, it runs
`winget install OpenRGB.OpenRGB` (or opens openrgb.org if winget is not there). If that fails, the
page says so. If OpenRGB is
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
[here](https://github.com/OverbuiltWorks/lightswitch/issues/new/choose).

How each route works, and the programs that get in the way, are in [DEVICES.md](DEVICES.md).

## What Lightswitch connects to

By itself, nothing outside your PC. This is all there is:

| Where | When | How to keep it off |
|---|---|---|
| GitHub (github.com, api.github.com and \*.githubusercontent.com) | You choose **Look for a new version**, click the notice about a new version, or press **Update now** | Don't choose it |
| The servers that say whether a signing certificate was revoked (Microsoft's, for Lightswitch's own) | You press **Update now** in a signed copy, and Windows doesn't know yet | Don't choose it |
| GitHub (api.github.com) | Once a week while **Tell me about new versions** is ticked | Leave it unticked, as it is at first |
| Your home network, to look for smart lights | You press **Find smart lights** or **Look there**. Also when a light you added and switched on doesn't answer, as it may have another address now | Don't press them, and add no smart lights |
| The smart lights you added | While they are switched on in Lightswitch, and to pair, give back or forget them | Switch them off on the Lighting page, or press **Forget** |
| OpenRGB on this PC (127.0.0.1) | While Lightswitch runs. This never leaves the PC | Nothing to keep off |

The request to GitHub holds nothing about you, your PC or your version. GitHub sees your internet
address, as any website does. There are no usage statistics and no crash reports.

**Full guide** and **Release page** open a page in your browser. **Install OpenRGB** has Windows'
package manager (winget) download OpenRGB after you confirm.

## Administrator rights in detail

Lightswitch never runs with administrator rights. Started with "Run as administrator", it starts
itself again as you. With User Account Control switched off, or in Windows' built-in Administrator
account, every program gets those rights; there it starts itself again with the rights taken out
(not tried on such a PC yet). What needs them (**Memory temperatures and CPU fan**, restarting an
OpenRGB service, **Reconnect**, closing a background service) may not work from Lightswitch there.
Sign-in start is a plain per-user entry.

- **Memory temperatures and CPU fan** shows the memory temperature, and from the mainboard's
  sensor chip the CPU's temperature and the CPU fan's and pump's speed and percentage, on the
  Universal Screen's stats page. Memory temperatures need DDR5 modules, or DDR4 modules with a
  sensor (many have none), on an AMD or Intel chipset. The mainboard's chip can be an ITE or a
  Nuvoton one. Intel memory, DDR4 and Nuvoton chips were tried with simulated hardware only. It also
  needs [PawnIO](https://pawnio.eu), a separate driver, and OpenRGB, whose folder has the PawnIO
  modules it uses. If your mainboard's chip has no CPU temperature, an administrator can put
  PawnIO's module `AMDFamily17.bin` (AMD Ryzen) or `IntelMSR.bin` (Intel) from
  [PawnIO.Modules](https://github.com/namazso/PawnIO.Modules/releases) beside `lsw-sensors.exe`; the
  helper then reads the CPU's own sensor. Reading the memory sensors and the mainboard's sensor chip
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
- Installing, updating an installed copy and uninstalling need rights (one UAC prompt each). The
  uninstaller leaves your settings and log in place and tells you where they are.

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
   names, the PC name, paths under your user folder, account SIDs, serial numbers, MAC addresses,
   home network addresses, the names and ids of smart lights, USB instance ids and device paths
   (only vendor and product ids are kept), but check before you share it.
3. [Open a device report](https://github.com/OverbuiltWorks/lightswitch/issues/new/choose) and
   attach `selftest.txt` (the pictures are not needed). Say what you expected and what happened.

[DEVICES.md](DEVICES.md#reading-a-self-test-report) explains what the report contains.

## Removing it

- **Installed copy:** Settings > Apps > Installed apps > Lightswitch > Uninstall (one UAC
  prompt). It removes the program, its shortcuts, the sensor helper's scheduled task and its
  note of where the screen's port is, and the sign-in entries of the accounts that are signed in at
  that moment. It leaves your settings and log; to remove them too, delete the
  registry key `HKEY_CURRENT_USER\Software\Lightswitch` and the folder
  `%LOCALAPPDATA%\Lightswitch`, for each account that used it. Two more folders exist only if
  they were used: `%APPDATA%\Lightswitch`, if you put the Alienware AW2725QF key file or a
  translation there, and `%TEMP%\Lightswitch`, if the self-test ever wrote its report there.
- **Portable copy:** if you ticked **Start when signing in**, untick it in the settings menu
  (otherwise the sign-in entry stays), then quit Lightswitch from its menu and delete the
  folder. Your settings, log and the other folders stay as above.
