# Changelog

## 0.9.0 (beta)

The first public release.

### What it does

- **HDR switch** in the tray: click the icon and use the switch, or middle-click the icon.
- **HDR for programs**: a list of programs by file name. While one of them runs, HDR is on;
  when the last has ended, HDR goes back off, unless you switched it yourself in between or it
  was on already. With an empty list nothing is looked at.
- **`lsw`, a command-line tool**: `lsw hdr on`, `off`, `toggle` and `status [-m short|long|exitcode]`
  (`hdr` may be left out). `on` and `off` exit with 1 when a display that can do HDR did not end
  up in the requested state.
- **Brightness slider for every display**: built-in screens through Windows, external
  monitors through DDC/CI (with NVIDIA's I2C route as a fallback). Each display shows only the
  slider that changes its brightness now: **SDR content** while HDR is on, **Monitor
  backlight** while it is off ("Monitor backlight while HDR is on" in Settings adds the
  backlight in HDR for monitors that follow it), and the sliders change when HDR switches. A
  display with none that works says why. Each display shows its HDR state and whether it is
  the primary display. **Link displays** gives one slider of each kind for all displays (with
  HDR on for some and off for others, each slider names the displays it moves and their
  state, "Primary – HDR On"), and
  when there are more displays than fit on screen they are linked anyway; **Redetect** looks
  for displays again. The tray icon is a yellow sun while HDR is on
  and a grey one while it is off.
- **The gear in the flyout** opens the settings menu: Lighting setup, the stats page's
  options, HDR for programs, Scenes by time, Hotkeys, the settings switches, export and import,
  help and Quit, each one click away. The tray icon's right-click menu has the same items
  under Settings and Help and troubleshooting.
- **Night light switch** in the flyout's bottom bar, beside the HDR and Lighting switches, for
  Windows' own Night light. It relies on an undocumented Windows registry format and hides
  itself when the format is not the known one.
- **RGB lighting in one place**, through Windows Dynamic Lighting, OpenRGB, and Lightswitch's
  own drivers for Razer devices, Lian Li Strimer Wireless and Universal Screen, and Alienware
  monitors.
  - Devices are grouped by type (motherboard, memory, graphics card, cooling, fans and strips,
    case, keyboard, mouse, mouse mat, headset, monitor, screen, other), built from what is
    found on your PC. Anything that cannot be classified is listed under Other, never dropped.
  - Every device and zone has its own switch. Nothing is controlled until you switch it on.
    A device Windows numbers anew (another USB port, a hub or a filter driver above it
    changed) keeps its switches: they are carried over to its new name.
  - Six effects that look the same on every device: Static, Breathe, Cycle, Rainbow, Gradient
    and Heat. Gradient runs from the first colour to the second along each zone. Heat shows
    the first colour while the graphics card is at 40 °C or cooler and the second from 85 °C,
    in steps between; it reads the card's temperature (NVIDIA or Radeon) every two seconds,
    only while a look uses it, and shows the first colour when there is no reading.
  - A colour can be set for everything, for a group or for one zone. The colour editor has ten
    base colours; under them a second row, the same in every editor, that shows ten slots for
    colours of your own (click an empty slot to save the current colour; a middle click
    replaces or empties a slot, a right-click has a menu) or one of eight ready-made palettes
    (Pastel, Neon, Gothic, Sunset, Ocean, Forest, Ice, White tones); a colour bar; and a
    saturation slider from white to the full colour. For the two-colour effects it has a First
    colour / Second colour choice.
  - Devices that cannot be set LED by LED offer their own built-in modes instead.
  - Off means dark: a switch, or brightness 0, makes something dark. The master switch turns
    everything that is switched on dark, and a device, zone or group switched off by itself
    goes dark too. Quitting hands every device back to its own software.
  - **Lights out when nobody is looking**: when the session is locked, the displays switch off
    or the PC goes to sleep, everything that is switched on goes dark, and comes back on
    unlock, display on or resume. On by default; "Lights out when locked or asleep" in the
    Settings menu switches it off. It also goes dark when no display is on any more: when
    every display Windows drives is virtual (its driver says so, or its graphics adapter is one
    Windows enumerates from software, as the virtual displays of game streaming and remote
    desktop programs are, even where they report HDMI), is still listed with no monitor behind
    it (a monitor switched off with its own power button), or is a monitor that has answered
    DDC/CI before (in this run or an earlier one: Lightswitch remembers which monitors answer)
    and has stopped answering. That is seen on two looks in a row a few seconds apart before
    the lights go out, and they come back as soon as a monitor answers again or a new
    display appears. The monitors are asked every 5 seconds (every 2 while the lights are out
    for this), with one brightness read each, and not at all with the setting off or while the
    lights are out for another reason. A monitor never seen answering DDC/CI cannot be told
    apart from one that is on, so it keeps the lights on. The log says what a detection
    found about a display when that differs from the last detection, when the watch starts,
    and each time the lights go out or come back for this, and why. The monitors are detected
    again when a display comes, goes or changes, HDR is switched or the PC wakes; a USB device
    coming or going does not ask them anything, and an Alienware monitor that stays plugged in
    stays logged in.
    Signing out and shutting down leave the lights dark as well: they go dark when Windows
    asks whether the session may end, and when it ends nothing is handed back to its own
    software; Lightswitch waits at most 2.5 s for the dark to reach the devices and logs what
    it left dark. Razer devices go back to Synapse once Lightswitch has ended. Lightswitch asks
    Windows to be told before the other programs, so that a running OpenRGB server or Synapse
    still passes the dark on; Windows closes it before asking the others, so a sign-out or
    shut-down that another program calls off leaves the lights dark until Lightswitch is
    started again. Quitting by hand, and the setting off, hand every device back as before.
  - **Scenes**: save the lighting (colours, effects, which devices are on) under a name, and
    bring it back with Scenes… on the Lighting page, from the tray menu or with a hotkey.
    **Scenes by time** brings a scene on at a time of day, also after the PC was asleep or off
    at that moment.
  - A zone's **…** button (or a right-click) identifies it (it flashes for ten seconds), sets
    its number of LEDs, or splits a header that chains several fans into a row per fan, each
    with its own switch and colour.
  - **Lighting setup** lists every device and zone, with its switch, LED count,
    how it is connected, and notes, and has Rescan, Restart OpenRGB, the log and the self-test.
  - Tooltips explain the controls in the flyout that have only an icon.
  - **One controller, one path**: a motherboard controller that both OpenRGB and Windows
    Dynamic Lighting reach is driven through OpenRGB only (driving it both ways left its
    addressable headers dark).
- **Help when something is in the way**: the Lighting page names a vendor lighting program that
  may be holding a device (iCUE, Armoury Crate, MSI Center, Synapse, G HUB and others) and says
  what to do. It says when Windows Dynamic Lighting is driving a device.
- **OpenRGB without its window**: Lightswitch connects to a running OpenRGB server, or starts an
  installed OpenRGB in the background. If hardware needs OpenRGB and it is missing, the
  Lighting page offers to install it with winget. When OpenRGB stops answering, a Restart
  OpenRGB button appears in the flyout, and the restart says how far it has got.
- **Lian Li Universal Screen**, on its own Screen tab in the flyout: a picture, a GIF or a live
  stats page on its LCD, its rotation and its backlight. The tab stays once the screen has been
  seen on the PC, switched off or not on USB; changes made while it is away apply when it is
  back. The stats page can show any of clock,
  CPU, graphics card, memory and network, in your order, in °C or °F, with a 12- or 24-hour
  clock and an optional accent colour; each tile is named after the PC's own part (processor,
  graphics card, memory, network adapter). Load and temperature are ring gauges; a
  temperature turns amber, then red, as the part gets hot; a graph of the last minute's load
  runs along the foot of each of these tiles; under a temperature stands the speed of the fans
  that cool the part, as a percentage of full speed with a small fan mark where the control
  value can be read, else in RPM, else the word "Temp" (on the CPU tile the fans and the pump,
  marked with a drop; on the graphics card tile the highest of the fan controls its driver
  lists; on the memory tile the case fans, marked with a fan in its frame, where
  the board's CPU fan and pump headers are known); and the row beneath the rings shows each value with its
  unit over its label beside it.
  The CPU's temperature, its fan's and its pump's speed and percentage come from the sensor
  helper on boards with an ITE sensor chip when Memory temperatures and CPU fan is on (the
  temperature and the pump only for the 138 board names in LibreHardwareMonitor's table of those
  chips, 128 of them Gigabyte up to Z790, B650, X870 and X870E; the pump for the 69 with a second
  CPU header), else from MSI Afterburner (the temperature) or
  LibreHardwareMonitor / Open Hardware Monitor; the clocks, average and fastest core, from
  Windows' own counters; the graphics card's fan percentages from its driver; the case fans
  from the sensor helper only. The network tile has the same layout: rings for download and
  upload, each marked with the totals line's arrow under its number, its number in two digits
  at most with its unit beside it as a small fraction (Kb, Mb or Gb over s), on a logarithmic
  scale whose full
  mark is the fastest speed this PC has reached, rounded up to the usual plan step, with the
  same rates in MB/s under them and one "MB/s" between them; the last minute's peaks; a bar of
  today's download and upload with their totals; and the last minute's traffic at the foot.
  **Reconnect** restarts the screen's USB connection when
  its picture has frozen, as unplugging its cable does (Windows asks for administrator rights).
  When the whole screen is off USB, the log says once what Windows shows where it was.
- **Hotkeys** for lighting on or off, HDR on or off, next and previous scene, and lighting
  brighter or dimmer. None is set at first; each needs Ctrl or Alt (F13 to F24 also work
  alone).
- **Export and import of the settings** as one text file. An import is checked whole before
  anything changes, then replaces the settings and restarts Lightswitch.
- **Alienware AW2725QF**: supported when Alienware Command Center is installed, or when you copy
  its key file into the settings folder. Lightswitch ships no key.
- **Never runs with administrator rights.** The tray program refuses them (started elevated,
  it starts itself again as you). The optional Memory temperatures and CPU fan come from a small
  separate helper, `lsw-sensors.exe`, that only reads the memory modules' sensors and the fan
  counters, fan control values and temperature inputs of the mainboard's ITE sensor chip (it
  never sets a fan's speed); it is installed only
  by the installer, switched on and off with one UAC prompt, and started by a scheduled task.
  Before anything gets administrator rights, its file and folders are checked to be
  changeable by administrators only, from their real permissions.
- **Read-only self-test** (Help and troubleshooting > Run the self-test, or
  `Lightswitch.exe --selftest <folder>`) that writes a report you can attach to a device
  report. Every line passes through one filter that removes personal
  details, serial numbers and device paths. The diagnostics log is written through the same
  filter.
- **Installer and portable zip.** The installer upgrades in place and gives its folder an
  explicit, administrators-only access list. Its uninstaller removes the helper's task, the
  program and its shortcuts; it leaves your settings and log in place and says where they are.
  The portable zip has no helper.
- **Careful with what it receives.** OpenRGB's server, Afterburner's shared memory, pictures,
  registry values and names that devices report are all treated as untrusted and bounded.
- Keyboard control in the flyout: Tab, the arrow keys, Page Up and Down, Home and End, Space and
  Enter. Esc closes it.

