# How Lightswitch uses administrator rights

Lightswitch talks to hardware, so it is fair to ask what it can do on your PC. This page says
what runs with which rights and why, what the program writes and where, and what it connects
to. To report a security problem, see [SECURITY.md](../SECURITY.md).

## The short version

- `Lightswitch.exe` (the tray program) and `lsw.exe` (the command-line tool) **never run with
  administrator rights**. Their manifests ask for none (`asInvoker`), and if you start
  `Lightswitch.exe` with "Run as administrator", it starts itself again without them and leaves.
- The only feature that needs administrator rights is **Memory temperatures and CPU fan**. It is not
  done by the tray program but by a small separate helper, `lsw-sensors.exe`, which reads the memory
  modules' temperature sensors and, from the mainboard's ITE or Nuvoton sensor chip, the fan speeds,
  the fans' control values and the temperature inputs (the CPU's among them), and publishes the
  numbers. It never sets a fan's speed, unless an administrator has unlocked fan control in a
  command prompt (see [Fan control](#fan-control-locked)). Its one other job: when a Lian Li
  Universal Screen drops off USB, it resets the one USB port the screen sits on, a port it finds
  itself and nobody can name to it (see below). It is off by default, is only in the installed
  version, and asks for rights once (one UAC prompt) when you switch it on or off.
- Three buttons ask for administrator rights each time you press them, for Windows' own tools
  in System32 with arguments Lightswitch fixes: **Restart OpenRGB** when OpenRGB runs as a
  service, **Reconnect** for the Universal Screen, and **Close them** when a lighting program it
  closes runs as Windows services (see [What it starts](#what-it-starts)).
- **Update now**, in an installed copy, asks for administrator rights to run the new version's
  installer, after its checks.
- By itself, Lightswitch connects to nothing outside your PC, only to OpenRGB (127.0.0.1) and Nova
  Lite's volume pipe on it. It asks GitHub for the latest release when you choose **Look for a new
  version**, or once a week while **Tell me about new versions** is ticked (off at first), and
  **Update now** downloads from there. If you add smart lights, it talks to those on your home
  network. The details are under [What it connects to](#what-it-connects-to).
- The OpenRGB install that you confirm is downloaded by Windows' package manager (winget). **Full
  guide** in the menu opens a page on github.com in your browser, only when you click it.
- Nothing is sent to a lighting device until you switch that device on.

## Why the tray program never has the rights

A tray program reads a lot that any program you run can change: your settings in the registry, your
environment, the pictures you choose for the Universal Screen, a settings file you import, and
whatever answers on OpenRGB's local port, from GitHub or on your home network. If such a program ran
as administrator, any bug in any of that reading would hand administrator rights to whatever wrote
it, at every sign-in. So the tray program does everything as you, and the one job that needs more is
done by a helper that reads nothing of the kind.

## What runs with which rights

| What | Rights | Why |
|---|---|---|
| `Lightswitch.exe` | Yours, always | HDR, brightness, lighting, the stats page, hotkeys, HDR for programs, lights out and the settings file need no more |
| `lsw.exe` | Yours | Switching HDR needs no more, and the lighting is done by the running tray program |
| `lsw-sensors.exe run` | SYSTEM, started by the scheduled task "Lightswitch memory sensors" | Reading the memory modules' sensors and the mainboard's sensor chip goes through PawnIO, which accepts only administrators; resetting a USB port needs administrator rights |
| `lsw-sensors.exe look` | Yours | Prints which port of the Universal Screen the helper would reset now, and why; reads only Windows' device list and the helper's note of the screen's port in HKLM (`HKLM\SOFTWARE\Lightswitch\ScreenPort`) |
| `lsw-sensors.exe install` / `uninstall` | Administrator, one UAC prompt, when you tick or untick **Memory temperatures and CPU fan** | Creating or deleting a machine-wide scheduled task needs it |
| `lsw-sensors.exe fans-status` | Yours | Prints what fan control does; reads only HKLM |
| `lsw-sensors.exe fans-unlock` / `fans-lock` | Administrator, typed in a command prompt | Allows fan control on this PC, and takes that back |
| `lsw-sensors.exe fans-board` / `fans-quieter` / `fans-cooler` | Administrator, one UAC prompt when you choose it in the menu (shown only when unlocked) | Creating and removing a Windows service needs it |
| `lsw-sensors.exe fans-service`, `fans-worker` | SYSTEM, the service "Lightswitch fans"; exists only while Quieter or Cooler is chosen | Setting a fan goes through PawnIO |
| The installer (also when **Update now** starts it) and the uninstaller | Administrator (one UAC prompt) | They write to Program Files and to the machine's list of installed programs |
| "Restart OpenRGB", when OpenRGB runs as a Windows service | Administrator, one UAC prompt each time you press it | Stopping and starting a service needs it |
| "Reconnect" for the Universal Screen | Administrator, one UAC prompt each time you press it | Restarting a USB hub needs it |
| "Close them", when what it closes includes a Windows service or a window running with administrator rights | Administrator, one UAC prompt each time you confirm it | Stopping another program's service, or ending a program that has administrator rights, needs it. Windows of programs you run are closed as you, without a prompt |

**What `lsw` can ask of the tray program.** For scenes, the lights and their brightness, `lsw` sends
the running Lightswitch one Windows message (`WM_COPYDATA`) of a fixed form: a scene's name, on, off,
toggle, status, the list of scenes, or a brightness from 0 to 100. Anything else is refused. Nothing
in it is a path, a program or a setting. Windows only lets programs send it that run on the same
desktop with at least the same rights, so a web page or a sandboxed app can't. Another program of
yours could change the lights this way, and nothing more. No network port is opened.

### Memory temperatures and CPU fan: the helper

Shown on the stats page of the Lian Li Universal Screen, and used by the **Heat** effect. They are
read through [PawnIO](https://pawnio.eu), a separately installed driver, with PawnIO modules that
OpenRGB ships. Intel chipsets, DDR4 modules, Nuvoton chips and the CPU's own sensor were tried with
simulated hardware only.

- **Memory modules:** DDR5's sensor hub (SPD5118), and DDR4 modules whose SPD says they have a sensor
  (JEDEC JC-42.4) and whose sensor answers with a known maker's id. The bus (the SMBus) is read with
  `SmbusPIIX4.bin` (AMD) or `SmbusI801.bin` (Intel); each module refuses to load on the other's
  chipset. Only reads.
- The CPU fan, the pump and the CPU's temperature sensor are wired to the mainboard, whose sensor
  chip (the "Super I/O") counts every fan header's turns, drives each header's fan control (its
  PWM duty) and reads several temperature inputs. On boards with an ITE chip the helper reads all
  three with the LPC module (`LpcIO.bin`), the same file LibreHardwareMonitor ships. The ITE
  chips it reads are IT8613E, IT8620E, IT8625E, IT8628E, IT8631E, IT8638E, IT8686E, IT8688E,
  IT8689E, IT8696E, IT8721F, IT8728F, IT8771E and IT8772E, as the mainboard's first chip at port
  0x2E. The IT8771E's control values are not published: LibreHardwareMonitor and Linux's driver
  disagree about where that chip keeps them.
- **Nuvoton chips** (NCT6776, NCT6779, NCT6791 to NCT6793, NCT6795 to NCT6799, NCT6683, NCT6686 and
  NCT6687) are looked for only where no ITE chip answered, at port 0x2E and then 0x4E. A chip counts
  when its id is one of those listed, its monitoring part is switched on, its address reads the same
  twice, and its vendor's mark is right. Its registers are in banks, so the bank register (NCT6775
  family) or the page and index (NCT668x) is written to read one. The bank is put back before the
  lock is let go. Some firmware shuts the chip's ports; the helper opens them for each reading and
  shuts them again. Nothing else is written. A table from LibreHardwareMonitor names the CPU fan for
  83 boards (`lsw-sensors/nuvoton-boards.inc`, MPL-2.0); on others the chip's usual input counts.
- **The CPU's own sensor** is read only where the mainboard's chip gives no CPU temperature, and only
  if `AMDFamily17.bin` or `IntelMSR.bin` is beside the helper or in OpenRGB's folder: AMD's control
  temperature, or Intel's package temperature. Reads only.
- On ITE boards, which header is the CPU fan, which is the CPU's second header (CPU_OPT, where an
  AIO pump usually sits) and which temperature input is the CPU's comes from LibreHardwareMonitor's
  table of boards with these chips, matched by the maker and board name the BIOS reports. It holds
  138 board names: 128 Gigabyte boards from the P67/H67 generation to Z790, B650, X870 and X870E (no
  B760, B850 or Z890), 6 ASUS, 2 Biostar, 1 ECS and 1 Shuttle. For each of them the CPU's
  temperature input is known, and the second CPU header for the 69 that have one (the X870E AORUS
  PRO ICE: CPU fan on the first header, the second CPU header on the fifth, the CPU on the third
  input). On a board that isn't in it, the first header is taken as the CPU fan, and there is no
  pump header and no CPU temperature from the helper. The table is LibreHardwareMonitor's, reduced
  to indexes, and stays under its licence, the MPL-2.0 (`lsw-sensors/boards.inc`).
- A fan's control value is shown only while software (FanControl, say) or a fixed setting runs
  that fan: while the board's own automatic curve runs it, the helper, like
  LibreHardwareMonitor, reports no value. Nor for fan outputs 1 to 3 of the chips with an ON/OFF
  mode (IT8620E, IT8628E, IT8689E, IT8721F, IT8728F, IT8772E) while that mode runs them at full
  speed (register 0x13, as Linux's driver reads it).
- Boards with a Fintek or other chip still need LibreHardwareMonitor or Open Hardware Monitor
  running for the CPU fan and the CPU temperature (MSI Afterburner also gives the CPU temperature).

**Switching it on.** Tick **Memory temperatures and CPU fan** in the menu. Lightswitch first
checks that `lsw-sensors.exe` and every folder above it can be changed by administrators only
(see "The permission check" below), then starts `lsw-sensors.exe install` by the final path that
check resolved and judged (never by a path built again afterwards, so a link the tray was started
through cannot be pointed elsewhere before the prompt), through one UAC prompt, with nothing else
on the command line. The helper checks the same again and then:

- registers the scheduled task **Lightswitch memory sensors** (root folder of the Task
  Scheduler): run as SYSTEM, highest run level, started at any user's sign-in, no time limit, not
  stopped on battery, one copy at a time, running `"<install folder>\lsw-sensors.exe" run` with
  the System32 folder as its working folder;
- writes `HKLM\SOFTWARE\Lightswitch`, `MemorySensors` = 1 (only administrators can write there;
  the tray reads it to show the tick); when that cannot be written, it removes the task again
  before it has run, and the tray says the setting stays off (or, if the task could not be
  removed either, that it is registered and to choose the setting again);
- starts the task at once, so the readings appear within a few seconds.

**Switching it off.** Untick it. One UAC prompt for `lsw-sensors.exe uninstall`, which stops the
task, waits up to five seconds for the helper to end, deletes the task and, once the Task
Scheduler no longer finds it, deletes the HKLM value. When the task cannot be removed, the value
stays, so the menu still shows the setting ticked, and the tray says it is still on. The tray
says the setting changed only when the helper ended with success and the HKLM value agrees.

**Where the choice lives.** Only in that task and that HKLM value. Nothing in your user
registry or your files can switch it on.

**What the helper does, all of it.** Once it runs, it loads PawnIO's library from
`%ProgramFiles%\PawnIO\PawnIOLib.dll`, and each module (those named above) from its
own folder or from `%ProgramFiles%\OpenRGB\`, each only after the permission check has passed
for that file, and by the final path the check judged (`%ProgramFiles%` read from the machine's
registry, not from the environment). The two readings are independent: each has its own PawnIO
handle and its own lock, and either works when the other can't (no memory sensors, no known chip,
a module missing). Every five seconds it:

- takes the SMBus lock that every sensor program on Windows shares
  (`Global\Access_SMBUS.HTP.Method`), reads each memory module's temperature and lets go;
- takes the ISA bus lock that LibreHardwareMonitor, FanControl and PawnIO's LPC module use for
  the sensor chip (`Global\Access_ISABUS.HTP.Method`, waiting at most 50 ms and skipping the round
  when another program holds it), reads the chip's fan counters, its fan controls' values and its
  temperature inputs, and lets go;
- publishes the numbers;
- looks in HKLM whether fan control left a note to give fans back (see
  [Fan control](#fan-control-locked)); without fan control there is none;
- every 30 seconds, looks at Windows' device list for the Universal Screen (see "The Universal
  Screen's USB port" below) and, only when it has dropped off USB, resets its port on the
  schedule there.

An abandoned lock counts as taken; it always releases a lock; it never touches a bus without
its lock.

Finding an ITE chip, once after each start, writes only what finding it takes, as
LibreHardwareMonitor does it: the chip's configuration key to port 0x2E, its logical-device
select (which the helper puts back as it found it), the configuration exit, and register numbers
to the chip's index port. The readings are then read: a register number written to the
environment controller's index port and the value read from its data port, for each fan
counter, each fan control and each temperature input. For a reading, no fan control or PWM value is
ever written, so it changes neither a fan's speed nor how FanControl or the BIOS controls it. An ITE
chip not in the list is only taken out of
configuration mode again, as LibreHardwareMonitor does. Another maker's chip that answered with
its id gets one byte more, 0xAA, the configuration exit of SMSC/Microchip, Winbond, Nuvoton and
Fintek chips: the 0x55 bytes of ITE's key are SMSC's enter key, so such a chip may have been put
into configuration mode, and LibreHardwareMonitor's own detection ends with the same byte.
Neither is asked again until the helper starts again (the next start of Windows, or switching
the setting off and on). The
mainboard's maker and model are read from `HKLM\HARDWARE\DESCRIPTION\System\BIOS` (written by
Windows at start-up) to find the board in the table above.

**What the helper does not do.** It reads nothing from any user's registry or environment and no
file from a folder users can write to. It takes no input: its command line is one fixed word (`run`,
`install`, `uninstall`, `look`, or one of the words for fan control in the table above), and anything
else is refused. It writes no files (in the registry only its opt-in value, its note of the screen's
port and, once unlocked, what fan control keeps), sets no fan speed while fan control is locked,
opens no window, and makes no network connection. Apart from the screen's one USB
port, it changes no device: it never disables, restarts or re-enumerates a device, a hub, a root
hub or a USB controller. Windows' libraries come from System32 only: its imports are resolved
from System32 only (the program file tells Windows so), and `SetDefaultDllDirectories` limits
later searches to System32 before anything else runs. PawnIO's library is the one other, loaded
by the full path the permission check judged (above).
COM is used only by `install` and `uninstall`, for the Task Scheduler; `run` loads no COM, no
shell and nothing from a user profile.

**What it publishes.** A block of 192 bytes in the memory section `Block` inside a private
namespace (`Lightswitch.MemorySensors`) whose boundary holds the SYSTEM account. Windows lets
only a process running as SYSTEM create that namespace, so no other account can take its names
first and keep the helper from starting. One copy runs at a time: the helper holds a mutex in the
namespace for as long as it runs, which no user may open. When a new copy finds the namespace
left by a copy that was stopped (a reader may still hold it), it can take that mutex, knows the
old copy is gone, destroys the old namespace and makes a new one. Signed-in users may only look
names up in the namespace, and the section can be written by SYSTEM and Administrators and only
read by signed-in users. The block holds a version, the number of modules, each module's
temperature in tenths of a degree, the time of the reading and a status; then the sensor chip's
id and port, each fan header's speed and control value, which of them is the CPU fan and which
the pump header, each temperature input and which is the CPU's, their own time and a status. The
first 64 bytes are laid out as the first helper wrote them, so an older Lightswitch reads its
memory temperatures as before and sees no fan block, and a newer Lightswitch next to an older
helper finds no fan block and shows no fan speed from it. The control values and temperatures
came later than the speeds and are marked as present: a Lightswitch that knows only the speeds
reads those as before, and a newer one next to a helper that wrote only the speeds has no control
values or temperatures from it. The last 64 bytes say what the screen's port reset is doing
(waiting, resetting or given up; which case, which port, how many resets this outage, the last
one's time and result, when the screen came back); a Lightswitch from before it maps only the
first 128 bytes, and a newer one next to an older helper finds no such block and tells you what
you can do yourself. The layout is in [`common/MemorySensors.h`](../common/MemorySensors.h). The
tray program treats it as untrusted: it checks that the section belongs to SYSTEM or
Administrators and checks every field (version, size, count, value ranges, age) before it shows a
number.

**Without it.** The portable version has no helper: **Not available on this PC** in the menu says so.
Without PawnIO, or on a PC whose memory has no such sensors, the stats page shows "--" for the
memory. Without `LpcIO.bin`, or on a board without one of the chips above, the CPU fan's speed
and control value come from LibreHardwareMonitor or Open Hardware Monitor when one of them runs,
and the CPU temperature from MSI Afterburner or one of those.

**The Universal Screen's USB port.** The screen sometimes drops off USB: the USB hub inside it
does not come up after a power cut or a crash (Windows then lists an "Unknown USB Device" with a
problem code where the hub was), or its LCD drops off that hub. Resetting the USB port it sits
on brings it back: the port goes down and comes back up, and the screen is set up afresh, as
after a replug. That needs administrator rights, so the helper does it, on its own, while
Memory temperatures and CPU fan is on. The code is `lsw-sensors/screen-port.cpp`.

- *Which port.* The helper finds it itself in Windows' device tree, which only Windows' Plug
  and Play manager writes. The screen's hub is a USB hub `1A86:8091` that has or had the
  screen's LCD (`1CBE:A088`) or LED ring (`0416:8050`) on it, and nothing else on it now. Lian
  Li's wireless receiver uses a hub with the same ids; it never had either, and its own devices
  are on it, so it never counts, even when it is plugged in where the screen's hub once was and
  so takes that hub's old id (a hub without a serial number is named by its place). The port is
  one of: the port where that hub was, when Windows lists a failed device there
  (`USB\VID_0000&PID_xxxx`, on the same parent hub and port number, with the same instance
  suffix), and no device other than the screen's parts and hubs and those listed as
  `USB\VID_0000` has arrived on that port since the hub last did (by their last arrival times in
  the device tree; when Windows has no arrival time for a device or for the screen's hub, that
  device does not count); the hub's own port, when the hub is listed as failed; or the LCD's
  port on that hub, when the hub runs, the LCD is gone from it or failed, and nothing else is on
  that port. Failed means problem code 10 (could not start) or 43 (stopped answering). The hub
  whose port it is must be running. Every id is compared whole, ignoring case, as Windows
  compares them. A PC on which no such hub was ever seen has no port to reset, and the helper
  does nothing.
- *When Windows forgets the screen.* Uninstalling the screen's entries in Device Manager (or
  `pnputil /remove-device`) deletes what ties the port to it. So the running helper keeps its own
  note of where the screen's hub was last seen, taken from Windows' entries only, in
  `HKLM\SOFTWARE\Lightswitch\ScreenPort` (see the table below). It uses the note only while
  Windows lists no hub of the screen at all, and then resets that port only for a failed device
  or a failed hub with the screen's hub's ids on it, as above. Something else working on that
  port means the screen was moved or removed: the note is deleted. `look` says when what it
  prints comes from the note.
- *What it leaves alone.* A device disabled in Device Manager, one without its driver, or with
  any problem code other than 10 or 43; a port with something on it other than the screen's
  failed LCD (for example the screen in a firmware updater); a port where Windows lists a screen's hub
  that is gone, once another device (not one listed as `USB\VID_0000`) has arrived there after
  that hub; a screen's ring that fails while its
  LCD runs (only the LCD's drop is handled). While a Universal Screen is on USB it does nothing
  about the place of another one, since Windows goes on listing the port a screen was moved away
  from.
- *Two screens.* Once two Universal Screens were on USB at the same time, the helper knows both
  hubs and looks after each by itself: its own port, its own schedule and its own limits. It
  remembers the two hubs in the same registry key (`Screens`). While a screen is on USB in a third
  place, so that one of them was moved, it does nothing about either.
- *What it does to it.* One request, `IOCTL_USB_HUB_CYCLE_PORT`, for that port number, to that
  hub (opened by the device path Windows gives for it). Never a restart or re-enumeration of a
  hub, a root hub or a controller, and in the LCD's case never the hub's own port.
- *When.* It looks every 30 seconds. A failed device must have been failed for 15 seconds, so that
  Windows' own retries come first; a gone LCD must have been gone for a minute while its hub ran
  (Reconnect takes it away on purpose for a few seconds). Then one reset, and the next ones 1, 5 and
  15 minutes and every hour after the first, within the 24 hours from the start of the outage (time
  asleep not counted); then none until the screen's hub runs again or the helper starts again. Never
  more than 27 in any 24 hours for a screen, over all outages, until the helper starts again. None while Windows
  has set that hub or its controller up again in the last two minutes (their last arrival time in
  the device tree), and after a wake from sleep the 15 seconds or the minute are waited again. The
  screen back on USB ends the outage; a port that stays empty after a reset does not, so a port that
  fails again later in the day goes on with the same count.
- *What you can tell it.* Nothing: the tray program sends it nothing, and no file, registry
  value a user can write, environment variable or command line names a device to it.
  `lsw-sensors.exe look`, without administrator rights, prints which port it would reset right
  now and why, and resets nothing.
- *Why it is safe to offer.* The port is the screen's own, by its place next to the screen's
  hub; nothing a user writes can move it. The worst it can do is reset the port where the
  screen's hub or LCD was while nothing working is on it, at most 27 times in any 24 hours (with two
  screens, each one's port); each
  reset of a failed device can bring up Windows' "USB device not recognized" notice.
  It makes none while somebody signed in has said in Lightswitch that the screen is gone. The tray
  program then holds the event `Global\Lightswitch.ScreenGone.{...}`, and the helper only looks
  whether it is there. Any program could make that event: all it does is keep the resets away.

Lightswitch logs what the helper did and shows it on the Screen tab. When the helper is not
running, or gave up, the log and the Screen tab say what you can do: press **Reconnect**, which
starts Windows' own `pnputil.exe` through a UAC prompt to restart the screen's hub while it runs
(see the table below; if you say no at the prompt, nothing happens), or unplug and replug the
screen's USB cable or its power.

### Fan control (locked)

The helper can also run the CPU fan and the case fans by the CPU's temperature. It is locked: without
`HKLM\SOFTWARE\Lightswitch\Fans`, `Unlocked` = 1, which only `lsw-sensors.exe fans-unlock` in an
administrator's command prompt sets, no value that sets a fan is written and the menu doesn't mention
it. It has run against a simulated chip only, never on a real mainboard. This section is for people
who read or work on the code.

**What it takes no input from.** The choice is one of three fixed words on the helper's command line,
behind a UAC prompt. It is kept in HKLM as a number, 0 to 2. The tray program sends nothing to the
service, which reads no file and no user's registry. The curves are fixed in the program.

**Which fans.** Only on mainboards in the board table with an ITE chip, only the CPU fan and headers
the table names as plain case fans, and only while the board's own automatic control runs them. Never
the pump's header, nor one that stands still or turns as fast as a pump.

**What is written.** Of each such fan, two registers: its control (bit 7 off: manual) and its duty,
never below 30%. What both held before is first written to `Fans\Note` in HKLM and flushed to the
disk. Giving a fan back is writing those two values, duty first, and reading them back.

**Who gives them back.**

1. The worker, the process that sets them: when it is told to stop, before the PC sleeps or shuts
   down, at 90 °C, when the temperature can't be read for 6 seconds or hasn't moved for 5 minutes,
   when a fan stops, when any register isn't as it left it (another program, or the board), and when
   its guard has gone or shows no sign of life for 8 seconds.
2. The guard, the service's process: as soon as the worker has ended for any reason, or when that
   shows no sign of life for 8 seconds; it ends it then.
3. Windows' service manager starts the guard again when it was ended or crashed, and the first thing a
   guard does is to give back what the note says.
4. The sensor helper's reader looks at the note every 5 seconds and gives the fans back when nobody
   has looked after them for 20 seconds. It also undoes Lightswitch's values if another fan program,
   which found them when it started, puts them back when it ends.

After heat the fans are taken again when the CPU is below 80 °C, looked at after 1 to 10 minutes.
After a temperature that stood still for 5 minutes they are taken again once it moves. After any
other trouble it is tried five times; ten minutes of running well start that count anew. After three
lost workers or five lost guards within ten minutes the board keeps its fans until Windows starts
again.

**What no software can do.** When Windows itself freezes, or if PawnIO's driver stops working while
the PC runs on, the fans stay at the speed they were last given, at least 30%, until the PC is
restarted: the firmware then sets the chip up anew. The CPU's own protection against heat is not
affected. If a fan program started while Lightswitch ran the fans is closed only after Lightswitch
was uninstalled, it may leave a fan at such a speed; a restart mends that too.

### The permission check

Wherever Lightswitch decides that a file "only administrators can change", it decides from the
permissions Windows enforces, not from the path. It opens the file, asks Windows for its final
path (which resolves junctions, links, short names and `..`), then opens the file and every
folder above it up to the drive root by that final path, without following links, and reads
their owners and access lists. The file passes only if:

- it is on a local fixed drive, has a single name (no hard links), and no folder on the way is a
  link or mount point;
- every owner is SYSTEM, Administrators or TrustedInstaller;
- no other account may change the file, add or delete anything in the folder that holds it, or
  delete, rename or change the permissions of any folder above it.

(Being allowed to create a new folder in a folder above, as every signed-in user may in `C:\`,
does not count: it cannot replace anything on the path.) The tray program runs this check on
`lsw-sensors.exe` before it shows the UAC prompt, and the helper runs it on itself before
`install` and before `run`, and on PawnIO's files before it loads them. The code is in
[`common/PathTrust.cpp`](../common/PathTrust.cpp).

The installer sets the install folder's access list explicitly (owner Administrators; SYSTEM and
Administrators full control; Users and app packages read and run), so the check passes there
even when the folder above was looser.

### Started with "Run as administrator"

`Lightswitch.exe` checks its rights before anything else: the Administrators group in its token, and
the integrity level. Started with administrator rights, it asks Explorer (which runs as you) to start
it again, passing on at most `--autostart`, and leaves.

If Explorer itself has administrator rights (User Account Control switched off, or the built-in
Administrator account), it makes a token of its own without them: `CreateRestrictedToken` with
`LUA_TOKEN`, as User Account Control makes them, at medium integrity. The new process is created
suspended, its token is read back, and it runs only if the rights are gone; it then checks itself once
more. If any of that fails it shows one message and leaves. It never tries a second time (the switch
`--limited` marks the second process). Started by SYSTEM or a service account with no ordinary
desktop to hand over to, it only shows the message: such an account keeps its rights whatever is taken
out. The diagnostics modes (`--selftest`, `--render-*`) are started again the same way there; with User
Account Control on they show the message.

A portable copy runs with the rights of whoever can write its folder: a library put next to
`Lightswitch.exe` under the name of one it uses is loaded with it, before it can check its
rights. Do not start it with "Run as administrator" from a folder that other accounts or
programs can write, such as Downloads.

## What it starts

| Program | When | How |
|---|---|---|
| `OpenRGB.exe --server --server-host 127.0.0.1` | Lighting is on, OpenRGB is installed under Program Files and no OpenRGB server is running | As you, with no window, listening on this PC only. Never started without `--server-host 127.0.0.1`: an OpenRGB too old for that option ends at once and may be started again only once its OpenRGB.exe changes (its server would otherwise listen on all networks), which the log and the Lighting page say; a server you start yourself is still used. Stopped when Lightswitch quits (at sign-out or shut-down Windows ends it). An OpenRGB found anywhere else is never started |
| `winget install --id OpenRGB.OpenRGB -e --source winget` | You press **Install OpenRGB** and confirm | As you, in its own console window, by its full path. winget asks for its own rights and terms |
| Your web browser, at Lightswitch's guide or its releases page on github.com, or at overbuiltworks.com | You click **Full guide** in the menu, **Release page** in the window of **Look for a new version**, or the link in **About Lightswitch** | Through Windows' default browser, as you |
| `Lightswitch-<version>-Setup.exe /S`, the new version's installer | You press **Update now** in an installed copy | By the final path of the downloaded file, through one UAC prompt, after its size, its SHA-256 (in `SHA256SUMS.txt` and in GitHub's own record) and the version it says it is have been checked. The file is held open from before the checks until the installer has ended or Lightswitch has quit, so that nobody can change, delete or replace it, or rename a folder above it, meanwhile. `/NOSTARTMENU` is added when there is no Start menu shortcut now. It runs from the System32 folder, closes this copy, upgrades in place and starts the new one as you |
| `Lightswitch.exe --updated <process id>`, the new version | A portable copy has replaced its files after **Update now** | As you. It waits (15 seconds at most) for the old copy to end, then starts as usual. If it can't start, or ends within a second and a half, the old files are put back |
| `Lightswitch.exe --limited` (itself again) | Every program has administrator rights here (User Account Control switched off, or the built-in Administrator account) | With those rights taken out, see above |
| Your web browser, at https://openrgb.org | Instead of winget, when winget is not installed | Through Windows' default browser, as you |
| `sc.exe`, `taskkill.exe` and `timeout.exe` in `cmd.exe` | You press **Restart OpenRGB** and OpenRGB runs as a service | Each by its full path in the Windows System32 folder, with fixed arguments, after a UAC prompt. The service `OpenRGB` is stopped with `sc stop`; 3 seconds later, if its process still runs (a hung service ignores the stop), that process is ended with `taskkill /F /T /FI "SERVICES eq OpenRGB"`, which matches only the process that holds the service at that moment, and `/T` ends with it the processes it started (when OpenRGB runs as a service through a wrapper program, OpenRGB.exe is the wrapper's child); 2 seconds later the service is started with `sc start`. Nothing is ended by its file name: an OpenRGB window you opened, or another user's, is not touched |
| `sc.exe stop`, `timeout.exe` and `taskkill.exe` in `cmd.exe` | You press **Close them**, confirm the list it shows, and the list has a Windows service or a window that runs with administrator rights | Each by its full path in the Windows System32 folder, after one UAC prompt for all of them, run from that folder with no window. The only names on the command line are those compiled into Lightswitch for the programs it closes, today L-Connect's services `LConnectServiceWatcher` and `LConnectService`, their files `L-Connect-Service-Watcher.exe` and `L-Connect-Service.exe`, SignalRGB's service `SignalRgbService` (its maker also writes it `SignalRgb.Service`) and its file `SignalRgbService.exe`, and the program files `L-Connect 3.exe`, `L-Connect Editor.exe`, `L-Connect ScreenAnimationEditor.exe`, `L-Connect Smart Media Search.exe`, `SignalRgb.exe` and `SignalRgbLauncher.exe`, each checked to hold only letters, digits, spaces, `-`, `.` and `_`. Besides them it holds only numbers: the ids of the processes found and the number of your Windows session. No name read from the system, the registry, a file, the environment, OpenRGB or a device ever goes on it. Only what still runs is handed to it: a window's process only when it is still that file in the program's own install folder (`Program Files\Lian-Li\L-Connect 3` for L-Connect, `VortxEngine` in your `AppData\Local` for SignalRGB), in your session, and not run by another account as far as Windows' process list says; a service only while it runs and is started from the program's folder (its configuration is read; SignalRGB's from `WhirlwindFX\SignalRgb` in your `AppData\Local`, and only while one of its programs runs). Services are stopped with `sc stop`, a watcher first, 2 seconds apart; 3 seconds after the last stop, a service's process that still runs is ended with `taskkill /F /PID <id> /FI "IMAGENAME eq <file>" /FI "SESSION eq 0"` (one that stopped has no process left with that id). A window is asked to close with `taskkill /PID <id> /FI "IMAGENAME eq <file>" /FI "SESSION eq <your session>"` and ended 5 seconds later with the same and `/F`. Each `taskkill` names one process by its id and ends it only while that id is still that file in that session: no other process with the same file name, yours or another user's, is touched. Nothing is disabled or reconfigured (no `sc config`), so the services start again when Windows restarts. For L-Connect's two services the whole line is `cmd.exe /d /c ""C:\Windows\system32\sc.exe" stop "LConnectServiceWatcher" >nul & "C:\Windows\system32\timeout.exe" /t 2 /nobreak >nul & "C:\Windows\system32\sc.exe" stop "LConnectService" >nul & "C:\Windows\system32\timeout.exe" /t 3 /nobreak >nul & "C:\Windows\system32\taskkill.exe" /F /PID 4001 /FI "IMAGENAME eq L-Connect-Service-Watcher.exe" /FI "SESSION eq 0" >nul 2>&1 & "C:\Windows\system32\taskkill.exe" /F /PID 4000 /FI "IMAGENAME eq L-Connect-Service.exe" /FI "SESSION eq 0" >nul 2>&1"` (with the PC's own System32 folder, and the services' process ids in place of 4001 and 4000) |
| A close request (`WM_CLOSE`) to the windows of a program **Close them** closes, then `TerminateProcess` | You press **Close them** and confirm | As you, only to processes in your session whose file is one in the list above, in the program's own install folder, after checking again that the process id still belongs to that file; ended only if it has not closed within 5 seconds, and left as it is when Lightswitch quits meanwhile |
| `pnputil.exe /restart-device` | You press **Reconnect** for the Lian Li Universal Screen | By its full path in the Windows System32 folder, after a UAC prompt, for one device: the USB hub inside the screen, taken from Windows' device list (a hub of the screen's own kind that its ring or LCD is or was on, with no other device on it now). Its device id is checked to hold only the characters such an id has before it goes on the command line |
| `lsw-sensors.exe install` or `uninstall` | You tick or untick **Memory temperatures and CPU fan** | By the final path the permission check judged (in the install folder, links resolved), through a UAC prompt |
| `Lightswitch.exe --selftest` (a second copy of itself) | You choose **Run the self-test** (menu, or Lighting setup) | As you. Its only window is its flyout, shown for about a second to see where it opens. It only reads, writes `selftest.txt` and `selftest-*.png` beside the log (or, when that folder can't be written, in `%TEMP%\Lightswitch`), and ends; the report then opens from where it was written, in the program Windows uses for text files |
| `Lightswitch.exe --import-settings <process id> "<file>"` (a new copy of itself) | You choose **Import settings…**, the file has passed the check and you confirm | As you. The running copy quits; the new one waits for it to end (15 seconds at most), checks the file again, writes the settings and then starts as usual. The log shows the command line without the file's path |
| Windows Settings pages (Display, Dynamic Lighting) | You click the button for them | As you |

## What it connects to

- **OpenRGB's server on this PC:** TCP to 127.0.0.1, port 6742. Lightswitch announces itself as
  "Lightswitch", reads the device list and sends modes and colors to the devices you switched
  on. Anything on that port is treated as untrusted: packet sizes, string lengths and the
  numbers of devices, zones, modes, colors and LEDs are capped, every read has a deadline, and
  a server that sends too much is disconnected rather than allowed to exhaust memory. For a
  server Lightswitch did not start, Windows' lists of TCP connections and listening ports are
  read once per connection (nothing is changed); if the process at the other end of that
  connection listens on all networks, the log and the Lighting page say so.
- **Nova Lite's volume pipe on this PC:** `\\.\pipe\NovaLite.Volume`, a local named pipe,
  opened so that the program at the other end can't act as you (`SECURITY_IDENTIFICATION`).
  Lightswitch reads Nova Lite's reports of the headset volume and, where it sends them, of the
  headset's battery, noise control and sidetone (one JSON line each), and sends the volume,
  noise control and sidetone you set. A line longer than 64 KB is thrown away. It is waited for only
  on a PC with a SteelSeries USB output. While it is missing, Windows tells Lightswitch when it
  comes, and it is looked for every five minutes in case.
- **GitHub, only when you ask.**
  `https://api.github.com/repos/OverbuiltWorks/lightswitch/releases/latest`, when you choose **Look
  for a new version** or click the notice about one, and once a week (up to a day later, so that not
  everyone asks at once) while **Tell me about new versions** is ticked. After a look that got no
  answer it asks again after 6 to 12 hours, then less and less often. The request holds the address
  and `User-Agent: Lightswitch`, and nothing about you, your PC or your version; GitHub sees your
  internet address, as any website does. **Update now** downloads `SHA256SUMS.txt` and the installer
  or the zip from the release. Only HTTPS with a valid certificate (TLS 1.2 or 1.3) to github.com,
  api.github.com and *.githubusercontent.com is used, and each redirect is checked against that
  list. No cookies are kept and no sign-in is made, to a proxy either. Windows' proxy settings are
  used. Answers are limited in size and time and treated as untrusted. A version that is not newer
  than yours is never installed. A signed copy also has Windows look up whether the certificates that
  signed the update were revoked (over HTTP, at the addresses named in them, Microsoft's for
  Lightswitch's own; 10 seconds at most), unless this PC knows already. To keep all of it off, leave **Tell me about new versions**
  unticked and don't choose **Look for a new version**.
- **Smart lights on your home network, only if you use them.**
  - *Looking for them:* when you press **Find smart lights** (mDNS through Windows' own DNS service,
    and Govee's multicast question to 239.255.255.250) or **Look there** (the address you typed). A
    light you added and switched on that doesn't answer, or answers as another one, is looked for
    the same way, as the router may have given it another address.
  - *Talking to them:* only to the lights you added (or are pairing), and only while they are
    switched on in Lightswitch, to read how they are, light them and give them back. An imported
    settings file can bring lights with it; they are treated the same way.
  - *Ports:* TCP 80 (WLED), 443 (Hue Bridge) and 16021 (Nanoleaf); UDP 21324 (WLED, or the port set
    in it), 60222 (Nanoleaf), 4001 and 4003 (Govee). UDP port 4002 on this PC is open only while a
    Govee light's answer is awaited.
  - *What is refused:* any address that is not private or link-local IPv4, wherever it comes from,
    so nothing goes to the internet. No maker's cloud service is asked. A Hue Bridge is known by its
    public key from the pairing; one with another key is sent nothing.
  - To keep all of it off, add no smart lights. **Forget** removes one that was added.
- Nothing else. There is no telemetry and no crash upload.

The OpenRGB install that you can start from the Lighting page is done by winget, which
downloads from its own sources.

## What it watches on your PC

None of this needs administrator rights.

The copy that drives the devices holds the mutex `Global\Lightswitch.Devices.{...}`, one for the
whole PC, so that with two people signed in only one copy writes to them. Signed-in users may wait for
it and nothing else. It holds no data. A program that keeps it delays the lights by ten seconds at
most.

| What | When | What is seen, and nothing more |
|---|---|---|
| **Hotkeys** | Only for the shortcuts you set in **Hotkeys…** | Each is registered with Windows' `RegisterHotKey`, so Windows tells Lightswitch when that key combination is pressed. Nothing else you type is seen: there is no keyboard hook. A new shortcut is first tried with Windows under a spare id, to find out whether another program holds it. While the Hotkeys window is open, all the shortcuts are unregistered |
| **The mouse wheel over an icon** | Only while the pointer rests on one of Lightswitch's notification icons (checked every 150 ms; it stops as soon as the pointer leaves) | A low-level mouse hook (`WH_MOUSE_LL`), because Windows sends a notification icon no wheel messages. Only the wheel's turns are used; every mouse event goes on to the rest of the system unchanged, and nothing is kept |
| **Audio page** | While the Audio page or the audio icon's flyout is open (levels about 30 times a second, apps about once a second); the audio icon alone checks the default output's mute every few seconds | Windows' audio devices, their defaults, volume, mute, level, enhancements and spatial sound, and the apps with an audio session: their name, process id and file path (for the icon), volume, mute and level, from Windows' audio service (Core Audio). Each app's process is opened briefly for its file path (`PROCESS_QUERY_LIMITED_INFORMATION`). Nothing of it is stored |
| **HDR for programs** | Every three seconds, only while the list is not empty (or while HDR is still to be switched back) | The file names of the running processes in your own Windows session, with the session of each from Windows' process list (`WTSEnumerateProcessesW`; when that fails, every process's name from a Toolhelp snapshot), compared with the list. No process is opened, and nothing is read from any of them |
| **Add a running program…** (in HDR for programs) | While that window is open | The titles of the open windows and the file names of their programs, to show in the list. Only the file name of the one you pick is kept |
| **Add a file…** (in HDR for programs) | When you pick a file | Only its file name is kept. The file is not opened |
| **Lighting off when locked or asleep** and **Lighting off when the monitors are off** | While Lightswitch runs; the monitors are asked every 5 seconds while the second setting and Lighting are on and the lights are on (once sooner, 3 seconds after a look first finds no display on, to confirm it), every 2 seconds while the lights are out because no display is on, and not at all with that setting or Lighting off or while the lights are out for the lock, the PC sleeps or Windows has the displays off | Windows' notifications for this session's lock and unlock (`WTSRegisterSessionNotification`), for the displays' power state (`GUID_CONSOLE_DISPLAY_STATE`), and for sleep and resume. Whether any display is on: Windows' list of active displays, and for each the kind of connection, whether a monitor device is behind it and the device path of its graphics adapter (`QueryDisplayConfig`, `DisplayConfigGetDeviceInfo`; a display its driver reports as indirect virtual, or one on an adapter Windows enumerates from software, `ROOT` or `SWD`, other than Windows' own fallback driver `ROOT\BasicDisplay`, counts as virtual; a display with no monitor device behind it counts as off), and one brightness read (DDC/CI, the same read as the brightness slider's, through Windows or NVIDIA's I2C route) from each monitor that has answered one before, in this run or an earlier one (`Brightness`, below). Nothing on a monitor is set by it. A monitor that has a device and was never seen answering DDC/CI cannot be told apart from one that is on, so it always counts as on. Lightswitch also asks Windows to close it before the session's other programs at sign-out and shut-down (`SetProcessShutdownParameters`), whatever the setting; with the setting off, nothing else of this changes anything |
| **Monitors** (experimental, on the Display page while a virtual display is used) | Nothing at all until the option under **Experimental** is ticked. Then the displays are listed when they change, when the menu opens, and every 5 seconds while the monitors are off (every minute once nothing has helped for a minute). They are switched only when you ask for it, and back on as described in the guide; when Windows refuses that, on the lock screen for example, it is tried again until a monitor is on | Windows' list of connected displays (`QueryDisplayConfig`), and for each its connection and the device path of its graphics adapter. To switch, `SetDisplayConfig` with the same desktop less the real monitors, and later the desktop as it was; never stored in Windows' own memory of display settings (`SDC_SAVE_TO_DATABASE` is not used) |
| **Lighting programs that get in the way** | Every five minutes, every minute while a device refuses or keeps losing control, and when you press **Rescan** or **Close them** | The file names of the running processes and which Windows session each is in (Windows' process list, `WTSEnumerateProcessesW`; when that fails, a Toolhelp snapshot and `ProcessIdToSessionId` for each), and the names of the running Windows services, compared with a list built into Lightswitch. Looking opens no process, except that in that fallback `ProcessIdToSessionId` opens each one briefly to learn its session; nothing is read from any of them. When you press **Close them**, and again when you confirm, each listed process is opened briefly (`PROCESS_QUERY_LIMITED_INFORMATION`, and `PROCESS_TERMINATE` to learn whether you can end it) to read its file's full path; Windows' process list (`WTSEnumerateProcesses`) says which account runs it; and each listed service's state and configured file are read (`QueryServiceStatusEx`, `QueryServiceConfigW`) |
| **Heat** (a lighting effect) | Every two seconds, only while a look uses the effect and the lights are on | With **GPU** chosen, the graphics card's temperature, through the same vendor library calls as the stats page: NVIDIA's `nvapi64.dll` or AMD's `atiadlxx.dll`, both part of the graphics driver and loaded from System32 only. With **CPU** chosen, the CPU's temperature from the same sources as the stats page: the sensor helper's block, MSI Afterburner's shared memory, or LibreHardwareMonitor or Open Hardware Monitor (their WMI providers) |
| **Stats page** (Universal Screen) | Once a second, only while the screen shows it | Load, memory and network traffic from Windows. The CPU's average and fastest clock from Windows' performance counters (`% Processor Performance`, for all processors and for each, times the base clock), else from MSI Afterburner. The graphics card's load, temperature, clocks, fan speed and fan control value from its driver's library (`nvapi64.dll` or `atiadlxx.dll`, System32 only), else from Afterburner's shared memory, else from a monitoring program. The memory temperatures, and the CPU's temperature, the CPU fan's and the pump header's speed and control value, from the helper's block when **Memory temperatures and CPU fan** is on and the board's sensor chip is one it reads; where the helper has no value, the CPU temperature comes from Afterburner, then from LibreHardwareMonitor or Open Hardware Monitor (their WMI providers), and the fans' values from those two. All of it is read only; nothing is set, and no fan is controlled |
| **Scenes by time and event** | Once a minute, only while there are times set; every two seconds, only while a rule waits for a program to start or close | The local time; this session's lock and unlock (the notification above); the audio devices that are usable (the Audio service's own list); and for program rules the file names of the running processes in your own Windows session (as for **HDR for programs**), compared with the names in the rules. No process is opened. The window also lists the running programs' file names, to pick from, while it is open |
| **Screen** (a lighting effect) | About 30 times a second, only while a look uses the effect and the lights are on | The main display's picture, through Windows' desktop duplication (`IDXGIOutputDuplication`), shrunk on the graphics card to a few dozen pixels across and averaged into colors. Nothing of it is stored or leaves the PC. Windows' SDR white level for that display is read about once a second while the picture is HDR, to bring it down to it. Where Windows refuses that (some laptops with two graphics cards), the picture is copied through GDI instead, five times a second |
| **Beat** and **Spectrum** (lighting effects) | While something plays, only while a look uses one of the effects and the lights are on | The sound of the default output, through Windows' loopback recording (`IAudioClient`), and which apps have a sound stream open (`IAudioSessionManager2`). No microphone is opened, and no sound is kept, written or sent |
| **Key colors** (**Press a key**) | Only while that window is in front and **Press a key** is on | The keys you press in that window, to select them. Nothing of it is kept |
| **A Razer device's brightness keys** | While Lightswitch drives a Razer device that can report its brightness | The device's brightness; how long ago the last key or mouse input was (`GetLastInputInfo`), not what it was; and, only when a brightness changed in a way that may be Synapse's doing, whether Synapse is among the running programs, at most every five seconds |
| **Who uses the PC** | While Lightswitch runs | Which Windows session is in use, so that with two people signed in only that one's copy drives the devices. Nothing of the other session is read |

## What it writes, and where

### Files

| Where | What |
|---|---|
| `%LOCALAPPDATA%\Lightswitch\Lightswitch.log` | The diagnostics log. It starts over when it passes about 2 MB. Every line passes through the same filter as the self-test report, so it holds no account SID, MAC address, serial number, user, computer or profile folder name |
| `%LOCALAPPDATA%\Lightswitch\lcd-session.txt` | A small note about the Universal Screen's LCD connection |
| `%LOCALAPPDATA%\Lightswitch\lcd-session-2.txt`, `lcd-session-3.txt` | The same for a second Universal Screen and for a Vision 9.2 screen |
| `%LOCALAPPDATA%\Lightswitch\Update` | Only during an update: the download, in a folder with a random name that only you, administrators and Windows can open. Deleted afterwards, or a few seconds after the next start |
| `Lightswitch-update`, beside a portable copy's `Lightswitch.exe` | Only during **Update now**: the new files, then the old ones until the new version has started. Only you, administrators and Windows can open the folder, and the files are held from their check until the new version runs. Deleted by the new version. An update that was cut off is undone at the next start; at every moment of it there is a `Lightswitch.exe` that starts (on a drive with NTFS) |
| `%LOCALAPPDATA%\Lightswitch\selftest.txt` and `selftest-*.png` | Only when you run the self-test, from the menu or with `--selftest` (or into the folder you name) |
| `%TEMP%\Lightswitch\selftest.txt` and `selftest-*.png` | Only when you run the self-test and neither the log's folder nor the folder you name can be written |
| A file or folder you name | Only for `--render-stats` and `--render-flyout` |
| The settings file, where you choose to save it | Only when you choose **Export settings…** |
| `%LOCALAPPDATA%\Lightswitch\Settings before import.txt` | Only when you import a settings file: the settings it replaces, in the same form as an export. Those of an earlier import get their date and time into their name and stay |
| `%LOCALAPPDATA%\Lightswitch\Import under way` | Only while an import is being stored. Where it is found at a start, the import was cut off: the settings from before it are put back, and a message says so |

The log, the LCD note and the self-test report are opened in a way that does not follow links
planted in the folder. An installed Lightswitch writes nothing to its install folder; a portable copy
replaces its own files there when you press **Update now**. The helper writes no files at all.

**The settings file.** **Export settings…** writes everything stored under
`HKCU\Software\Lightswitch` (see below) to one UTF-8 text file, at the place you pick in the Save
dialog, and nowhere else: first to a new file in that folder (`lsw*.tmp`), which takes the place of
the file you named only once all of it is written, and which is deleted when the write fails, so a
failed export leaves an older file of that name as it was. It holds your switches, colors, scenes,
hotkeys, the HDR for programs list, scenes by time and the other options. It does not hold: what
this PC's Razer devices answered when they were first asked (`Lighting\Razer`, a cache that is
learned again and could be wrong for another PC's devices), what the network tile measured on this
PC (`Lighting\Stats`), which monitors answered DDC/CI (`Brightness`, a measurement of this PC's
monitors), the keys of Hue and Nanoleaf lights (`Lighting\SmartKeys`) and how smart lights were
before (`Lighting\SmartBefore`), the sign-in entry, the Memory temperatures and CPU fan setting in
HKLM, the AW2725QF key file or the log. It names your devices by their serial numbers and holds the
names and addresses of your smart lights and the full paths of the pictures you chose, so look
through it before you post it anywhere. **Import settings…** reads only the file you pick. Before
anything changes, the whole file is checked: it must be a file on disk of at most 4 MB, start with
Lightswitch's header and a format version this version knows, hold only numbers, text, lists of text
and binary values, end with the line that counts its keys and values (a file cut short is refused),
stay within fixed limits on the number of keys and values and their sizes, and name only keys made
of letters, digits, spaces, `-`, `_` and `.`, so nothing can land outside the settings key. A file
with any of what an export leaves out of `Lighting` and `Brightness` in it is refused. A Universal
Screen picture that is not on this PC's own drives (a network share, a drive Windows reports as a
network drive, or a device path) is left out of the import, which says so before it starts, so a
settings file can't make Lightswitch open a file on another computer. Only after that, and after you
confirm, does Lightswitch restart with `--import-settings` (see "What it starts"); the new copy
checks the file again before it replaces the settings. What an export leaves out is kept as it was
on this PC. Before the settings are replaced, the ones there are written as an export would write
them to `%LOCALAPPDATA%\Lightswitch\Settings before import.txt` (an earlier file of that name is kept
under its date and time); when the imported settings cannot
all be stored, the earlier ones are put back, and a message says whether that worked and names that
file when it was written. When that file cannot be written, the import goes on, and a message says
so.

Lightswitch also reads, but never writes:

- `%APPDATA%\Lightswitch\keys\AW2725QF.bin`, a file you may place there yourself (see
  [DEVICES.md](DEVICES.md));
- `lang\*.txt` beside the program and in `%APPDATA%\Lightswitch\lang`: translations being tried. They
  are read when the program starts in another language than English and when the settings menu opens;
  at most 2 MB each. They are texts only: nothing in them is run, and one that lacks a value or has a
  wrong placeholder is left out.

### Registry

| Where | Written by | What |
|---|---|---|
| `HKCU\Software\Lightswitch` | Lightswitch, as you | All settings: brightness options, the guide, the options listed below, and under `Lighting` the switches, colors, the colors of single keys and LEDs (`KeyColors`, one text per zone, at most 256 zones and 4096 LEDs each), the smart lights you added (`SmartLights`: name, address and id of each), their keys (`SmartKeys`: Hue and Nanoleaf, encrypted by Windows for your account) and how each was before (`SmartBefore`), your saved colors (`CustomColors`), the scenes (`Lighting\Presets`) and Universal Screen options. Only the device and zone switches you set are stored, at most 4096 of each, whatever an OpenRGB server reports. `Lighting\Razer` keeps what this PC's Razer devices answered when they were first asked and, while Lightswitch's brightness is on one, the brightness it had before (`OwnBrightness`, removed when it is put back). `Lighting\Stats` keeps what the stats page's network tile measured: the fastest download and upload this PC has reached (`FastestDownKbps`, `FastestUpKbps`, written only when one rises), and today's download and upload totals with their date, the adapter they were counted from (its interface number), its counters they were counted up to and which Windows session that was (`Today`; written when the stats page starts counting, at most once a minute while it is drawn, when the screen switches to a picture or off, and when Lightswitch quits). The totals are what Lightswitch could count since midnight: traffic it cannot place in today, such as what came before it started in a Windows session begun on an earlier day, is left out. These are measurements, used only to draw the tile; they are not in the settings file and never leave the PC. `Brightness` keeps which monitors have answered DDC/CI, for **Lighting off when locked or asleep** (`AnsweringMonitors`, one line per monitor: the route it answered on, `windows` or `nvidia`, its name and its device path), written only when a monitor answers for the first time or on another route, or is no longer counted because it doesn't answer while the PC is being used, never by the self-test or the other diagnostic modes; it is a measurement too, not in the settings file, and kept as it is by an import |
| `HKCU\Software\Microsoft\Windows\CurrentVersion\CloudStore\...\windows.data.bluelightreduction.bluelightreductionstate`, value `Data` | Lightswitch, as you, when you use the Night light switch | Windows' own Night light state (on or off, and when it changed). An undocumented format: written only when the value read matches the known layout |
| Windows' own per-app audio device preferences | Windows, when you pick **Play through** or **Record from** for an app | The device that app's program plays through or records from, or none for the default. Lightswitch asks Windows through the undocumented interface Windows' own "App volume and device preferences" page uses (`Windows.Media.Internal.AudioPolicyConfig`); Windows stores it where it keeps its own |
| `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`, value `Lightswitch` | Lightswitch, as you | Sign-in start, when you turn it on (`"<path>\Lightswitch.exe" --autostart`). An installed copy takes the entry over from a copy in another folder when it starts; a portable copy does that only when the other is gone |
| `HKLM\SOFTWARE\Lightswitch`, value `MemorySensors` | `lsw-sensors.exe install` (removed by `uninstall`) | 1 while Memory temperatures and CPU fan are on (the name is the first version's, kept so upgrades find it) |
| `HKLM\SOFTWARE\Lightswitch\ScreenPort`, values `Hub`, `Port`, `ScreenHub`, `Seen`, `Screens` | `lsw-sensors.exe run` (the helper, as SYSTEM) | Where the Universal Screen's hub was last seen: the hub above it, the port number, the screen's hub's own id and when, and with two screens the ids of both hubs (written when that changes, else at most once a day; deleted when something else works on that port). Kept when Memory temperatures and CPU fan is switched off and through upgrades; removed by the uninstaller. Every user can read it; the tray uses it read-only for the log and Reconnect |
| `HKLM\SOFTWARE\Lightswitch\Fans`, values `Unlocked`, `Profile`, `OtherProgram`, `Note` | `lsw-sensors.exe` | Fan control: allowed, the choice, whether another program was found setting the fans, and what the fans' registers held. Only there after `fans-unlock`. Kept through upgrades; removed by `fans-lock` and the uninstaller |
| `HKLM\SOFTWARE\Lightswitch\Fans\Now` | The fans' service | What it does now and its last 40 events, for `fans-status` and the self-test. Gone when Windows restarts |
| Task Scheduler, `\Lightswitch memory sensors` | `lsw-sensors.exe install` (removed by `uninstall`) | Starts the helper at sign-in (see above) |
| `HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\Lightswitch` | The installer | The entry in Settings > Apps |

Sign-in start is always the plain per-user Run entry, without administrator rights.

Some of the values directly under `HKCU\Software\Lightswitch`:

| Value | What |
|---|---|
| `AudioTray`, `LightingTray` | 1 or 0: **Audio in its own notification icon** and **Lighting in its own notification icon** on or off, written when you change them (off when the value is missing) |
| `AudioRemember` | 1 or 0: **Remember audio devices** on or off, written when you change it (on when the value is missing) |
| `AudioChosenOutput`, `AudioChosenOutputCalls`, `AudioChosenInput`, `AudioChosenInputCalls` | Lists of up to 8 audio device ids (Windows' own names for them, such as `{0.0.0.00000000}.{…}`), in the order their role comes back in: the devices you chose as the default device and the default communications device, for output and input. Written when you choose one, in Lightswitch or in Windows' Sound settings, or move or forget one, while **Remember audio devices** is on. They stay on this PC like every other setting here |
| `AudioPicked` | Up to 4 lines, for the default output, microphone and each one for calls: the id of the device you picked by hand and that is still in use, so starting Lightswitch again keeps it. Written when that changes, while **Remember audio devices** is on |
| `AudioVolumes` | Up to 32 lines of an audio device id, a tab and its last volume (0 to 100), most recently changed first, to give a device that comes back its volume. Written when a device leaves or Lightswitch quits, while **Remember audio devices** is on |
| `AudioFolded` | Which sections of the Audio page are folded (1 Output, 2 Input, 4 the volume mixer, added up), written when you fold or open one |
| `AutoDark` | 1 or 0: **Lighting off when locked or asleep** on or off, written when you change it (on when the value is missing) |
| `AutoDarkMonitors` | 1 or 0: **Lighting off when the monitors are off** on or off, written when you change either (as `AutoDark` when the value is missing) |
| `BacklightInHdr` | 1 or 0: **Monitor backlight while HDR is on** on or off, written when you change it (off when the value is missing) |
| `HotkeyLightingOnOff`, `HotkeyHdrOnOff`, `HotkeyNextScene`, `HotkeyPreviousScene`, `HotkeyBrighter`, `HotkeyDimmer`, `HotkeyMicMute` | The shortcut you set for each (key and Ctrl, Alt, Shift); removed when you clear it |
| `Language` | The language chosen while trying a translation (see [CONTRIBUTING.md](../CONTRIBUTING.md#translations)); missing otherwise |
| `UpdateTell` | 1 when **Tell me about new versions** is ticked |
| `UpdateSkipped` | The version you chose **Skip this version** for |
| `Brightness\MonitorsLeftOff` | 1 while Lightswitch has the monitors off, so that the next start turns them on if the program was ended by force. Not in the settings file |
| `Brightness\UpdateLooked`, `UpdateFound`, `UpdateTold`, `UpdateRunning` | When GitHub last answered, the newer version it named, the one a notice was shown for, and an update that is under way. Not in the settings file |
| `Brightness\Seen` | Whether this PC has had an HDR display, lighting, a Universal Screen, a Razer device and more than one display, so that only what was never there is left out; and whether you said that the Universal Screen is gone. Not in the settings file |
| `Brightness\AudioThere` | The ids of the audio devices of your orders that could be used when Lightswitch last looked, so that one that comes while Lightswitch isn't running gets its role back at the next start. Written when that changes, while **Remember audio devices** is on. Not in the settings file |
| `Brightness\MicsMuted` | The microphones the mute hotkey has muted and nobody has switched on since, so that it switches them on again after a restart too. Not in the settings file |
| `ExperimentalMonitors` | 1 or 0: **Switch the monitors off while a virtual display is used** (off when the value is missing) |
| `Brightness\MonitorsUnasked` | 1 once you ticked **Don't ask again** when the monitors were switched off. Not in the settings file |
| `Brightness\HdrOwed` | 1 while **HDR for programs** has switched HDR on and not off again yet, so that it is still done after a restart; removed then. Not in the settings file |
| `HdrPrograms` | The **HDR for programs** list: file names only, no paths; removed when the list is empty |
| `SceneTimes` | The **Scenes by time** list, one time and scene name each (`07:00 Day`; only the time for a time with only audio devices); removed when the list is empty |
| `SceneTimesAudio` | The audio devices of the **Scenes by time** times that have any: the time, a tab, the sound device's id, a tab, the microphone's id (either may be empty); removed when there are none |
| `SceneTimesApplied` | The date, time and scene of the time that was applied last, so that each comes on only once |
| `SceneEvents` | The **Scenes by time and event** rules on events, one per line: the event, what it watches (a program's file name, or an audio device's id), the scene, the sound device's id and the microphone's id, tab between them; removed when there are none |
| `MicMuteLight` | Which lights turn red while the microphone is muted (a group's number plus one, 14 for all, 0 for none); written when you change it (when the value is missing: the keyboard once that hotkey is set, none before) |

### Devices

- A device is written to only after Lightswitch has identified it and you have switched it
  on. Listing devices only reads. Once you have switched a device on, off means dark, and for
  some devices that means Lightswitch goes on writing to them (see below).
- Razer brightness is set without saving it to the device. Lightswitch never asks OpenRGB to save
  a mode to a device.
- Smart lights are given back as they were when they are switched off, when the PC sleeps or shuts
  down, and when Lightswitch quits (see [DEVICES.md](DEVICES.md#smart-lights-on-the-home-network)).
- Alienware monitors keep the last colors they were sent until their own software sets them
  again. So do Lian Li wireless devices when you quit.
- With the master Lighting switch off, everything that is switched on is driven black until
  you switch the master on again or quit; this is kept across a restart.
- While the session is locked, the displays are off or the PC is going to sleep, everything
  that is switched on is driven black in the same way, and lit again afterwards, unless you
  switched off **Lighting off when locked or asleep** or **Lighting off when the monitors are
  off**, each for its part. Nothing stored is changed by it.
- A device you switch off by itself is made dark. An OpenRGB device and the Lian Li devices get
  one last write (black) and are let go. A Razer device, a Windows Dynamic Lighting device and
  an Alienware monitor are held dark, which means written to, for as long as Lightswitch runs,
  because their own software would light them again at once; after a restart they are not
  touched while they stay switched off.
- Quitting hands every device back to its own software. Signing out or shutting down with
  **Lighting off when locked or asleep** on is the exception: everything that is switched on is
  left dark and nothing is handed back (see [DEVICES.md](DEVICES.md#how-each-route-works)).
- What can change on audio devices is the default device, the default communications device, volume
  and mute (of a device or an app), enabled or disabled, enhancements and spatial sound. That
  happens when you do it on the Audio page or with the audio icon, press the microphone mute hotkey,
  or have set a sound device or microphone in **Scenes by time and event**. While **Remember audio
  devices** is on, a device that comes back also gets its role and volume again. Lightswitch asks
  Windows' audio service, as you, without administrator rights; Windows stores the result as it does
  for its own Sound settings. Default devices, enabling and enhancements go through IPolicyConfig,
  the undocumented interface Windows' Sound control panel uses. Lightswitch stores only the audio
  values in the table above.

## Install and uninstall

- The installer installs for all users, only into its own folder directly inside a Program Files
  folder (the path is made full, must not contain `..` and must not be a link; never Program
  Files itself or a folder deeper down). The folder must be new, or the installed version's
  folder as recorded in HKLM: a folder that already exists for another reason is refused. It then
  sets the folder's access list explicitly, as described above, and records the folder in HKLM
  as soon as that has worked, so an install that stops halfway can be run again into it.
- An upgrade stays in the installed version's folder; the folder page is not shown then.
- The new files are written to the folder `update` inside the install folder first, under the same
  access list, and take the old ones' places only when all are there. When one can't be put in its
  place, all the old ones are put back (exit code 8). Until the old ones are deleted, the file
  `all-replaced` in that folder says that the new version is whole; an installer that finds the folder
  left by one that was cut off goes by it. An old file that is still in use, such as `lsw.exe` running
  in a console, is removed at the next restart.
- Only one installer or uninstaller runs at a time (the mutex `Global\LightswitchSetup`; exit code 4).
- It checks the free space on the drive first (exit code 9 when there is too little), before it closes
  or changes anything.
- On an upgrade with Memory temperatures and CPU fan on, it stops and removes the helper's task
  before replacing the files and installs it again afterwards, within the installer's own UAC
  prompt (no second one); whether it was on is read from HKLM. Meanwhile the value `SensorsWereOn` in
  the installer's own registry entry (HKLM) says so, so that an update that was cut off doesn't leave
  it off. The
  old helper is run only from the installed version's folder, never from any other folder.
  Nothing per-user decides anything the installer does. An upgrade with fan control in use gives the
  fans back and removes the service before the files are replaced, and makes it again afterwards.
- At the end, the installer's last page starts Lightswitch (**Start Lightswitch now**) through
  Explorer, so the program runs as you, not with the installer's rights. A Lightswitch that runs in
  your session from another folder (a portable copy) is asked to quit first, as its own **Quit**
  does, and given 10 seconds. Nothing is ended by force. A silent install (`/S`) shows no pages. A
  silent upgrade starts Lightswitch again only if it closed it (also when the upgrade failed and the
  old version was put back), the same way through Explorer, and never when the installer runs as
  SYSTEM or in session 0 (an install by a management tool starts nothing).
- The uninstaller works only on the installation HKLM records. It works on the folder it runs
  from, so a copy of it run from any other folder says so and stops before it closes, runs or
  deletes anything (exit code 2); the folders are compared made full, with long names, without
  a trailing `\` and ignoring case. When HKLM records no installation, it goes on only from a
  folder directly inside a Program Files folder, as the installer requires.
- The uninstaller asks a running Lightswitch to quit (it hands devices back first) and runs
  `lsw-sensors.exe uninstall` when the helper is there and it runs from the installed version's
  folder as HKLM records it. Then, in every case (also when the helper's file is gone), it asks
  Windows' own `schtasks.exe /Query` whether the helper's task is still there, and if it is, removes
  it with `schtasks.exe /Delete` and asks again. When the task is still there, it says so (a silent
  uninstall shows nothing and ends with exit code 7) and stops before it removes anything else, so
  the installation stays registered and the uninstall can be run again. Otherwise it removes the
  HKLM value, the sign-in entries that start this installation, of every account that is signed in
  (the value `Lightswitch` below
  `HKEY_USERS\<account>\Software\Microsoft\Windows\CurrentVersion\Run`, and Windows' mark for it
  below `Explorer\StartupApproved\Run`), the program files, the shortcuts, the entry in Settings >
  Apps, the helper's note of the screen's port in HKLM and, after giving the fans back, the fans'
  service and the `Fans` key. A program file still in use, and the folder with it, is removed at the
  next restart. The exit codes (1 for a cancel, 2, 4, 5 when Lightswitch could not be closed, and 7)
  reach only a caller that runs `Uninstall.exe _?=<install folder>` (with `/S` for a silent run),
  which waits for the uninstaller. Settings > Apps and `Uninstall.exe /S` start a copy of the
  uninstaller in the temporary folder and return at once, so their caller does not see them.
- **The uninstaller does not delete your settings or the log.** It runs with administrator
  rights, and an administrator's program deleting files in a folder you can write to can be
  tricked into deleting something else. It tells you where they are: the registry key
  `HKEY_CURRENT_USER\Software\Lightswitch` and the folder `%LOCALAPPDATA%\Lightswitch`, and, if
  they exist, `%APPDATA%\Lightswitch` (an Alienware key file or a translation you put there) and
  `%TEMP%\Lightswitch` (a self-test report), for each account that used Lightswitch. Delete them
  yourself if you want them gone. The sign-in entry of an account that is not signed in is left too
  (it points at a program that is no longer there and does nothing).
- The portable zip installs nothing and contains no helper. Delete the folder to remove it; the
  settings in `HKCU\Software\Lightswitch` and the log folder stay until you delete them.

## Unsigned files

See [UNSIGNED-BUILDS.md](UNSIGNED-BUILDS.md). A file that Lightswitch downloads itself doesn't carry
the mark that makes SmartScreen ask, so an update shows only the UAC prompt.
