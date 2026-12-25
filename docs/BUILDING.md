# Building Lightswitch

Lightswitch is built on Windows with CMake, Ninja and the llvm-mingw toolchain (Clang for
Windows, with its own Windows headers). You do not need Visual Studio, a Windows SDK or a
package manager. The C++ runtime is linked in, so the result is three stand-alone programs and
one DLL (libusb).

## 1. Get the tools

| Tool | Version used for 0.9.0 | Download |
|---|---|---|
| llvm-mingw, the `ucrt-x86_64` zip | 20261020 | https://github.com/mstorsjo/llvm-mingw/releases |
| CMake | 3.21 or newer (4.4.5 was used) | https://cmake.org/download/ |
| Ninja | 1.13.2 | https://github.com/ninja-build/ninja/releases |
| NSIS 3, only for the installer | 3.13 | https://nsis.sourceforge.io/Download |
| Git, optional (for the version number) | any | https://git-scm.com/ |

Unpack them into one folder, for example `D:\buildtools`, so it looks like this:

```
D:\buildtools\llvm-mingw-20261020-ucrt-x86_64\bin\x86_64-w64-mingw32-clang++.exe
D:\buildtools\cmake-4.4.5-windows-x86_64\bin\cmake.exe
D:\buildtools\ninja\ninja.exe
D:\buildtools\nsis\makensis.exe
```

The llvm-mingw zip for 20261020 has this SHA-256, as shown on its release page. Check it in
PowerShell before unpacking:

```powershell
(Get-FileHash .\llvm-mingw-20261020-ucrt-x86_64.zip -Algorithm SHA256).Hash
# FD5462B7F5D93B2FF981FCD3F9C7E427E47F3203C64EA91C27BCC444EEBD74CD
```

**The source folder and the build folder must not contain a `$` anywhere in their path.**
Ninja mangles the `$` in the path of one of libusb's files and the link fails.

## 2. Put the tools on PATH

In the PowerShell window you build in:

```powershell
$t = 'D:\buildtools'
$env:PATH = "$t\llvm-mingw-20261020-ucrt-x86_64\bin;$t\cmake-4.4.5-windows-x86_64\bin;$t\ninja;$t\nsis;$env:PATH"
```

Check that each one answers:

```powershell
x86_64-w64-mingw32-clang++ --version
cmake --version
ninja --version
makensis /VERSION
```

This only lasts for that window. Step 4 can find the tools by itself instead.

## 3. Configure and build

From the repository root:

```powershell
cmake -S . -B out -G Ninja "-DCMAKE_TOOLCHAIN_FILE=build/mingw-toolchain.cmake" "-DCMAKE_BUILD_TYPE=Release"
cmake --build out
```

The result is in `out`:

