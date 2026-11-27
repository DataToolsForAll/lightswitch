# Changelog

## 0.9.0 (beta)

The first public release.

### What it does

- **HDR switch** in the tray: click the icon and use the switch, or middle-click the icon.
- **`lsw`, a command-line tool**: `lsw hdr on`, `off`, `toggle` and `status [-m short|long|exitcode]`
  (`hdr` may be left out). `on` and `off` exit with 1 when a display that can do HDR did not end
  up in the requested state.
- **Brightness slider for every display**: built-in screens through Windows, external
  monitors through DDC/CI (with NVIDIA's I2C route as a fallback). With HDR on, the slider sets
  the brightness of SDR content, or the backlight on monitors that allow it. When there are more
  displays than fit on screen, one slider sets them all.
- **Night light switch** on the Display page, for Windows' own Night light. It relies on an
  undocumented Windows registry format and hides itself when the format is not the known one.
- **RGB lighting in one place**, through Windows Dynamic Lighting, OpenRGB, and Lightswitch's
  own drivers for Razer devices, Lian Li Strimer Wireless and Universal Screen, and Alienware
  monitors.
  - Devices are grouped by type (motherboard, memory, graphics card, cooling, fans and strips,
    case, keyboard, mouse, mouse mat, headset, monitor, screen, other), built from what is
    found on your PC. Anything that cannot be classified is listed under Other, never dropped.
  - Every device and zone has its own switch. Nothing is controlled until you switch it on.
  - Five effects that look the same on every device: off, static colour, breathing, colour
    cycle and rainbow wave. A colour can be set for everything, for a group or for one zone;
    a saturation slider under the colour bar takes it from white to the full colour. Ten
    slots under the ten base colours keep colours of your own, the same in every colour
    editor (click an empty slot to save the current colour, right-click to replace or remove).
  - Devices that cannot be set LED by LED offer their own built-in modes instead.
  - Off means dark: the master switch turns everything that is switched on dark, and a device,
    zone or group switched off by itself goes dark too. Quitting hands every device back to
    its own software.
  - **Presets**: save the current lighting under a name and apply it from the Lighting page or
    the tray menu.
  - **Lighting setup** lists every device and zone, with LED counts, how it is connected, and
    notes; it can flash a zone so you can find it.
  - **Split a header** that chains several fans into a row per fan, each with its own switch
    and colour (Lighting setup, Split…).
  - **One controller, one path**: a motherboard controller that both OpenRGB and Windows
    Dynamic Lighting reach is driven through OpenRGB only (driving it both ways left its
    addressable headers dark).
- **Help when something is in the way**: the Lighting page names a vendor lighting program that
  may be holding a device (iCUE, Armoury Crate, MSI Center, Synapse, G HUB and others) and says
  what to do. It says when Windows Dynamic Lighting is driving a device.
- **OpenRGB without its window**: Lightswitch connects to a running OpenRGB server, or starts an
  installed OpenRGB in the background. If hardware needs OpenRGB and it is missing, the
  Lighting page offers to install it with winget.
- **Lian Li Universal Screen**: a picture, a GIF or a live stats page on its LCD. The stats page
  can show any of clock, CPU, graphics card, memory and network, in your order, in °C or °F,
  with a 12- or 24-hour clock and an optional accent colour.
- **Alienware AW2725QF**: supported when Alienware Command Center is installed, or when you copy
  its key file into the settings folder. Lightswitch ships no key.
- **Never runs with administrator rights.** The tray program refuses them (started elevated,
  it starts itself again as you). The optional Memory temperatures come from a small separate
  helper, `lsw-sensors.exe`, that only reads the memory modules' sensors; it is installed only
  by the installer, switched on and off with one UAC prompt, and started by a scheduled task.
  Before anything gets administrator rights, its file and folders are checked to be
  changeable by administrators only, from their real permissions.
- **Read-only self-test** (`Lightswitch.exe --selftest <folder>`) that writes a report you can
  attach to a device report. Every line passes through one filter that removes personal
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

