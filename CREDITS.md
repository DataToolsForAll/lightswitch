# Credits

Lightswitch is free software under the GNU General Public License, version 3 or (at your
option) any later version. It stands on the work of the projects below. The licence texts of
the components shipped with the program are in `THIRD-PARTY-NOTICES.txt`.

Lightswitch is not affiliated with or endorsed by any of these projects or by the makers of the
hardware it supports.

## Code this program is based on or contains

| Project | What Lightswitch uses | Licence |
|---|---|---|
| [openrgb-wireless-strimer-plugin](https://github.com/dejaeghered/openrgb-wireless-strimer-plugin) by dejaeghered | The Lian Li SL V3 wireless receiver code (device list, RF framing and pacing, RGB upload, clock sync), adapted. That project credits lian-li-linux, SlackEight's lian-li-wireless and the SignalRGB HydroShift II plugin for the protocol. | GPL-2.0-or-later, used under GPL-3.0-or-later |
| [OpenRGB](https://gitlab.com/CalcProgrammer1/OpenRGB) | The Alienware AW3423DWF login (key table and key derivation, by Ferréol Dubois Coli) and the AW3225QF packets (after Adam Honse's controller). | GPL-2.0-or-later, used under GPL-3.0-or-later |
| [lian-li-linux](https://github.com/sgtaziz/lian-li-linux) by sgtaziz | `ext/tuz_wrapper.cpp` (changed since 0.11.0: more checks on sizes and errors). | MIT |
| [libusb](https://libusb.info) ([source](https://github.com/libusb/libusb)) | USB access for the Lian Li devices, shipped as `libusb-1.0.dll`. | LGPL-2.1-or-later |
| [tinyuz](https://github.com/sisong/tinyuz) by housisong | Compression of the lighting animations uploaded to Lian Li wireless devices. | MIT |
| [HDiffPatch](https://github.com/sisong/HDiffPatch) by housisong | Only its copy of libdivsufsort (by Yuta Mori), which tinyuz's compressor needs. | MIT |

## Data under another licence

| Project | What Lightswitch uses | Licence |
|---|---|---|
| [LibreHardwareMonitor](https://github.com/LibreHardwareMonitor/LibreHardwareMonitor) | The sensor helper's board table (`lsw-sensors/boards.inc`): which fan header and temperature input is the CPU's, and which header is the CPU's second (the pump's), for 138 board names. Derived from its `SuperIOHardware.cs` and `Identification.cs` (commit 9e2d677) by reducing the names to indexes; the file stays under the MPL-2.0, whose text is in `THIRD-PARTY-NOTICES.txt`. | MPL-2.0 |

## Protocol references

No code was copied from these. They document how the hardware or software talks.

| Project | What it documents | Licence |
|---|---|---|
| [OpenRazer](https://github.com/openrazer/openrazer) | The Razer USB report layout, its checksum, the command classes and identifiers. | GPL-2.0-or-later |
| [OpenRGB](https://gitlab.com/CalcProgrammer1/OpenRGB) | Its network protocol (the SDK documentation), which Lightswitch speaks to a running OpenRGB, and its Razer and Alienware controllers. | GPL-2.0-or-later |
| [lian-li-linux](https://github.com/sgtaziz/lian-li-linux) by sgtaziz | The Lian Li Universal Screen's LCD and LED ring commands. | MIT |
| [LibreHardwareMonitor](https://github.com/LibreHardwareMonitor/LibreHardwareMonitor) | How the sensor helper finds an ITE Super I/O chip and reads its fan tachometers: chip ids, the configuration key and exit, the environment controller's port, the tachometer registers and the RPM formula, the fan control and temperature registers, and the ISA bus mutex (its board table is listed above). | MPL-2.0 |
| [Linux's it87 driver](https://github.com/torvalds/linux/blob/master/drivers/hwmon/it87.c) | The same ITE registers, as a second source, and how the chip says what feeds each temperature input. | GPL-2.0 |
| [PawnIO.Modules](https://github.com/namazso/PawnIO.Modules) by namazso | The ioctls of the SMBus and LPC modules (`SmbusPIIX4`, `LpcIO`) the sensor helper calls. | LGPL-2.1-or-later |
| Microsoft's HID Usage Tables | The LampArray usages behind Windows Dynamic Lighting. | Public specification |

## Device support through OpenRGB

For most hardware, Lightswitch's device support is OpenRGB's work: Lightswitch drives those
devices through a running OpenRGB. The coverage figures in `docs/DEVICES.md` come from OpenRGB's
published device list. If Lightswitch is useful to you, please consider supporting
[OpenRGB](https://openrgb.org).

## Used at run time when installed, not shipped

NVIDIA NVAPI, AMD ADL (display library), the Razer Chroma SDK (part of Razer Synapse), PawnIO and
OpenRGB's PawnIO modules, MSI Afterburner, LibreHardwareMonitor, Open Hardware Monitor and
OpenRGB itself. Their interfaces are declared in this source by hand from their public
documentation or headers (NVAPI, ADL and the Chroma SDK headers are MIT licensed); none of their
files are included.

## Icons

The program and tray icons are drawn by `Lightswitch/icons/make-icons.py` in this repository. No
third-party artwork is used.
