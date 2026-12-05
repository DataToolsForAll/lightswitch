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

`out\lightswitch-tests.exe` runs the unit tests (the self-test report's filter and the checks on
the memory sensor helper's output); it prints any failure and exits with the number of them. It
touches nothing. To check the whole program without touching any device, run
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
  makes the installer and the zip from that folder as it is. The release workflow uses the two
  to sign the executables in between (see [CODE-SIGNING-POLICY.md](CODE-SIGNING-POLICY.md)).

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

The files are not signed. Signing needs a code-signing certificate, which this project does not
have yet; see [UNSIGNED-BUILDS.md](UNSIGNED-BUILDS.md).

## Continuous integration

`.github/workflows/build.yml` builds on GitHub's `windows-latest` runner with the same tools,
downloaded by pinned version and checked against their SHA-256. Pull requests get the plain
build (`Lightswitch.exe`, `lsw.exe`, `lsw-sensors.exe`, `libusb-1.0.dll`) as an artifact. Tags `v*`
also run the unit tests and make the installer and the portable zip; a second job then attaches
them and `SHA256SUMS.txt` to a draft GitHub release, created by the Actions bot, with the
version's section of `CHANGELOG.md` as its notes. The maintainer publishes the draft.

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
| `lsw/` | The command-line tool |
| `lsw-sensors/` | The sensor helper (administrator rights; reads the memory modules' temperatures and the ITE sensor chip's fans and temperatures, and resets the one USB port the Universal Screen sits on when the screen drops off USB, on a capped schedule; nothing else) |
| `common/` | HDR switching and shared Windows set-up, used by the programs. `AppIds.h` holds every name the program leaves on a PC; `PathTrust.*` is the permission check; `MemorySensors.h` the helper's output; `ScreenPortMemory.h` the helper's note of the screen's port |
| `ext/` | Third-party code, each with its own licence: libusb, tinyuz, HDiffPatch's libdivsufsort |
| `installer/` | The NSIS script, and the `README.txt` that ships with every copy |
| `build/` | The CMake toolchain file and version logic |
| `tools/` | The release script. `tools/diagnostics/` has read-only helpers for bug reports |

## Diagnostic helpers

`tools\diagnostics\` has small read-only tools: a DDC/CI probe (`ddc-probe.cpp`; the command to
build it is in its first lines), an RGB software audit (`rgb-audit.ps1`), a CPU sampler
(`cpu-sample.ps1`) and a lister of Razer kernel objects (`razer-objects.ps1`). None of them
changes anything.