- `Lightswitch.exe`, the tray program
- `lsw.exe`, the command-line tool
- `lsw-sensors.exe`, the sensor helper (memory temperatures and CPU fan, and the reset of the
  Universal Screen's USB port): the only part that runs with administrator rights (see
  [HOW-IT-USES-RIGHTS.md](HOW-IT-USES-RIGHTS.md)). It is its own target (`lsw-sensors/`) and
  uses nothing of the tray program: only `common/PathTrust.cpp` (the permission check),
  `common/MemorySensors.h` (the layout of what it publishes) and `common/ScreenPortMemory.h`
  (its note of where the screen's port is). `lsw-sensors/screen-port.cpp` is its reset of the
  Universal Screen's USB port. Only the installer ships it.
- `libusb-1.0.dll`, needed by `Lightswitch.exe` (keep it in the same folder)

The build has no warnings. Please keep it that way.

`out\lightswitch-tests.exe` runs the unit tests; it prints any failure and exits with the number of
them. Devices, smart lights, GitHub and the sensor chips are simulated in it, in memory or on
127.0.0.1, so it reaches no real one. The tests that wait run in processes of their own;
`lightswitch-tests.exe --only <suite>` runs one of them.

After a change to `lsw-sensors/fan-*.cpp` or `superio.cpp`, also run
`lightswitch-fan-proof.exe 6000 8 30` from the build folder (up to 30 minutes). It ends the fan
processes thousands of times against a simulated chip; the last line must say `always given back (0
failed)`. It can't reach a real chip.

To check the whole program without touching any device, run
`out\Lightswitch.exe --selftest <folder>`. It only reads, and writes its report to that folder.

### The version number

CMake prints it (`-- Lightswitch version 0.9.0`) and writes it to `out\version.txt`. It comes
from the nearest git tag of the form `vMAJOR.MINOR.PATCH`, if the tagged commit has a `VERSION`
file. After a tag the number gains the commit count and hash (for example `0.9.0-3-g1a2b3c4`),
and `-dirty` when there are uncommitted changes. Without git, or without such a tag, it is the
number in the `VERSION` file.

To make a release: set `VERSION`, commit, and tag the commit `v<version>`.

## 4. Installer and portable zip

`tools\Build-Release.ps1` does everything: a fresh configure and build, then the installer and
the portable zip.

```powershell
powershell -ExecutionPolicy Bypass -File tools\Build-Release.ps1 -Toolchain D:\buildtools -Clean
```

- `-Toolchain` is the folder from step 1. The script looks in its subfolders for llvm-mingw,
  CMake, Ninja and NSIS. Leave it out when the tools are already on PATH.
- `-Clean` deletes the build folder first.
- `-BuildDir` (default `out\release`) and `-OutDir` (default `out\dist`) change where it works.
  Each build deletes `<BuildDir>\stage`, so the script refuses a build folder that is the
  repository, a folder above it, a drive root or one that holds the `-OutDir` folder, and,
  except with `-PackageOnly`, one that exists, is not empty and holds no CMake build of
  Lightswitch. It refuses before it deletes anything.
- `-StageOnly` stops after copying the files that ship to `<BuildDir>\stage`; `-PackageOnly`
  makes the installer and the zip from that folder as it is.
- `-SignDryRun` shows the commands that would sign the files, and signs nothing. Signing itself is
  off unless three environment variables are set: see
  [CODE-SIGNING-POLICY.md](CODE-SIGNING-POLICY.md#for-maintainers-signing-a-release).

The installer's version information (product version and file version) is what CMake wrote to
`<BuildDir>\version-info.txt`, the same values every executable carries.

The file names take the number in the `VERSION` file. On the commit tagged `v<that number>`,
with nothing uncommitted, they are the plain release names; on any other commit, or with
uncommitted changes, `-dev` is added (`Lightswitch-0.9.0-dev-Setup.exe`). The script works in
both cases. It also stops when `makensis` is older than 3.09 (CVE-2023-37378).

The results, in `out\dist`:

- `Lightswitch-<version>-Setup.exe`: the installer. It installs for all users under Program
  Files (one UAC prompt), upgrades in place, and has an uninstaller.
- `Lightswitch-<version>-portable.zip`: `Lightswitch.exe`, `lsw.exe`, `libusb-1.0.dll`,
  `LICENSE.txt`, `THIRD-PARTY-NOTICES.txt`, `CREDITS.md` and `README.txt`, all at the top of
  the zip. Not `lsw-sensors.exe`: the helper runs with administrator rights, so it ships only in
  the installer, whose folder only administrators can change.
- `SHA256SUMS.txt`: the checksums of both.

`README.txt` (from `installer/README.txt`) says in plain text what Lightswitch is, where the
project and its documents are, and how to remove it; the installer puts it in the install
folder too. `LICENSE.txt`, `THIRD-PARTY-NOTICES.txt` and `CREDITS.md` belong with every copy you
pass on.

To make only the installer by hand, put `Lightswitch.exe`, `lsw.exe`, `lsw-sensors.exe`,
`libusb-1.0.dll`, `LICENSE.txt` (a copy of `LICENSE`), `THIRD-PARTY-NOTICES.txt`, `CREDITS.md`
and `README.txt` (a copy of `installer/README.txt`) in `out\stage`, then run from the
repository root (with full paths: `makensis` resolves them from the script's folder):

```powershell
makensis /DVERSION=0.9.0 /DVERSION4=0.9.0.0 "/DSTAGE=$PWD\out\stage" "/DSRC=$PWD" "/DOUTFILE=$PWD\out\Lightswitch-0.9.0-Setup.exe" installer\Lightswitch.nsi
```

`installer\side.bmp` is drawn by `installer\make-side.py` (needs Pillow). `Build-Release.ps1` passes
`/DSIGNED=1` to `makensis` when the staged `Lightswitch.exe` is signed: the installer then leaves out
the note that it isn't.

**What the program's own updating relies on.** The names `Lightswitch-<version>-Setup.exe`,
`Lightswitch-<version>-portable.zip` and `SHA256SUMS.txt` are fixed, because versions from 0.12.0 on
look for them. The portable zip has to stay flat, with plain names: an updater refuses one with a
folder in it. All files have to be there before the release is made public. A release marked as
pre-release is not offered.

What you build yourself is not signed; see [UNSIGNED-BUILDS.md](UNSIGNED-BUILDS.md).

## Testing the installer

`tools\Test-Installer.ps1 -Toolchain D:\buildtools` tries the installer out without installing
anything: first installs, updates from 0.9.2 and 0.11.1, going back, files in use, a full disk, a PC
that goes off half-way, uninstalls. It makes a variant of the script whose folders and registry keys
lie in a private place, with stand-ins for the programs, needs no administrator rights and refuses to
run with them. It takes about fifteen minutes. `-Only 'uninstall*'` runs some of it.

`tests/settings-history/run.sh <work folder>` (Git Bash; the tools of step 1 and Python on PATH)
builds 0.9.2, 0.11.1 and the working tree and lets each read the settings the others wrote, on
registry files of its own.

## Continuous integration

`.github/workflows/build.yml` builds on GitHub's `windows-latest` runner with the same tools,
downloaded by pinned version and checked against their SHA-256. It first checks the texts and
translations (`python tools/lang.py check`, which needs Python 3.8 or later). Pull requests get the
plain build (`Lightswitch.exe`, `lsw.exe`, `lsw-sensors.exe`, `libusb-1.0.dll`) as an artifact. Tags
`v*` also run the unit tests and make the installer and the portable zip; a second job then attaches
them and `SHA256SUMS.txt` to a draft GitHub release, created by the Actions bot, with the version's
section of `CHANGELOG.md` as its notes. The programs alone are kept as the artifact
`lightswitch-stage-v<version>`, for signing. The maintainer publishes the draft.

## Building on Linux

The same commands work with llvm-mingw for Linux. `build/mingw-toolchain.cmake` uses the
standard `x86_64-w64-mingw32-*` tool names and adds a small header shim
(`build/mingw-compat`) for case-sensitive file systems. The installer needs NSIS's `makensis`,
which is also available for Linux; `Build-Release.ps1` itself is written for Windows PowerShell.

## The icons

The icons in `Lightswitch/icons` are generated by `make-icons.py` (Python 3 with Pillow:
`python make-icons.py` in that folder). The `.ico` files are committed, so you only need this to
change them.

## Layout of the source

| Folder | What |
|---|---|
| `Lightswitch/` | The tray program: tray icon, flyout, brightness, settings, autostart, presets, self-test |
| `Lightswitch/lighting/` | The lighting engine and its drivers (OpenRGB client, Razer, Lian Li, Alienware, Windows Dynamic Lighting) and the Universal Screen's stats page |
| `Lightswitch/lighting/net/` | Smart lights: finding, pairing and driving WLED, Philips Hue, Nanoleaf and Govee lights |
| `Lightswitch/lang/` | The translations, one text file for each language. `tools/lang-pack.cpp` packs them into the program during the build |
| `lsw/` | The command-line tool |
| `lsw-sensors/` | The sensor helper (administrator rights; reads the memory modules' temperatures and the ITE or Nuvoton sensor chip's fans and temperatures, resets the one USB port the Universal Screen sits on when the screen drops off USB, on a capped schedule, and holds fan control, which is locked) |
| `common/` | HDR switching and shared Windows set-up, used by the programs. `AppIds.h` holds every name the program leaves on a PC; `PathTrust.*` is the permission check; `MemorySensors.h` the helper's output; `ScreenPortMemory.h` the helper's note of the screen's port; `RemoteControl.h` what `lsw` can ask of the tray program |
| `tests/` | The unit tests, their simulated devices, the fan control proof and the tests of the installer and the settings |
| `ext/` | Third-party code, each with its own licence: libusb, tinyuz, HDiffPatch's libdivsufsort |
| `installer/` | The NSIS script, and the `README.txt` that ships with every copy |
| `build/` | The CMake toolchain file and version logic |
| `tools/` | The release script, the installer's test, and the translations' tools. `tools/diagnostics/` has read-only helpers for bug reports |

## Diagnostic helpers

`tools\diagnostics\` has small read-only tools: a DDC/CI probe (`ddc-probe.cpp`; the command to
build it is in its first lines), an RGB software audit (`rgb-audit.ps1`), a CPU sampler
(`cpu-sample.ps1`) and a lister of Razer kernel objects (`razer-objects.ps1`). None of them
changes anything. `smart-lights-sim.py` is a simulated WLED, Hue, Nanoleaf and Govee light, for
working on smart lights without the real ones.
