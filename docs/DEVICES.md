# Devices: what Lightswitch reaches, and how

This page explains which hardware Lightswitch can control, how each route works, which
programs get in the way, and how to read a self-test report. The short version is in the
[README](../README.md#what-it-works-with).

All versions so far are betas. Only the devices listed in the README under "Tested during
development" have been used with it. Smart lights, several Lian Li receivers or Universal Screens on
one PC, and the devices marked Untested were tried against simulated ones only. Everything else on
this page is expected to work because it goes through the same code, but has not been tried.

## Coverage by brand

Most devices are reached through [OpenRGB](https://openrgb.org), a separate project.
Lightswitch is not affiliated with or endorsed by OpenRGB. The counts below are the number of
entries in OpenRGB's own published device list
([supported_devices_1.0rc3.csv](https://openrgb.org/data/supported_devices_1.0rc3.csv),
2,525 entries under 98 brand names), counted on 2026-11-26. One entry is one model or one
controller variant, so the numbers show how deep the coverage is, not how many products you can
buy. OpenRGB's list changes with each release; check your own device in
[OpenRGB's supported device list](https://openrgb.org/devices.html).

| Ecosystem | Entries in OpenRGB's list | How Lightswitch reaches it |
|---|---|---|
| MSI (boards, cards, Mystic Light) | 472 | OpenRGB |
| ASUS (boards, cards, ROG, Aura) | 344 | OpenRGB; newer peripherals also through Windows Dynamic Lighting |
| QMK keyboards (Keychron and others) | 244 | OpenRGB |
| Gigabyte / Aorus (RGB Fusion) | 209 | OpenRGB |
| Razer | 188 | Lightswitch's own driver, Razer Synapse's Chroma SDK, or OpenRGB |
| Corsair (including the iCUE Link hub) | 101 | OpenRGB |
| EVGA | 92 | OpenRGB |
| SteelSeries | 71 | OpenRGB |
| Logitech | 69 | OpenRGB; newer devices through Windows Dynamic Lighting |
| Cooler Master | 58 | OpenRGB |
| Thermaltake | 52 | OpenRGB |
| HyperX | 34 | OpenRGB |
| NZXT | 34 | OpenRGB |
| Lian Li (hubs, Strimer L-Connect) | 28 | OpenRGB; the Strimer Wireless and the Universal Screen through Lightswitch's own driver only |
| Graphics cards from Palit, Sapphire, Zotac, PNY, Gainward, Colorful | 19 to 39 each | OpenRGB |
| Alienware and Dell | 6 | Monitors through Lightswitch's own driver (AW3225QF, AW3423DWF; AW2725QF with a key file, see below); OpenRGB also has the AW3423DWF and AW3225QF |
| WLED | not counted | Lightswitch's own driver, over the home network: per LED; a matrix per column |
| Philips Hue | not counted | Lightswitch's own driver, over the home network through the Hue Bridge: one color a lamp, gradient lights by points |
| Nanoleaf (panels with extControl v2: Light Panels with current firmware, Canvas, Shapes, Elements, Lines) | not counted | Lightswitch's own driver, over the home network: per panel, left to right |
| Govee with LAN Control | not counted | Lightswitch's own driver, over the home network: one color for the whole light |
| Memory (most DDR4 and DDR5 RGB kits) | 172 generic controller entries | OpenRGB, through its memory-bus driver |
| ASRock | 5 | OpenRGB; thin coverage |

By kind of device, OpenRGB's list has 667 graphics card entries, 525 keyboards,
363 motherboards, 199 mice, 109 LED strips and controllers and 98 coolers.

### Known gaps

- **No direct control.** 218 of the 2,525 entries cannot be set LED by LED. Those devices can
  only run their own built-in effects. Lightswitch lists them with "Built-in modes only" and
  lets you pick one of their modes, with the color, brightness and speed where the mode has
  them.
- **ASRock** boards are thinly covered.
- **Smart lights** other than WLED, Philips Hue, Nanoleaf and Govee are not supported. OpenRGB can
  reach some network lights with manual setup; this has not been tried.
- **New devices** appear only after OpenRGB adds them.
- **Memory and motherboard lighting** needs OpenRGB's low-level driver, which needs
  administrator rights on OpenRGB's side. See OpenRGB's own documentation for how to set that
  up. Lightswitch connects to an OpenRGB server that is already running, however it was
  started.
- **Vendor programs** running at the same time fight for the device. See
  [Programs that get in the way](#programs-that-get-in-the-way).

## How each route works

### Displays

HDR is switched through Windows' own display settings, for every display that supports it. It
is the same switch as "Use HDR" in Settings > System > Display.

Brightness has a slider per display:

- Built-in screens (laptops) use the same control as the Windows brightness slider. A display with
  few brightness steps moves by one of its own steps at each notch of the wheel.
- External monitors use DDC/CI, the standard way to set a monitor's own backlight over the
  video cable. DDC/CI must be turned on in the monitor's own menu. Where Windows' DDC/CI route
  fails on an NVIDIA card, Lightswitch tries NVIDIA's own I2C route instead.
- A display shows only the slider that changes its brightness in its present HDR state.
  "SDR content" sets Windows' brightness for SDR content (80 to 480 nits) and is shown while
  HDR is on. "Monitor backlight" is the monitor's own setting and is shown while HDR is off.
  Most monitors ignore it in HDR mode, so with HDR on it is left out, unless "Monitor
  backlight while HDR is on" is ticked in Settings; then it is shown under SDR content, until
  the monitor is seen to ignore it. Windows tells other programs nothing when the SDR content
  brightness changes, and a Chromium-based program reads it again only when it is clicked or
  hears of a change to the screen's work area on the hidden window it watches displays with.
  So Lightswitch sends that work area message, with nothing about the work area changed, to
  those hidden windows only: up to four times a second while the SDR content slider moves, to
  the programs with a Chromium window on screen, and to all of them once it has rested for a
  fifth of a second. A Chromium-based window on screen therefore follows the slider while it
  moves, and every one is current a moment after it rests; a program that shows Chromium
  content inside its own window (WebView2) follows once it rests. No other program gets the
  message (sent to every program, it cost Explorer alone a noticeable moment of work each
  time and slowed the slider down). A display with no
  slider that works says why ("Not adjustable: turn on DDC/CI in the monitor's menu", "Not
  adjustable while displays are duplicated", as Lightswitch can't tell which of the two it would
  set, or "Not adjustable: a virtual display" for a streaming program's display).
- With HDR off the backlight is the slider that works, and 100 is all the monitor gives in
  its SDR mode. That is often less bright than SDR content at 100 with HDR on (480 nits), so
  the same picture can look darker with HDR off.

### Windows Dynamic Lighting

Windows 11 can drive lighting devices that follow Microsoft's standard (HID LampArray),
whatever the brand. Lightswitch lists every such device. To list it, it only reads the device's
description. It asks for the lamp positions, and sends colors, only after you switch the
device on. The lamp positions include which key each lamp belongs to, if a keyboard says so; **Key
colors** uses that.

If Dynamic Lighting is switched on in Windows (Settings > Personalization > Dynamic Lighting),
Windows drives these devices in the background. Lightswitch then leaves them to Windows, says so
on the Lighting page and offers a button to open those settings. Turn Dynamic Lighting off there
if you want Lightswitch to drive them. On a PC where the setting was never touched, Lightswitch
can drive the devices and notes that colors may flicker if Windows takes over.

A Dynamic Lighting device of the "chassis" kind is often the same motherboard lighting that
OpenRGB also lists: one controller chip, reached through two of its USB interfaces. Driving it
both ways leaves the board's addressable headers dark, so Lightswitch uses one path only. When
a Dynamic Lighting device has the same USB vendor and product id as a controller OpenRGB lists,
Lightswitch leaves it to OpenRGB and does not list it a second time (the log says so). If it was
being driven when OpenRGB's copy appeared, it is handed back and OpenRGB's colors are sent
again. Where OpenRGB reaches the board another way (over SMBus), both are listed with a note;
switch on only one of the two.

### OpenRGB

Lightswitch talks to OpenRGB's server on this PC (127.0.0.1, port 6742) using OpenRGB's network
protocol. It understands the protocol up to version 6 (OpenRGB 1.0 and 1.1). The parts it uses
were checked against OpenRGB 0.9 to 1.1.

- If an OpenRGB server is already running (for example as a Windows service), Lightswitch
  connects to it.
- If OpenRGB is installed under Program Files and not running, Lightswitch starts it with
  `--server` (no window, no tray icon) as the signed-in user once you switch lighting on, and
  stops that copy when it quits. It does so once a run: if that copy ends, the Lighting page
  offers **Start OpenRGB**. OpenRGB installed anywhere else is never started.
  That copy gets `--server-host 127.0.0.1` too, so it listens on this PC only. An OpenRGB too
  old for that option ends at once. A copy that ends within 1.5 seconds is not started again
  until its OpenRGB.exe changes (updated, or another copy found), as without the option its
  server would listen on all networks; then **Start OpenRGB** on the Lighting page starts it.
  The log and the Lighting page say so: update OpenRGB, or start its server yourself, and
  Lightswitch connects to it.
- If hardware is found that only OpenRGB can reach and OpenRGB is not installed, the Lighting
  page offers **Install OpenRGB**. It asks first, then runs `winget install OpenRGB.OpenRGB`;
  without winget it opens openrgb.org.

  <img src="images/lighting-nothing-found-dark.png" width="300" alt="The Lighting page with no devices found and an Install OpenRGB button">

- If OpenRGB stops answering, a **Restart OpenRGB** button appears at the foot of the Lighting
  page (it stays while the restart runs). Lighting setup always has the button; it
  reads **Start OpenRGB** when there is no OpenRGB service and no copy that Lightswitch
  started. A restart says how far it has got: closing OpenRGB, closed and starting again,
  starting, back and looking for its devices, "Initializing" with the number found so far,
  then "Restart complete" once OpenRGB has as many devices as before the restart and that
  number has stood still for three seconds (twenty when there are fewer; shown for ten),
  or that OpenRGB did not come back after two minutes. Restarting the OpenRGB
  service asks for administrator rights each time.

Each OpenRGB device is placed in a group by the type OpenRGB reports: motherboard, memory,
graphics card, cooler, LED strip, keyboard, mouse, mouse mat, headset, case, monitor. Addressable
headers on a motherboard go under "Fans and strips". Anything else goes under "Other". Nothing is
dropped. LED counts and layouts are taken from OpenRGB, and so are the matrix and the LED names, to
show a keyboard's keys in **Key colors**. Nothing is written for that.

**Splitting a header.** A header that chains several fans or strips is one zone to its
controller. Choose **Split into parts…** from its **…** button on the Lighting page, or select
it in Lighting setup and choose **Split…**, to divide its LEDs into parts in
chain order, starting at the header: type the LEDs per fan and choose **Split evenly**, or
add parts one by one (**Add part**) with a name, an LED count and a group, then choose
**Apply**. Each part becomes a row of its own
with its own switch and color, under the group chosen for it; LEDs left over after the last
part form a part named Rest. **Identify** lights every part in a different color, so the order
along the chain shows. **Don't split** makes it one row again. A part that is switched off is dark
while the rest of the header stays lit.

A zone or part that is switched off while other zones of the same controller stay on is sent
black once. A controller that is switched off altogether gets back the mode it had; when that
mode is the direct one, which shows whatever was sent last, the zones Lightswitch lit are
darkened first. On quit, the last colors stay. A controller without direct control is set to
its own mode at brightness 0 where that mode has a brightness; where it has none, its colors are
set to black, which darkens a mode that shows its color; an effect with colors of its own stays lit.

A device with a mode called "Direct" or "Custom" is driven LED by LED with Lightswitch's own
effects. Other devices get their built-in modes. When you switch a device off, or quit,
Lightswitch puts back the mode the device had before Lightswitch first touched it. Lightswitch
never asks OpenRGB to save a mode to the device.

### Lightswitch's own drivers

A few devices are driven directly, where OpenRGB has no support or where a direct driver works
better.

- **Razer** keyboards, mice, mouse mats and docks that answer Razer's USB control protocol, plus a
  few known devices that do not answer it (they are in a built-in list). A device that does not
  answer and is not in that list is left alone. With Synapse 3, which creates a device lock and
  takes it around every command it sends, Lightswitch holds that lock while it drives the devices,
  so Synapse does not send at the same time. Synapse 4 has no such lock, so a device can briefly
  show Synapse's own effect (after a profile switch, say, or when it wakes up) until Lightswitch's
  next frame, within a second. A wireless mouse is reached through its dock or receiver, so
  switching on one of them lets Lightswitch ask the other for its firmware and serial number;
  lighting commands, including the first look at how many LEDs a device has, go only to the device
  you switched on. While the mouse is plugged in by its cable, it is sent its colors over the cable
  only, not through the dock; a mouse of the same model that moves through the dock meanwhile is
  another one and is driven through the dock as before. A wireless mouse that has gone to sleep is
  tried again every half hour, as soon as it moves after a pause, and every two minutes while it
  keeps moving; the log says when it stops answering and when it is back. The Mouse Dock Pro
  sometimes never finishes Lightswitch's (or any program's) read of its answer, and Windows would
  wait five seconds for it, holding up every other command to the dock meanwhile, Synapse's too.
  Lightswitch cancels such a read after a quarter of a second, reads the dock's answers less often,
  and does not read its brightness (it always reads 0). It can't cancel Synapse's own reads: while the
  dock's mouse is on its cable or away, Synapse keeps asking for it, and the dock then takes a new
  color a few seconds late. Brightness is set without saving it to the
  device, and a device that can report its own brightness has that back when Lightswitch quits or
  Razer is switched to Synapse's Chroma SDK. A wireless mouse asleep at that moment gets it at the
  end of the next run; a quit waits at most 1.5 seconds for the dock. Synapse switches some devices
  off after a while without input ("Switch off lighting", in Synapse). A device Lightswitch drives
  is set to its level again at once, and the Mouse Dock Pro, which doesn't say its brightness, within
  about half a minute. Only a dim keyboard, a press or two from 0, may stay dark until somebody is
  back, as its own keys could have done that. To have the lights go out while you are away, use
  **Lighting off when the monitors are off**. When a device is switched off,
  Lightswitch stops sending and Synapse takes over again. The exception: Lightswitch keeps a Chroma
  SDK session open in Synapse so that Synapse stands back, and while a dock, a stand, another
  accessory, a Razer LampArray device or a Razer device Lightswitch has not yet identified is
  driven, or when Synapse takes that session's effect for none of the kinds of device driven, the
  session covers every kind of Razer device, so a device switched off can stay dark. As an
  alternative, with Synapse 3, Lighting setup can switch Razer to Synapse's Chroma SDK, where Synapse
  decides which devices show the colors. Synapse 4 takes such colors and shows none of them, so the
  option is not there with it. Lightswitch never closes Synapse: it also keeps the buttons' assignments,
  DPI and macros, and the Chroma SDK route needs its services.
- **Lian Li SL V3 wireless receiver** and the Strimer Wireless cables and other wireless devices
  paired to it (up to four receivers per PC, tried with simulated ones only; each drives only what
  is paired to it). A receiver that hears only a neighbor's cables, and none of its own, takes them
  for its own. The **Lian Li Universal Screen** 8.8 inch (up to two, the second tried with a
  simulated one only): its LED ring and its LCD, over USB. L-Connect's window must not be open. Its
  two background services (L-Connect Service and L-Connect Service Watcher) run with the window
  closed too; in a test the receiver opened with them running. When Lightswitch names them, **Close
  them** stops them until Windows restarts. The LCD can drop off USB while the ring stays: it then
  goes on showing its last picture. Lightswitch says so on the Screen tab ("Not on USB: try
  Reconnect"). **Reconnect**, on the Screen tab (and **Reconnect the screen** in Lighting setup),
  restarts the USB hub inside the screen: its LCD and ring go off the bus and come back, as when the
  cable is unplugged and plugged in again. Windows asks for administrator rights for it. Whether the
  screen also loses power for a moment depends on its hub; if Reconnect does not bring the picture
  back, unplug the screen's USB cable, or the PC's power, and plug it in again. The screen's own hub
  can also fail to come up after a restart: Windows then lists an "Unknown USB Device (Device
  Descriptor Request Failed)" where it was, neither the LCD nor the ring is on USB, and the screen
  is not listed. Reconnect cannot reach it then. With the screen switched on, the log says once what
  Windows shows where the screen was ("the Universal Screen is switched on but not on USB: ...").
  With two screens, Reconnect restarts the hub of the one with a part missing.
- **Untested: Lian Li wireless fans, coolers and case lighting** paired to an SL V3 receiver (UNI
  FAN SL V3, TL, TL V3, SL-INF, SL-INF V3, SL V4, CL, CL V2 and P28 V2 Wireless; HydroShift II LCD-C
  and LCD-S Wireless; Lancool 217 and V150), and the **Vision 9.2** screen (`1CBE:A092`). They were
  made from public documentation. The Vision 9.2 shows the stats page; of the others only the colors
  are set, and no fan or pump speed is ever sent. Fans of an unknown
  type, or of different types on one chain, are not listed. Fans set in L-Connect to follow the
  mainboard's lighting are sent nothing. They stay off until you switch them on.
- **Alienware monitors**, by known product only: the AW3225QF and the AW3423DWF. The AW2725QF
  needs a key that Alienware Command Center ships. Lightswitch does not include it. It reads
  `AW2725QF_ODMKey.bin` from an installed Alienware Command Center, or from
  `%APPDATA%\Lightswitch\keys\AW2725QF.bin` if you copy the file there, then Rescan. Without the
  key the monitor is listed without a switch.
  A monitor switched off at its own button leaves USB, usually within seconds, sometimes only
  minutes later (an AW3225QF once stayed about five minutes); until it has left, its lighting
  interface is still listed. Once it has left, Lightswitch cannot change its lights until it is
  back, lights out included. What they show while it is off is set in the monitor's own menu
  (AlienFX Lighting). On the AW3225QF, Dell's firmware M2B105 or later fixes a power-button LED
  that comes back on after a lighting change from the PC. The log says when a monitor leaves USB
  and when it is back.

### Smart lights on the home network

WLED, Philips Hue, Nanoleaf and Govee lights. All four were tried on simulated lights only. How to
add one is in the [guide](GUIDE.md#smart-lights).

- WLED, Hue and Nanoleaf are found with mDNS through Windows' own DNS service (`_wled._tcp`,
  `_hue._tcp`, `_nanoleafapi._tcp`), Govee with its multicast question to 239.255.255.250, port
  4001. Neither leaves the home network. Only private and link-local IPv4 addresses are accepted
  (10.x, 172.16 to 172.31, 192.168.x and 169.254.x), wherever an address comes from.
- **WLED:** state by HTTP (port 80), colors by UDP "DNRGB" (port 21324, or the one set in WLED) with
  a time limit of 5 seconds: when Lightswitch stops, even by a crash, WLED goes back to its own
  effect by itself. The brightness limit set in WLED may still apply on top.
- **Philips Hue:** its local interface (CLIP v2) by HTTPS (port 443), about ten commands a second for
  the whole bridge, each with a fade. The fast entertainment stream is not used. The bridge's
  certificate is self-signed, so its public key is remembered when pairing. If another key answers
  later, nothing is sent to it.
- **Nanoleaf:** HTTP (port 16021), and extControl v2 by UDP (port 60222).
- **Govee:** UDP 4003, with answers on UDP 4002. That port is open only while an answer is awaited.
  At most four changes a second, one color for the whole light. Govee's local control neither tells
  nor takes scenes, so one that was running can't be started again.
- How each light was is stored before it is changed. It is given back when you switch it or Lighting
  off, when the PC sleeps or shuts down and when Lightswitch quits. A light that doesn't answer is
  tried again less and less often, at most five minutes apart; **Rescan** tries at once.

**Off means dark.** (Smart lights are given back instead, unless **Dark with the PC** is ticked for
them.)

- The master Lighting switch turns everything that is switched on dark, and keeps it dark
  (also after a restart) until you switch it on again. Nothing is handed back: Lightswitch goes
  on driving those devices, with black.
- A device, zone or group that you switch off by itself goes dark too. A Lian Li Strimer, the
  Universal Screen's ring and its LCD get a black frame (the LCD: its backlight off) and are
  then let go, as is an OpenRGB device. A Razer device, a Windows Dynamic Lighting device and an
  Alienware monitor would be lit again by their own software the moment they were let go, so
  Lightswitch holds them dark for as long as it runs; after a restart a device that is
  switched off is not touched.
- When the session is locked, the displays switch off or the PC goes to sleep, everything that
  is switched on goes dark, as with the master switch, and comes back when you unlock, the
  displays come on or the PC wakes. The master switch and the stored settings are not
  changed. "Lighting off when locked or asleep" and "Lighting off when the monitors are off" in
  the settings menu switch this off, each for its part.
- The same happens when no display is on any more, seen on two looks at least 3 seconds apart
  (so about 3 seconds after Windows notices the change, up to about 8 seconds for a monitor
  Windows keeps listing that only stops answering). A
  display counts as off when it is virtual (the display a game streaming or remote desktop
  program adds, also where it reports HDMI; a tablet used as a screen through such a program
  counts too), when Windows still lists it with no monitor behind it (a monitor switched off
  with its own button often looks like that), or when a monitor that has answered DDC/CI before
  (in this run or an earlier one: Lightswitch remembers which do) has stopped answering. When
  Lightswitch starts, or the PC is unlocked or wakes, while Windows' list of displays holds only
  virtual displays or displays with no monitor behind them, the lights stay dark from the
  outset, without waiting for the looks. The lights come back as soon as a monitor answers again
  or a new display appears. A monitor never seen answering DDC/CI cannot be told apart from one
  that is on, so while one of those is connected the lights stay on. A monitor that answered
  DDC/CI before and stops answering while you use the keyboard or mouse (DDC/CI switched off in its
  menu, or a KVM switch, dock or adapter that does not pass it on) counts as on: after a few touches
  over several seconds it is no longer taken to be switched off, and the lights stay on or come back.
  It is counted again once it answers DDC/CI.
- Signing out or shutting down: the lights go dark when Windows tells Lightswitch to close,
  before the other programs, and are left dark instead of being handed back to their own
  software. They stay so for as long as each device and its software keep them (OpenRGB's
  devices, the Lian Li devices and the Universal Screen's LCD, a LampArray device, an Alienware
  monitor). Razer devices go back to Synapse once Lightswitch has ended. If another program then
  calls the sign-out or shut-down off, the lights stay dark until Lightswitch is started again.
  At the next start Lightswitch takes the devices over as usual.
- A switch, or brightness 0, makes something dark; there is no "off" effect.
- A device that was never switched on is never written to.
- Quitting Lightswitch from its menu hands every device back to its own software. Devices
  without any (Lian Li, an OpenRGB device in its direct mode) then keep showing what they
  showed last. Signing out or shutting down with "Lighting off when locked or asleep" on is the
  exception, as described above.

If a device is reachable both through OpenRGB and through Lightswitch's own driver, both are
listed, with a note. Switch on only one of the two.

## Programs that get in the way

Only one program can drive a lighting device at a time. When Lightswitch sees one of these
programs running, and it has found a device that program may hold, it names the program on the
Lighting page and in Lighting setup, says whether a window of it is open or only its background
services run (Windows services, which have no window to quit), and says what to do.

For a program that keeps the devices to itself with no setting to let go of them, the notice
and Lighting setup have a **Close them** button (on the Lighting page, each notice's button
closes that notice's program only). It first shows exactly what it will close, found again at
that moment, what else stops while it is closed, and whether it needs administrator rights.
Only the program's own files count: a process whose file is in the program's install folder, in
your session, and a service that Windows starts from that folder. Then:

- The program's windows in your session are asked to close and are ended if they have not
  within 5 seconds, as Task Manager's End task does. What isn't saved in them by then is lost.
  When Lightswitch quits meanwhile, a window asked to close is left as it is.
- Its Windows services, and a window of it that runs with administrator rights, are stopped by
  Windows' own `sc.exe` and `taskkill.exe` in `cmd.exe`, with one UAC prompt for all of them (on
  an account that is not an administrator, it asks for an administrator's password). A service
  that starts the others again when they stop (a watcher) is stopped first. A service's process
  still running 3 seconds after the last stop is ended. Each process is named by its id, and only
  while that id is still the program's file; the command line holds only names built into
  Lightswitch and those ids (see
  [How Lightswitch uses administrator rights](HOW-IT-USES-RIGHTS.md#what-it-starts)).
- Nothing is uninstalled, disabled or reconfigured: the services start again when Windows
  restarts, and a program when it is started again. To keep a service from starting, set its
  Startup type to Manual in Windows' Services.
- Afterwards Lightswitch looks for every device again, and the status says what was closed,
  whether the UAC prompt was refused, and whether something did not stop or started again by
  itself within 10 seconds. It does not try again.

| Program | May hold | **Close them** | What to do otherwise |
|---|---|---|---|
| Corsair iCUE | Corsair devices, memory and coolers | No: it also runs fan curves, pump settings and macros | Quit iCUE from its tray icon, or turn off its control of those devices, then Rescan |
| ASUS Armoury Crate | ASUS motherboard, graphics card and memory lighting, ROG devices | No: it also keeps fan profiles and performance modes | Turn off its lighting (Aura Sync), or quit Armoury Crate and its LightingService, then Rescan |
| MSI Center / Mystic Light | MSI motherboard, graphics card and memory lighting | No: it also keeps fan and performance settings | Remove or turn off Mystic Light in MSI Center, or quit it, then Rescan |
| GIGABYTE Control Center / RGB Fusion | Gigabyte and Aorus motherboard, graphics card and memory lighting | No: it also keeps fan settings | Turn off RGB Fusion, or quit Control Center, then Rescan |
| ASRock Polychrome RGB | ASRock motherboard lighting | No: it is found only by a part of its file name | Quit it, then Rescan |
| Razer Synapse | Razer keyboards, mice, mats and headsets | No: it also keeps button assignments, DPI and macros, and the Chroma SDK route needs its services | Lightswitch's own Razer driver works beside it, so it is named only in Chroma SDK mode, when the devices' lock has been held for 10 s or more: quit Synapse and start it again, or tick **Drive Razer devices directly** in Lighting setup |
| Logitech G HUB | Logitech keyboards, mice and headsets | No: it also keeps profiles, DPI and macros | Quit G HUB, or turn its lighting off for those devices, then Rescan |
| SteelSeries GG | SteelSeries keyboards, mice and headsets | No: it also keeps profiles and macros | Quit SteelSeries GG (or its Engine/Prism lighting), then Rescan |
| NZXT CAM | NZXT coolers, fans, hubs and cases | No: it also runs fan and pump curves | Quit NZXT CAM, then Rescan |
| Lian Li L-Connect | Lian Li fans, Strimers and the Universal Screen | Yes, as it keeps the wireless receiver and the screen to itself: its windows (`L-Connect 3.exe` and its editors) and its two services, L-Connect Service Watcher first, then L-Connect Service. L-Connect's fan and pump curves stop with it: until it runs again, the fans don't follow them | **Close them** |
| Alienware Command Center | Alienware monitor and PC lighting | No: it also keeps thermal and power profiles, and its key file is what the AW2725QF needs | Turn its lighting (AlienFX) off for those devices, or quit it, then Rescan |
| SignalRGB | Any device it supports | Yes: `SignalRgb.exe`, `SignalRgbLauncher.exe` and, while one of them runs, its background service (`SignalRgbService.exe`) | **Close them** |

**Close them** was tried with stand-ins, not with the real L-Connect or SignalRGB.

When only a program's background services run, the advice for one that is not closed is to
open the program and turn its control of those devices off, then Rescan.

Lightswitch finds these by the whole file names of their programs and the names of their
Windows services, compared without regard to case (ASRock Polychrome only by a part of its file
name); a program file counts as a window only in your own Windows session. A program that runs
under another name is not detected, and the Lighting page cannot warn about it.

## Reading a self-test report

Run the self-test from the menu (Help and troubleshooting > Run the self-test) or from a Command
Prompt, as described in the [guide](GUIDE.md#sending-a-self-test-report). The report is a
plain text file, `selftest.txt`. The self-test only reads. It sends nothing to any
device, and it does not change brightness or settings. (`--selftest-full` adds a brightness
write test; it is not needed for a device report.)

The report has these parts, top to bottom:

1. **Windows and theme:** the Windows build, dark or light mode, HDR status.
2. **Displays:** each display, whether it supports HDR, and its SDR brightness level.
3. **DDC/CI and brightness:** what each monitor answered over DDC/CI, and which brightness
   method was chosen for it.
4. **Lighting drivers:** whether Razer's device lock was busy, and the monitors as NVIDIA's
   driver sees them.
5. **Lighting**, written twice: right away, and again 15 seconds later, when OpenRGB has had
   time to answer. This is the part that matters for a device report. It looks like this:

   ```
   Lighting (read only: nothing was sent to any device):
     Master switch: off
     OpenRGB: 4 devices (installed=1 service=1 connected=1)
     Razer: driven by Lightswitch's own driver
     Lian Li: Released
     Windows Dynamic Lighting: off
     Vendor lighting programs running:
       - Razer Synapse (found as RazerAppEngine.exe; a window; advice only): may hold Razer keyboards, mice, mats and headsets
     Devices found: 14
     - ENE DRAM
         backend: OpenRGB | type: DRAM | group: Memory | id: ffd54f87
         LEDs: 8 | direct control: yes | switch: off
         vendor program that may hold it: none running
         zone 'DRAM': group Memory, 8 LEDs, linear, switch off
   ```

   - `OpenRGB:` how many devices OpenRGB reported, and whether OpenRGB is installed, running as
     a service, and connected. If your device should come through OpenRGB and this line says
     0 devices or `connected=0`, look at OpenRGB first.
   - `Vendor lighting programs running:` programs that may hold your device.
   - For each device: the route (`backend`), the type the device or OpenRGB reported, the group
     it was placed in, a short code instead of its serial number or USB path (`id`), its LED
     count, whether it can be set LED by LED (`direct control`; if not, its built-in modes are
     listed), its switch, and any `state` or `note` line explaining a problem.
   - For each zone: its group, LED count, layout and switch.
6. **Sensor helper (Memory temperatures and CPU fan):** whether `lsw-sensors.exe` is there
   (installed version only), whether Memory temperatures and CPU fan are on, what its last
   memory reading said, and its mainboard reading: the sensor chip id and port, each fan header's
   speed and control value (percent), which one is the CPU fan and which the pump header, each
   temperature input and which is the CPU's, or why there is none. It also says whether fan
   control is locked, and if not, what it does and its last events. The mainboard is read on
   boards with an ITE Super I/O chip (IT8613E, IT8620E, IT8625E, IT8628E, IT8631E, IT8638E,
   IT8686E, IT8688E, IT8689E, IT8696E, IT8721F, IT8728F, IT8771E, IT8772E) or a Nuvoton one
   (NCT6776, NCT6779, NCT6791 to NCT6793, NCT6795 to NCT6799, NCT6683, NCT6686, NCT6687; tried
   with simulated chips only), with PawnIO and OpenRGB's `LpcIO.bin` installed (the IT8771E
   without control values). On ITE boards the CPU input is known
   for the 138 board names in LibreHardwareMonitor's table of those chips (128 Gigabyte boards
   up to Z790, B650, X870 and X870E, and a few ASUS, Biostar, ECS and Shuttle ones) and the pump
   header for the 69 of them that have one; other ITE boards get the fan speeds and percentages
   but no CPU temperature or pump from the helper. On other boards the CPU fan needs
   LibreHardwareMonitor or Open Hardware Monitor running, and the CPU temperature one of those or
   MSI Afterburner.
7. **The end of Lightswitch's log.**

Every line of the report, the log's lines included, goes through one filter before it is written. It
replaces: user names, the account name, the PC name and the domain (of any length, wherever they
stand as a word); home network addresses and `.local` names; paths in your user folders, in their
long and short (`JOHNSM~1`) forms, and any other `\Users\<name>`; account SIDs (`S-1-5-...`);
network (MAC) addresses; serial numbers; USB instance ids (`USB\VID_1532&PID_0083\<id>`: only the
vendor and product id stay) and USB port locations; HID and other device paths (only
`VID_xxxx&PID_xxxx` stays); and display device paths (only the monitor's model code stays, such as
`<display DELA1CE>`). The `id` of each device is a short code made from its serial number, which
can't be turned back into it. Smart lights are listed by kind, never by name. Display names and
monitor models stay in, because they are needed. Read the file before you share it.

The preview pictures (`selftest-*.png`) are drawn off screen: they show Lightswitch's flyout
and nothing else that was on your screen.

If a device is missing from the report altogether, say so in the issue, with its exact model
name and how it is connected (USB, wireless receiver, motherboard header).
