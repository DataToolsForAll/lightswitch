# Changelog

## 0.12.1 (beta) - date to be set

Lightswitch has moved: it is now by **Overbuilt Works**, at
[github.com/OverbuiltWorks/lightswitch](https://github.com/OverbuiltWorks/lightswitch) and
[overbuiltworks.com](https://overbuiltworks.com). It is the same program, and your settings stay as
they are. The old addresses lead to the new ones.

### New

- **Signed files.** The programs, the USB library, the installer and the uninstaller are code signed. Windows names the
  person behind Overbuilt Works as the publisher. SmartScreen may still warn for a while. From this
  version on, **Update now** installs only files with the same signer.
- **About Lightswitch**, under **Help and troubleshooting**: the version, the licence and who makes it.

### Changed

- Export and import of settings ask in Lightswitch's own windows, which follow Windows' dark theme.
  The button that replaces your settings says so.

### Fixed

- Once you have said under **Not available on this PC** that you no longer have your Lian Li Universal
  Screen, the sensor helper stops resetting its USB port.
- **Monitors that stayed off** (the experimental switch): when Windows refused to turn them on, on the
  lock screen, as somebody else signed in or as the PC fell asleep, Lightswitch forgot that they were
  off. It now goes on trying, at once when you unlock, wake the PC or come back to your session. It turns
  them on before the PC sleeps, and at its next start if it was ended by force.
- Renaming a scene so that only the case of an accented or non-Latin letter changed deleted it, and
  saving one under such a name replaced the other without asking.
- An import of settings that is interrupted, by a power cut for example, is taken back at the next start.
  A second import no longer replaces the backup of the first.
- A settings file that names a sound device twice could make the Audio page crash.
- Many devices of one kind on the home network no longer hide smart lights of another kind.

### Safer

- The portable copy's update holds its files from their check until the new version runs, in a folder
  only you can open.
- The USB library's own needs are loaded from Windows' folder only, never from beside Lightswitch.
- The sensor helper's scheduled task is always made anew, whatever was there under its name.

## 0.12.0 (beta) - 2026-12-24

Your settings stay as they are. Lightswitch still connects to nothing outside your PC by itself.
Two new parts can, once you use them: smart lights (your home network) and updating (GitHub).

### New

- **Smart lights.** WLED, Philips Hue, Nanoleaf and Govee lights on your home network, with the same
  colors and effects as the rest. Press **Find smart lights…** at the foot of the Lighting page. No
  account and no cloud service is used, and nothing goes on the network before you press it. Tried
  with simulated lights only so far: please report how yours do.
- **Beat and Spectrum**, two effects that follow whatever plays on the PC. **Beat** pulses with the
  bass, **Spectrum** shows low to high notes along each zone. They listen to the sound output, never
  to a microphone, and no light flashes more than three times a second. Tried with a test beat
  so far, not with much music.
- **Key colors.** Single keys of a keyboard, or single LEDs of a strip or fan, can have a color of
  their own on top of any effect: the **Keys** or **LEDs** button beside its name on the Lighting
  page. Drag a box around several, or clear them all at once. Scenes remember them. The Razer Pro Type Ergo, with fewer lights than keys, shows which keys
  share one, and some Razer mats, mice and docks show their lights where they are.
- **Drag sound devices into your order.** On the Audio page, drag a device up or down. The first
  usable one takes over when the one in use leaves. A headset's output and microphone move together.
- **Ready-made scenes.** Nine of them in the Scenes menu, from Warm white to Rainbow. They change
  colors only and never switch a device on or off. **Undo** brings back the lighting from before
  a scene, ready-made or your own.
- **A hotkey for a scene.** Up to eight scenes, your own or ready-made, can each have a keyboard
  shortcut, in the settings menu under **Hotkeys…**.
- **Update from inside Lightswitch.** **Look for a new version**, under **Help and
  troubleshooting**, shows what is new. **Update now** downloads it from GitHub, checks it and
  installs it. If that fails, you keep the version you have.
- **Tell me about new versions**, in the settings menu and off at first, asks GitHub once a week and
  shows one notice when there is a newer version. It downloads nothing.
- **Screen readers.** Narrator, NVDA and others can read and use every control of the flyout.
  Before, they found an empty window.
- **Two people signed in to one PC.** Only the Lightswitch of whoever uses the PC drives the lights,
  sound devices, HDR and scenes. Before, both wrote to the same devices. Tried in tests only.
- **`lsw` for the lights:** `lsw scene "Warm white"`, `lsw lights on`, `lsw brightness 40` and more,
  for scripts and Stream Deck buttons.
- **More temperatures and fan speeds.** The sensor helper reads mainboards with a Nuvoton chip (many
  from ASUS, ASRock and MSI), memory on Intel PCs, and DDR4 modules that have a sensor. Tried with
  simulated chips only.
- **More Lian Li devices.** Several wireless receivers and a second Universal Screen work together
  (tried with simulated ones only). Wireless fans and coolers (their colors only) and the Vision 9.2
  screen (its stats page) are listed as **Untested** and stay off until you switch them on.
- **Lightswitch runs with User Account Control switched off** and in Windows' built-in Administrator
  account. It starts itself without administrator rights there. Not tried on such a PC yet.

- **Experimental: monitors off while you use the PC from afar.** Off at first, in the settings menu
  under **Experimental**. While a remote desktop or streaming program shows the PC on a virtual
  display, a **Monitors** switch turns the PC's own monitors off and on. Tried with simulated
  monitors only.

### Improved

- **Shorter menus.** The settings menu has submenus for lighting, audio, export and help. What your
  PC never had is under **Not available on this PC**, which says what each item needs. What you
  don't have any more, such as a monitor you sold, can be taken away there too.
- **Only what your PC can use.** A PC that never had a light sees no colors and effects on the
  Lighting page, and one that never had a second display sees no **Link displays**. Both appear with
  the first one. **Lighting setup** names Razer, Lian Li and OpenRGB only on a PC that has them.
- **Clearer pages and questions.** With four tabs, the flyout shows their names instead of icons
  alone. A zone's LED count is on its **LEDs** button. Questions say what their buttons do, such as
  **Replace** or **Delete**, and follow the dark theme.
- **Clearer effect buttons**, each with a small picture of what it does in the colors you chose.
- **A group with a single light acts as one.** Its color, effect and brightness are the same whether
  you change them for the group or for the light. Collapsing a group closes its color editor.
- **Match all** at the top of the Lighting page gives every light the main color, effect and
  brightness, and **Undo** takes that back. A group, device or zone that differs shows an arrow
  that does the same for it alone. A collapsed group shows when a light in it has its own color.
- **Two options for lights out.** **Lighting off when locked or asleep** no longer covers the monitors.
  **Lighting off when the monitors are off** is an option of its own, so the lights can stay on while
  you use the PC from afar. After the update, both are as the one option was.
- **Devices with several zones can be collapsed** too. Those with more than four zones start collapsed.
- **The settings windows follow Windows' dark theme**, and change with it while they are open.
- **Link displays** names a display that can't be set, with the reason.
- **Speakers and headphones on one sound chip** go by their own names on the Audio page. Before, both
  were called "Realtek(R) Audio".
- **Redetect** is greyed while it looks. A middle click or the HDR hotkey says so when there is no HDR
  display.
- **Switch on all** on the Lighting page, while no device is switched on yet.
- **Scenes:** **Save a copy**, and **Also remember which devices are on** can be unticked, so that a
  scene changes colors only. Updating a scene asks first. The hotkeys for the next and previous scene
  go on from the scene that came on last, and say its name.
- **Many devices:** those of the same name are numbered, the list in Lighting setup stays where you
  scrolled it, and several lighting programs in the way are named in one line.
- **HDR for programs** switches HDR off again even if Lightswitch or the PC was restarted while the
  program ran.
- **The microphone mute hotkey** also mutes a microphone that connects while muted. Pressed again,
  it leaves one muted that you had muted yourself, unless it is the default one.
- **Close them** also stops SignalRGB's background service.
- **Less work in the background.** With nothing going on, Lightswitch wakes the processor far less
  often, and a still color no longer keeps a fast Windows timer running.
- **The Screen effect** works on laptops where Windows doesn't let the picture be copied the fast way
  (five times a second there; not tried on such a laptop yet), and says so when there is no picture to
  follow.
- **The installer** says which version you have and takes over from a portable copy. An update
  leaves out shortcuts you deleted.
- **Keyboard:** Ctrl+Tab goes to the next tab, and Shift+F10 opens the menu of a saved color or an
  audio device.
- **The guide of the first start** is shorter and opens the flyout. **Full guide** in the menu opens
  the whole one in your browser.
- The self-test report hides home network addresses and the names and ids of smart lights.

### Fixed

**Sound**

- **Starting Lightswitch no longer changes your default device.** It went back to the first one in
  the order at every start. Now the device you picked last stays.
- Changing one device order leaves the microphone and the device for calls alone.
- **Picking a microphone or output as the default makes it the one for calls too**, as in Windows'
  settings, unless you gave calls a device of their own. Before, programs for calls stayed on the old
  one.
- **A device ahead in your order gets its role back** also when it connected while Lightswitch wasn't
  running, or when Windows gave it the role a moment before Lightswitch did.
- "Microphone muted" is said only when every microphone is. The red light waits until the hotkey is
  set or a light is chosen, and leaves lights alone that are off.
- Devices, volumes and the hotkey work again by themselves after Windows' audio service restarts,
  and a device that comes back gets its volume even if it refuses at first.
- **Nova Lite:** the sound no longer moves to a headset that is off, and scenes that wait for the
  headset run when it is switched on.

**Lighting**

- **Razer lights stay on when Synapse would switch them off** after some minutes without input. Before,
  a keyboard stayed dark until somebody was back, and the Mouse Dock Pro too.
- **Animated effects move on every zone** of memory and motherboards with several zones, not only on
  the first. They are sent no faster than OpenRGB carries them out, so a new color shows at once and
  not after seconds of the old effect.
- **Razer:** a keyboard turned to 0 with its own keys stays dark, and the keys work right after an
  unlock. Synapse switching a keyboard off while you are away is no longer taken for its keys. A mouse
  behind the Mouse Dock Pro gets its own brightness back when it can report it.
- **Razer devices go dark when you lock the PC**, and no longer show Synapse's rainbow. After an unlock
  Lightswitch repaints them for the full three minutes, also when you had just locked the PC before.
- **Drive Razer devices directly** can be switched off only with Synapse 3. Synapse 4 takes other
  programs' colors and shows none of them. Razer devices that are on stay on when you change the
  option, and no longer flash for some seconds when you go back.
- **A group's brightness slider changes only the brightness.** Before, it also froze the color the
  group had, so the group no longer followed the main color. The same goes for a single zone.
- **Lights no longer go out for two minutes** when a monitor stops answering while you use the PC.
- **Renaming a scene** no longer breaks the times and events that use it. A scene also keeps
  whether a group follows the main look.
- **Heat** no longer flickers at a steady temperature or turns cold after an unlock. **Screen**
  follows a turned display the right way round and the SDR brightness slider in HDR.
- A neighbor's Lian Li cables are no longer taken for yours when your receiver has its own.
- One very large OpenRGB device no longer hides the others, and an OpenRGB installed while
  Lightswitch runs is started.
- Program rules in **Scenes by time and event** look only at your own Windows session, and a time in
  the hour that repeats when summer time ends runs once.

**Displays**

- **HDR switched while the lock screen or a screen saver shows** is done once the desktop is back.
- **HDR for programs** switches HDR off when the monitor was off as the program ended, and can list
  apps from the Microsoft Store. (An **ApplicationFrameHost.exe** added before stands for every
  Store app: remove it and add the app again.)
- When one of several displays refuses the HDR switch, the switch shows what is really on.
- Each notch of the wheel moves a display with few brightness steps by one of them. A laptop's slider
  appears even when Windows wasn't ready at sign-in, and duplicated displays say why they can't be
  set.

**The rest**

- The keyboard's place stays when a slider or a device comes or goes, the Audio page no longer jumps
  when the lighting changes, and windows fit on small and highly scaled displays.
- The stats page shows the video memory in use of the whole AMD or Intel graphics card, and the
  sensor helper no longer gives up on a dropped Universal Screen because the PC slept.
- **An update that can't replace a file** leaves the old version whole, and one that was cut off is
  put right by the next installer. **Memory temperatures and CPU fan** stays on.
- Uninstalling removes the sign-in entry of a standard account too.

## 0.11.1 (beta) - 2026-12-21

### Fixed

- **Razer keyboards and other Razer devices with a brightness of their own no longer detach from
  the main Lighting controls.** In 0.11.0, turning brightness with a device's own brightness keys
  gave its group a permanent look of its own, even after turning it back to match the main level,
  so later moves of the main Lighting brightness slider (or color and effect changes) left that
  device behind. Returning the device's brightness to the main level, or moving the main
  brightness slider, now rejoins its group to the main look; changing only the main color or
  effect keeps the device's level on top of the new color. Explicit per-group overrides set in the
  Lighting page stay independent, and stale redundant group looks left by 0.11.0 are cleared on
  startup.

## 0.11.0 (beta) - 2026-12-21

### Added

- **Heat can follow the CPU, at temperatures you choose.** The Heat effect has a GPU or CPU
  choice, and sliders for the temperature of each color (40 °C and 70 °C to start). The CPU temperature
  comes from the sensor helper, MSI Afterburner or LibreHardwareMonitor, the same sources as
  the stats page.
- **Default audio devices come back.** When the device you chose as the default (or for calls)
  is unplugged, disabled or leaves Bluetooth range, Windows hands its role to another device,
  and often doesn't give it back when the device returns. Lightswitch now remembers the
  devices you chose, here or in Windows' Sound settings, and gives the role back to the first
  one in your order that is usable when a higher-priority device returns or Windows switches on
  its own. Switching to a device already in the list preserves its rank, newly connected Bluetooth
  devices take the role right away when Windows switches to them, and a Nova Lite headset that
  reports itself powered off is skipped for automatic switching.
- **The order devices come back in.** A device's … menu has **Default device order** and
  **Device order for calls**: the remembered devices in order, with **Move up**, **Move down** and
  **Forget this device**. The first one that is there has the role.
- **Volume comes back too.** A device that returns at another volume than it had when it left
  (some reset to full whenever they connect) gets its volume back.
- **Sound and microphone in Scenes by time.** Each time can also make a sound device and a
  microphone the defaults, with or without a lighting scene.
- **Remember audio devices** in the Settings menu switches the remembering off. What is kept
  (device ids, their order and volume) stays in Lightswitch's settings on this PC.
- **Microphone levels.** While the Audio page is open, each microphone's level bar shows what it
  hears, not only while an app records from it. Lightswitch listens to it meanwhile (and throws
  the sound away), so Windows shows its microphone-in-use icon. Bluetooth microphones are left
  alone: listening would switch the headset to call quality.
- **Nova Lite.** For the Arctis Nova Pro Wireless, whose base station Windows can't set the
  volume of (it always reads 100%): while Nova Lite runs and sets the headset's volume, the
  Output slider and the audio icon show the real volume and set it through Nova Lite's volume
  pipe. Turning the base station's knob moves them too. When Nova Lite also reports the
  headset itself, the Output card shows its battery (and the spare's), with **Noise control**
  (Off, Transparency, ANC) and **Sidetone** (Off to High) to choose from, and the audio icon's
  tooltip says the battery.
- **Screen colors.** A seventh lighting effect: the lights follow the colors of the main
  display, left to right along each zone, as the picture changes (HDR included). The picture is
  read on this PC only, about 30 times a second, and only while a look uses the effect.
- **Microphone mute hotkey.** **Hotkeys…** has **Microphone mute on / off**: it mutes every
  microphone (or unmutes them all), shows a red dot on the audio icon and a short notice by it,
  and lights the keyboard red while muted. **Light up when microphone is muted** in the Settings menu
  picks the keyboard, the mouse, the mouse mat, the headset, the fans and strips, all the
  lighting, or none.
- **Scenes on events.** **Scenes by time and event** (it was Scenes by time) can also bring a
  scene, a sound device and a microphone on when a program starts or closes, when the PC locks
  or unlocks, or when an audio device connects.
- **Each app's devices.** A right-click on an app in the volume mixer has **Play through** and
  **Record from**: the device that app uses, or the default. Windows keeps the choice for the
  program, as its own "App volume and device preferences" page does.

### Changed

- **The Audio page, laid out again.** Output, Input and the volume mixer each sit on a card under
  a larger heading, with **Enhancements** and **Spatial** in the heading. The device in use is
  named after the volume, in the accent color with its icon. Devices are named by their
  hardware where Windows' own name only says what kind they are ("Headphones"), without the
  number Windows adds to tell two alike apart ("4- "). The level shows along the bottom of a
  device's row.
- **Default and calls buttons.** Each device has a star (the default device) and a phone (the
  default communications device), filled green where it has that role. The headset button is
  gone.
- **A sharper flyout.** It is a little wider, for longer sliders. Cards have a fine edge, slider
  thumbs a ring and a soft shadow, segmented choices a recessed track, and switches are green
  when on.
- **One brightness for Razer keyboards and other Razer devices with a brightness of their own.**
  Lightswitch's level is now the device's own brightness, instead of a second dimming on top of
  it. Turn it with the device's brightness keys and Lightswitch's level follows at once (the
  device's group gets a look of its own, so other lights stay as they are); move the slider and
  the device follows. Not stored on the device: it has its own setting back when Lightswitch
  lets it go and at its next power-up. Devices that can't report their brightness are dimmed
  through their colors, as before.

### Fixed

- **The wheel over a tray icon.** While it turns, the value shows in a tooltip of Lightswitch's
  own that changes in place by the icon. The shell's tooltip flashed and jumped with every notch
  of volume or brightness, and on a second display's taskbar kept showing the value from before
  (the lighting's seemed stuck at 100% while it changed). Turns that come faster than they can be
  taken in are added up rather than queued.
- **Enabling one zone of a multi-zone device** no longer switches its other zones on.
- **HID LampArray devices with ranged usage descriptors, and OpenRGB protocol 6 controllers with no zones,** are now read cleanly.
- **Per-display brightness changes** made right after a linked change are no longer overwritten by the linked value, and HDR switching distinguishes displays that disconnected during a switch.
- **Very large pictures** chosen for the Universal Screen background are scaled down for the preview instead of failing to load or cropping blindly.

### Security

- **The sensor helper's shared bus mutex is restricted to SYSTEM and administrators.** Before, when `lsw-sensors.exe` created the mutex shared with other monitoring programs, any signed-in user could hold or change it.

## 0.10.0 (beta) - 2026-12-13

### Added

- **Audio tab.** Sound one click from the tray: the volume, mute, level, enhancements and
  spatial sound of the default output and the default microphone; every device, with a click to
  make it the default and a headset button for the default communications device; disable and
  enable devices; and a volume mixer with each app playing sound. Output and Input can show only
  the device in use, with a line under it for the others ("2 more devices"); the mixer folds to
  its heading. Nothing about the devices is stored: everything is read from Windows and written
  back to it.
- **Audio in its own notification icon.** The pop-out button at the end of the Audio tab, or
  **Audio in its own notification icon** in the Settings menu, moves the page to a tray icon of
  its own, with its own menu (**Sound settings…**, **Volume mixer…**). **Back into Lightswitch**
  returns it. A bar at the icon's right edge shows the volume; the mouse wheel over the icon
  sets it, and a middle click mutes.
- **Lighting in its own notification icon.** The same for the Lighting page: the pop-out button
  on the Lighting tab, or **Lighting in its own notification icon** in the Settings menu. The
  bulb is drawn as bright as the lighting, and fainter still while it is off; a middle click
  switches the lighting on or off, and the mouse wheel over it sets its brightness. Display and
  Screen stay with the sun icon.
- **The mouse wheel over the sun icon sets the displays' brightness**, all of them as Link
  displays does: SDR content where HDR is on, the monitor backlight where it is off. The sun is
  drawn brighter or dimmer to match.

### Changed

- **The Screen tab shows only while the Universal Screen is on USB.** It also stays through a
  short drop that Lightswitch is bringing back (Reconnect, or the sensor helper's port reset).
  **Stats page…** in the menu follows the same rule. Before, both stayed once the screen had
  been seen on this PC.
- **The display settings button shows a Windows logo** on its monitor.

### Fixed

- **Brightness no longer flicks back while several displays are being set.** While Link
  displays (or the wheel over the sun) set every display, a display not yet reached showed its
  level from before for a moment, then the new one. A monitor set over DDC/CI can take a second
  or more, so the slider and the sun could jump back and forth. Each display now shows the value
  being written to it until it is written.

## 0.9.2 (beta) - 2026-12-05

If you run 0.9.1 or 0.9.0, update: see Security below.

### Fixed

- **Signing out or shutting down is not held up by a device that hangs.** With "Lights out when
  locked or asleep" off, Lightswitch hands the devices back as the session ends, and now ends
  itself after 4 seconds if that is not done, as Quit does after 6. In 0.9.1 a monitor or vendor
  SDK that hung just then kept it waiting, and Windows said that Lightswitch was preventing the
  sign-out or shut-down.
- **HDR for programs counts only programs in your own Windows session.** On a PC where two
  accounts are signed in at once, a listed program that another user left running switched HDR
  on for you when you signed in or started Lightswitch, and off again when it ended. A listed
  program you run as administrator still counts.
- **A lighting program that gets in the way is named also when Lightswitch cannot look into
  its process.** The session of each process now comes from Windows' process list. Before, a
  lighting program's process in your session that Lightswitch was not allowed to open (one the
  system runs there, say) was taken to be in another session, so the Lighting page did not name
  that program, or said it ran as background services only.
- **`lsw hdr on`, `off` and `toggle` exit with 1 when they cannot tell that every display with
  HDR ended up as asked.** When Windows did not list or read a display again right after the
  switch (a display plugged in or out at that moment), `on` and `off` judged only by the
  displays it still listed, and `toggle` took an unreadable state for a change, so they could
  exit with 0 although a display had refused. Now the reading taken during the switch counts
  for a display that is not listed again, and `toggle` exits with 1 when Windows cannot report
  every display afterwards. A display that reports no HDR after the switch (one in Auto Color
  Management once HDR is off) does not fail the command, as before.
- **A long animated GIF on the Universal Screen keeps its timing.** An animation with more
  frames than are prepared (over 400, or fewer for a very large picture) shows every second or
  third frame or so; each frame left out now adds its own time to the frame shown before it.
  Before, the frame shown took its own time times the number it stood for, so an animation
  whose frames have different times ran too fast or too slow in places, and its whole length
  was wrong.
- **A failed settings export leaves the file it was to replace as it was.** Export settings now
  writes to a new file in the folder you chose and puts it in the place of the old one only
  once all of it is written; when the write fails (a full drive, a removed USB stick), the new
  file is deleted. Before, the old file was emptied first, so a failed export over an earlier
  backup lost that backup. (Only in a folder where no new file can be made, such as one with a
  very long path, is the file still written in place.)
- **Import settings keeps the settings it replaces.** Before it replaces them, it writes them to
  `%LOCALAPPDATA%\Lightswitch\Settings before import.txt`, which Import settings… can read
  back; a message says so when that file cannot be written. When the imported settings cannot
  all be stored, the earlier ones are put back, and a message says whether that worked. Before,
  such a failure left a mix of defaults, and the earlier settings were gone.
- **Razer devices you switch off are left to Synapse when the others are driven directly.**
  While Lightswitch drives Razer devices itself, it keeps a Chroma SDK session open in Synapse
  with a black effect. That effect now goes only to the kinds of device it drives (keyboards
  and keypads, mice, mouse mats; every kind when a dock, a stand, a speaker, another
  accessory or a Razer LampArray device is driven, or when none of those kinds accepts it). Before, it went to every kind, so it
  reached Razer devices you had switched off too. Chroma SDK mode is unchanged.
- **The uninstaller removes only the installation it belongs to.** A copy of `Uninstall.exe`
  run from another folder (a backup of the program folder, say) now says so and stops before it
  closes, runs or deletes anything (with exit code 2 when it is run as
  `Uninstall.exe /S _?=<its folder>`, which waits for it). In 0.9.1 it deleted the program's
  files in that folder and removed the real installation's entry in Settings > Apps, its sensor
  helper task and its settings in HKLM, so the real installation could then be neither
  upgraded nor uninstalled from Settings > Apps.
- **Cancel at the installer's or uninstaller's "Lightswitch is running" message ends it with
  exit code 1** (cancelled). In 0.9.1 it ended with 2, the code for a refused folder.
- **The sensor helper no longer resets a port the Universal Screen has left for another
  device.** Windows keeps listing the screen's hub after it is gone, and the helper reset the
  port where it was whenever a device Windows could not set up was there, even when another
  device had been plugged into that port since. Now it leaves that port alone when a device
  other than the screen's, one Windows could identify, arrived there after the screen's hub
  last did. A screen whose hub
  fails on its port, with nothing else plugged in there since, is reset as before.
- **Building from source: the release script deletes only a build folder.**
  `tools\Build-Release.ps1` now refuses, before it deletes anything, a `-BuildDir` that is the
  repository, a folder above it, a drive root or one that holds the release folder, and, unless
  it only packages (`-PackageOnly`), one that is not empty and holds no CMake build of
  Lightswitch. Before, `-Clean -BuildDir .` run
  from the repository deleted the whole checkout, and every build deleted a `stage` folder in
  whatever folder it was given.

### Security

- **Restart OpenRGB ends only the OpenRGB service's own process.** When OpenRGB runs as a
  service and still runs 3 seconds after it was asked to stop, the process that holds the
  service is ended, with the processes it started (OpenRGB.exe, when the service runs it through
  a wrapper program). In 0.9.1 every OpenRGB.exe on the PC was ended by its file name, so an
  OpenRGB window you had open, or another signed-in user's, closed without warning.
- **Switching Memory temperatures and CPU fan off is reported done only when its task is
  gone.** The sensor helper now deletes its setting only once the Task Scheduler no longer
  finds the task, and the tray says the change was made only when the helper ended with
  success. In 0.9.1, when the task could not be removed, the setting was deleted anyway and the
  tray said the helper and its task were removed, while the task went on starting the helper at
  every sign-in. When switching it on registers the task but its setting cannot be stored, the
  task is removed again (or the tray says it is still registered); before, the tray said the
  setting stayed off while the helper ran.
- **The uninstaller removes the sensor helper's task also when the helper's file is gone, and
  checks that it is gone.** In 0.9.1, when `lsw-sensors.exe` was missing (taken by antivirus,
  say), the task was left registered, starting a missing file as SYSTEM at every sign-in; after
  a reinstall into the same folder it started the new helper without Memory temperatures and
  CPU fan being switched on, and a later upgrade could stop on the helper's file in use. Now
  Windows' own `schtasks` looks for the task and removes it in every case. When it cannot,
  the uninstaller says so, removes nothing else and stays in Settings > Apps so that it can be
  run again; a silent uninstall run as `Uninstall.exe /S _?=<install folder>` ends with exit
  code 7.

## 0.9.1 (beta) - 2026-12-05

If you run 0.9.0, update: see Security below.

### Changed

- **An Alienware monitor that leaves USB is named in the log.** A monitor switched off at its
  own button leaves USB, usually within seconds, sometimes minutes later. Once it has left, its
  lights cannot be changed until it is back (lights out included), and they show what the
  monitor itself decides. The log now says when a monitor leaves USB and when it is back (the
  first three times in a run, then every hundredth), and no longer tries to send the release
  report to a monitor that is gone, which used to be logged as refused (error 1167).
- **The Universal Screen's hub is looked for only on a PC where the screen is or was seen.**
  Before, every PC walked every USB device Windows remembers, every 5 seconds.

### Fixed

- **Lights out after the monitors are switched off** now comes about 3 seconds after Windows
  notices the change (up to about 8 seconds for a monitor Windows keeps listing that only stops
  answering). It took 4 to 8 seconds, as each of the several detections that follow a
  switch-off put the confirming look off by another 5 seconds. The rule is unchanged: two looks
  in a row, at least 3 seconds apart, that find no display on.
- **A silent upgrade (`/S`, as winget runs it) starts Lightswitch again** when it closed a
  running copy, through Explorer as the signed-in user, as the finish page does. In 0.9.0 the
  tray icon was gone after such an upgrade until the next sign-in or a start by hand. An
  install as SYSTEM or in session 0 (a management tool's) still starts nothing.
- **The settings windows take the scale of the monitor they are moved to** (Lighting setup and
  its Split window, Hotkeys, HDR for programs, Scenes by time, Stats page, Screen background).
  Dragged to a monitor with another scale, their text and controls are sized for it. In 0.9.0
  they kept the size of the monitor they opened on.

### Security

- **OpenRGB is never started listening on all networks.** Lightswitch starts OpenRGB with
  `--server-host 127.0.0.1`. In 0.9.0, whenever the OpenRGB it started that way ended within
  1.5 seconds, for whatever reason and not only because it was too old for that option, it was
  started again with `--server` alone, and its server then listened on every network, where
  anyone who could reach its port could drive the lighting. Such an OpenRGB is now not started
  again until its OpenRGB.exe changes (updated, or another copy found); then **Start OpenRGB**
  on the Lighting page starts it. The log and the Lighting page say to update it or start its
  server yourself (a server you start is still used).
- **An OpenRGB server that listens on all networks is pointed out.** When Lightswitch connects
  to an OpenRGB server it did not start, and that server listens on all networks (port 6742 on
  0.0.0.0 or ::), the log and the Lighting page say so: other devices may reach it unless a
  firewall blocks the port, and OpenRGB's SDK server host setting decides where it listens. The
  server is still used; its settings are not changed.
- **Lightswitch.exe and lsw.exe load the Windows libraries they import from System32 only**, as
  lsw-sensors.exe already did. In 0.9.0 some of those imports (VERSION.dll, dxgi.dll, HID.DLL
  and UxTheme.dll among them) were looked for in the program's own folder first, so a DLL of
  that name placed beside a portable copy was loaded in their place, also when that copy was
  started as administrator.

## 0.9.0 (beta) - 2026-12-05

The first public release of Lightswitch: a small Windows tray program for HDR, display
brightness and PC lighting, with a stats page for the Lian Li Universal Screen. It is free and open
source (GPL-3.0-or-later) and needs 64-bit Windows 10 (version 1803 or newer) or Windows 11.

### What it does

- **HDR switch** in the tray: click the icon and use the switch, or middle-click the icon.
  Each switch the tray program makes goes into the log, with what asked for it (the flyout, the
  menu, a middle click, a hotkey or HDR for programs) and what each display did, with Windows'
  error when it refused.
- **HDR for programs**: a list of programs by file name. While one of them runs, HDR is on;
  when the last has ended, HDR goes back off, unless you switched it yourself in between or it
  was on already.
- **`lsw`, a command-line tool**: `lsw hdr on`, `off`, `toggle` and `status [-m short|long|exitcode]`
  (`hdr` may be left out). `on` and `off` exit with 1 when a display that can do HDR did not end
  up in the requested state. When a switch does not take, it says why on stderr, display by
  display, and for error 5 (access denied) that Windows refuses an HDR switch while the lock
  screen or a screen saver is showing, the usual cause.
- **Brightness slider for every display**: built-in screens through Windows, external
  monitors through DDC/CI (with NVIDIA's I2C route as a fallback). Each display shows only the
  slider that changes its brightness now (**SDR content** while HDR is on, **Monitor backlight**
  while it is off), its HDR state and whether it is the primary display. **Link displays** moves
  all displays with one slider of each kind; **Redetect** looks for displays again. The tray icon
  is a yellow sun while HDR is on and a grey one while it is off. Chromium-based programs
  (Chrome, Edge, Electron and CEF programs) are told when the SDR content brightness changes, so
  their windows follow without being clicked (Windows tells them nothing, also for its own
  slider): a window of one that is on screen follows the slider while it moves, about four
  times a second, and all of them are current a moment after it rests; a program that shows
  Chromium content inside its own window (WebView2) follows once the slider rests. No other
  program is disturbed, so the slider stays quick.
- **The gear in the flyout** opens the settings menu: every settings window and switch, export
  and import, help and Quit, each one click away. The tray icon's right-click menu has the same
  items.
- **The Universal Screen comes back by itself** when it drops off USB: the sensor helper
  (**Memory temperatures and CPU fan**) resets the one USB port the screen sits on, on a capped
  schedule (at most 27 times in a day), and resets nothing else. The log and the Screen tab say
  what it did; `lsw-sensors.exe look` shows, without administrator rights, which port it would
  reset now and why. It remembers where the screen's hub was last seen, so this goes on after the
  screen's entries are uninstalled in Device Manager.
- **Night light switch** in the flyout's bottom bar, beside the HDR and Lighting switches, for
  Windows' own Night light. It relies on an undocumented Windows registry format and hides
  itself when the format is not the known one.
- **RGB lighting in one place**, through Windows Dynamic Lighting, OpenRGB, and Lightswitch's
  own drivers for Razer devices, Lian Li Strimer Wireless and Universal Screen, and Alienware
  monitors.
  - Devices are grouped by type, built from what is found on your PC; anything that cannot be
    classified is listed under Other, never dropped.
  - Every device and zone has its own switch. Nothing is controlled until you switch it on. A
    device that Windows numbers anew keeps its switches.
  - Six effects that look the same on every device: Static, Breathe, Cycle, Rainbow, Gradient
    and Heat (which follows the graphics card's temperature). Devices that cannot be set LED by
    LED offer their own built-in modes instead.
  - A color for everything, for a group or for one zone: ten base colors, ten slots for
    colors of your own, eight ready-made palettes, a color bar and a saturation slider.
  - Off means dark: a switch, or brightness 0, makes something dark. Quitting from the menu
    hands every device back to its own software. OpenRGB is given up to 1.5 seconds to apply
    that before the connection closes and an OpenRGB that Lightswitch started is stopped.
  - **Lights out when nobody is looking.** When the session is locked, the displays switch off,
    the PC sleeps or no display is on any more (monitors switched off, or only a streaming
    program's virtual display left), everything that is switched on goes dark and comes back
    when you return. Signing out and shutting down leave the lights dark too. On by default;
    switch it off in the Settings menu.
  - **Scenes**: save the lighting (colors, effects, which devices are on) under a name and
    bring it back from the Lighting page, the tray menu or a hotkey, or at a time of day with
    **Scenes by time**.
  - A zone's **…** button identifies it, sets its number of LEDs, or splits a header that chains
    several fans into a row per fan.
  - **Lighting setup** lists every device and zone, with its switch, LED count, connection and
    notes, and has Rescan, the log and the self-test. Its status lines, the Razer option and
    the OpenRGB button are there only on a PC that has those devices or OpenRGB, and the first
    start's guide names no maker.
  - Tooltips explain the controls in the flyout that have only an icon.
- **Help when something is in the way**: the Lighting page names a vendor lighting program that
  may be holding a device (iCUE, Armoury Crate, MSI Center, Synapse, G HUB and others), says
  whether a window of it is open or only its background services run, and says what to do. For
  Lian Li L-Connect and SignalRGB, **Close them** closes the program after showing what it will
  close and what else stops with it: its windows as you, its Windows services with one UAC
  prompt for Windows' own tools, until Windows restarts (nothing is disabled). Only the program's
  own files, in its install folder and your session, are closed, each by its process id. It says when Windows Dynamic Lighting is driving
  a device.
- **OpenRGB without its window**: Lightswitch connects to a running OpenRGB server, or starts an
  installed OpenRGB in the background. That copy listens on this PC only, unless it is too old
  to be told so. If hardware needs OpenRGB and it is missing, the
  Lighting page offers to install it with winget. When OpenRGB stops answering, a Restart
  OpenRGB button appears in the flyout, and the restart says how far it has got.
- **Lian Li Universal Screen**, on its own Screen tab: a picture, a GIF or a live stats page
  (clock, CPU, graphics card, memory, network, in your order, °C or °F, 12 or 24 hours, optional
  accent color), its rotation and its backlight. The tab stays once the screen has been seen
  on the PC, switched off or not on USB.
  **Reconnect** restarts the screen's USB connection when
  its picture has frozen, as unplugging its cable does (Windows asks for administrator rights).
  When the whole screen is off USB, the log says once what Windows shows where it was.
- **Hotkeys** for lighting on or off, HDR on or off, next and previous scene, and lighting
  brighter or dimmer. None is set at first.
- **Export and import of the settings** as one text file, with the HDR for programs list and
  the scenes by time. An import checks the whole file before anything changes: a file cut short
  is refused (its last line counts what it holds), and a Universal Screen picture on a network
  share, a network drive or a device is left out, which the import says before it starts.
- **Alienware AW2725QF**: supported when Alienware Command Center is installed, or when you copy
  its key file into the settings folder. Lightswitch ships no key.
- **Never runs with administrator rights.** The tray program refuses them (started elevated,
  it starts itself again as you). The optional Memory temperatures and CPU fan come from a small
  separate helper, `lsw-sensors.exe`, that reads the memory modules' sensors and the fan
  counters, fan control values and temperature inputs of the mainboard's ITE sensor chip (it
  never sets a fan's speed), and that resets the Universal Screen's one USB port when the
  screen drops off USB (see above); it is installed only by the installer, switched on and off
  with one UAC prompt, and started by a scheduled task.
  Before anything gets administrator rights, its file and folders are checked to be
  changeable by administrators only, from their real permissions.
- **Read-only self-test** (Help and troubleshooting > Run the self-test) that writes a report
  you can attach to a device report. Every line passes through one filter that removes personal
  details, serial numbers and device paths.
- **Installer and portable zip.** The installer upgrades in place. Its uninstaller removes the
  helper's task, the program and its shortcuts; it leaves your settings and log in place and
  says where they are. The portable zip has no helper.
- **Careful with what it receives.** OpenRGB's server, Afterburner's shared memory, pictures,
  registry values and names that devices report are all treated as untrusted and bounded.
- Keyboard control in the flyout: Tab, the arrow keys, Page Up and Down, Home and End, Space and
  Enter. Esc closes it.

### Good to know

- **Which file:** `Lightswitch-0.9.0-Setup.exe` installs for all users (one UAC prompt);
  `Lightswitch-0.9.0-portable.zip` runs from any folder, without the sensor helper. Extract all
  its files first: run from inside the zip or copied out on its own, the program starts without
  the Lian Li devices.
- **This build is not code-signed yet.** Windows SmartScreen will show "Windows protected your
  PC" when you first run the installer or the program: choose **More info**, then **Run
  anyway**. What that means is in
  [Unsigned builds](https://github.com/OverbuiltWorks/lightswitch/blob/main/docs/UNSIGNED-BUILDS.md);
  the plan for signing is in the
  [Code signing policy](https://github.com/OverbuiltWorks/lightswitch/blob/main/docs/CODE-SIGNING-POLICY.md).
- **Check your download** against `SHA256SUMS.txt`, one of this release's files. In PowerShell:
  `Get-FileHash .\Lightswitch-0.9.0-Setup.exe`.
- **One program per device.** Lian Li L-Connect, SignalRGB and similar programs, or anything
  else that drives the same devices, must not run at the same time as Lightswitch. **Close
  them** closes L-Connect and SignalRGB for you.
