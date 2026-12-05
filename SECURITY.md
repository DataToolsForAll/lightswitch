# Security

## How Lightswitch uses rights

The tray program (`Lightswitch.exe`) and the command-line tool (`lsw.exe`) never run with
administrator rights; started elevated, the tray program starts itself again as the user. The
one feature that needs those rights, Memory temperatures and CPU fan, is done by a separate
helper, `lsw-sensors.exe`: installed only by the installer, off by default, started by a
machine-wide scheduled task as SYSTEM once the user switches it on (one UAC prompt). Through
PawnIO it reads the DDR5 modules' temperature sensors on the SMBus and, from an ITE Super I/O
chip, the fan tachometers, the fan controls' current values and the temperature inputs; it
writes no fan control, PWM or configuration value to the chip (only the configuration key,
logical-device select, exit and register numbers that reading takes).
It does one thing that is not a reading: when the PC's Lian Li Universal Screen drops off USB,
it resets the one USB port the screen sits on (`IOCTL_USB_HUB_CYCLE_PORT`), at most 27 times in
any 24 hours. It finds that port itself in Windows' device tree, which only Windows writes: a
device Windows could not set up on the port where the screen's own USB hub was, that hub
itself when it failed, or the screen's LCD port on that hub when nothing else is on it. The hub
counts as the screen's only when the screen's LCD or LED ring is or was on it and nothing else
is on it now. Only problem codes 10 and 43 count as failed; a disabled device, or one without
its driver, is left alone. No user can name a device to it, and it never restarts a hub, a root
hub or a controller; the worst it can do is reset the port where the screen's hub or LCD was
while nothing working is on it (`lsw-sensors/screen-port.cpp`).
The helper takes no input (its command line is one of four fixed words; it reads no user
registry, environment or user-writable file), writes no files, opens no window and makes no
network connection; it publishes the readings and what the port reset did in a 192-byte block,
in a private namespace that only SYSTEM can create, which the tray program validates as
untrusted input. Before anything runs with
administrator rights, the program's file and every folder above it are checked, from their
actual permissions, to be changeable by administrators only, and it is started by the path
that check judged.

Lightswitch makes no internet connections: it connects only to OpenRGB on this PC (127.0.0.1),
and treats what it receives there as untrusted. It writes to no lighting device until you
switch that device on.

The full account, including every file, registry value and scheduled task the program writes,
is in [docs/HOW-IT-USES-RIGHTS.md](docs/HOW-IT-USES-RIGHTS.md). The release files are not yet
code-signed: see [docs/UNSIGNED-BUILDS.md](docs/UNSIGNED-BUILDS.md).

## Supported versions

Only the latest release gets security fixes. The 0.9 versions are betas.

## Reporting a vulnerability

Please report security problems privately, not in a public issue.

Use GitHub's private vulnerability reporting: open the **Security** tab of this repository and
choose **Report a vulnerability**. Only the maintainers can see the report. If that is not
available to you, write to support@datatoolsforall.com with "Lightswitch security" in the
subject.

Please include:

- the Lightswitch version, and whether it is the installed or the portable copy;
- what an attacker can do, and what they need first (for example a standard user account on
  the same PC, or a program that answers on OpenRGB's port);
- steps to reproduce, or a proof of concept.

We will acknowledge the report, keep you informed, and credit you in the release notes if you
wish. Lightswitch is maintained by one person at Data Tools for All, so please allow reasonable
time for a fix before you publish details.

Problems in OpenRGB, PawnIO, libusb or a vendor's software belong with those projects.
