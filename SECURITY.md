# Security

## How Lightswitch uses rights

The tray program (`Lightswitch.exe`) and the command-line tool (`lsw.exe`) never run with
administrator rights; started elevated, the tray program starts itself again without them. The
one feature that needs those rights, Memory temperatures and CPU fan, is done by a separate
helper, `lsw-sensors.exe`: installed only by the installer, off by default, started by a
machine-wide scheduled task as SYSTEM once the user switches it on (one UAC prompt). Through
PawnIO it reads the memory modules' temperature sensors on the SMBus and, from an ITE or Nuvoton
sensor chip, the fan tachometers, the fan controls' current values and the temperature inputs (and,
if an administrator put PawnIO's module for it there, the CPU's own sensor). For that it writes only
what reading takes: the configuration key and exit, the logical-device select, register and bank
numbers, and on some Nuvoton boards the bit that opens the chip's ports, which is put back.
The helper also holds a fan control that is locked: until an administrator types
`lsw-sensors.exe fans-unlock` in a command prompt, it writes no value that sets a fan (see
[Fan control](docs/HOW-IT-USES-RIGHTS.md#fan-control-locked)).
It does one more thing that is not a reading: when the PC's Lian Li Universal Screen drops off USB,
it resets the one USB port the screen sits on (`IOCTL_USB_HUB_CYCLE_PORT`), at most 27 times in
any 24 hours. It finds that port itself in Windows' device tree, which only Windows writes: a
device Windows could not set up on the port where the screen's own USB hub was, that hub
itself when it failed, or the screen's LCD port on that hub when nothing else is on it. The hub
counts as the screen's only when the screen's LCD or LED ring is or was on it and nothing else
is on it now. Only problem codes 10 and 43 count as failed; a disabled device, or one without
its driver, is left alone. No user can name a device to it, and it never restarts a hub, a root
hub or a controller; the worst it can do is reset the port where the screen's hub or LCD was
while nothing working is on it (`lsw-sensors/screen-port.cpp`).
The helper takes no input (its command line is one of a few fixed words; it reads no user
registry, environment or user-writable file), writes no files, opens no window and makes no
network connection; it publishes the readings and what the port reset did in a 192-byte block,
in a private namespace that only SYSTEM can create, which the tray program validates as
untrusted input. Before anything runs with
administrator rights, the program's file and every folder above it are checked, from their
actual permissions, to be changeable by administrators only, and it is started by the path
that check judged.

By itself, Lightswitch connects only to OpenRGB on this PC (127.0.0.1). Two more connections are made
only when the user asks for them, and what comes from any of the three is treated as untrusted:

- **GitHub**, to look for a new version (when chosen in the menu, or weekly, a setting that is off at
  first) and to download it, over HTTPS only. An update's file is checked by size, by SHA-256 against
  the release's list and GitHub's own record, and by the version it says it is. It is held open so
  that it can't be swapped before it starts, and an older version is never installed. A signed
  copy also asks for the same signer as its own, and that its certificate wasn't revoked. Until the files are code signed, this protects
  against a damaged or swapped download, not against someone who can publish releases on the
  project's GitHub account.
- **Smart lights the user added**, on the home network only: any address that is not private or
  link-local IPv4 is refused. The keys of Hue and Nanoleaf lights are encrypted by Windows for the
  user's account and are never in the log, a settings export or a self-test report. WLED, Nanoleaf and
  Govee lights are spoken to without encryption, as their makers' local interfaces have none, so
  somebody on the same network could read or imitate that.

It writes to no lighting device until you switch that device on.

The full account, including every file, registry value and scheduled task the program writes,
is in [docs/HOW-IT-USES-RIGHTS.md](docs/HOW-IT-USES-RIGHTS.md). The release files are not yet
code-signed: see [docs/UNSIGNED-BUILDS.md](docs/UNSIGNED-BUILDS.md).

## Supported versions

Only the latest release gets security fixes. All versions so far are betas.

## Reporting a vulnerability

Please report security problems privately, not in a public issue.

Use GitHub's private vulnerability reporting: open the **Security** tab of this repository and
choose **Report a vulnerability**. Only the maintainers can see the report. If that is not
available to you, write to support@overbuiltworks.com with "Lightswitch security" in the
subject.

Please include:

- the Lightswitch version, and whether it is the installed or the portable copy;
- what an attacker can do, and what they need first (for example a standard user account on
  the same PC, a program that answers on OpenRGB's port, or a device on the home network);
- steps to reproduce, or a proof of concept.

We will acknowledge the report, keep you informed, and credit you in the release notes if you
wish. Lightswitch is maintained by one person at Overbuilt Works, so please allow reasonable
time for a fix before you publish details.

Problems in OpenRGB, PawnIO, libusb or a vendor's software belong with those projects.
