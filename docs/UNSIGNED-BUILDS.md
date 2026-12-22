# Unsigned builds

Lightswitch's files (`Lightswitch.exe`, `lsw.exe`, `lsw-sensors.exe`, `libusb-1.0.dll`, the
installer and its uninstaller) are not signed with a code-signing certificate. The project does
not have one yet.

## What that means for you

- **Windows SmartScreen warns** when you start the installer, or `Lightswitch.exe` from the
  portable zip, for the first time ("Windows protected your PC", publisher unknown). Choosing
  "More info" and then "Run anyway" starts it.
- **Some UAC prompts say "Unknown publisher".** Lightswitch shows a UAC prompt in five places
  only: the installer (also when **Update now** starts it) and uninstaller, ticking or unticking **Memory temperatures and CPU fan**
  (the prompt is for `lsw-sensors.exe`), **Restart OpenRGB** when OpenRGB runs as a service
  (the prompt is for Windows' own `cmd.exe`), **Reconnect** or **Reconnect the screen** for
  the Lian Li Universal Screen (the prompt is for Windows' own `pnputil.exe`), and **Close
  them** when a lighting program it closes runs as Windows services, or a window of it runs
  with administrator rights (the prompt is for Windows' own `cmd.exe`). The prompts of the
  installer, the uninstaller and `lsw-sensors.exe` say "Unknown publisher". The prompts for
  `cmd.exe` and `pnputil.exe` name Microsoft's own program. **Install OpenRGB** starts winget,
  which asks for its own rights. Lightswitch never asks at start-up or at sign-in. A prompt for
  `Lightswitch.exe` itself is never Lightswitch's: the tray program never asks for
  administrator rights. Decline such a prompt.
- **Update now** checks a new version's file against the checksums on the release page and GitHub's own
  record of it before using it. That shows a damaged or swapped download. It can't show that the
  release itself is genuine, which only a signature could.
- **You cannot tell from Windows that a file is the one this project built.** Download only from
  the project's Releases page, and compare the file's SHA-256 with `SHA256SUMS.txt` there
  (`Get-FileHash .\Lightswitch-<version>-Setup.exe` in PowerShell, with the version of the file
  you downloaded). The release files are built by
  the project's public GitHub Actions workflow from the tagged source, with a public log.
- Some antivirus programs are more suspicious of unsigned programs that talk to hardware. If
  one blocks the installer, check its SHA-256 as above and, if it matches, restore the file or
  report a false positive to the vendor.

## What the project intends

Data Tools for All intends to apply to SignPath Foundation for free code signing of this
open-source project, so that releases are signed by a
certificate tied to this project and built only by its public workflow. When that is in place,
the release notes will say so, and this page will say how to check a signature. The policy
those signed releases follow (who builds, reviews and approves them, and the privacy statement)
is in [CODE-SIGNING-POLICY.md](CODE-SIGNING-POLICY.md).
