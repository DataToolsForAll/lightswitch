# Code signing policy

## Status

Lightswitch releases are **not signed yet**. Data Tools for All intends to apply to SignPath
Foundation for free code signing of this open-source project. Until then,
[UNSIGNED-BUILDS.md](UNSIGNED-BUILDS.md) explains what an unsigned download means and how to check
it against the published SHA-256 checksums.

This page is the policy the signed releases will follow. When signing starts, the release notes
will say from which version on. The policy is linked from the project's README and from every
release's notes.

<!--
  TO ADD ON APPROVAL (do not publish before SignPath Foundation has approved the project).
  Put this line at the top of the "Status" section, replace the first paragraph with "Releases
  from version X on are signed.", and add the same line to the README's "Code signing policy"
  section:

  Free code signing provided by [SignPath.io](https://about.signpath.io/), certificate by
  [SignPath Foundation](https://signpath.org/).
-->

## Team roles

| Role | Who | What the role does |
|---|---|---|
| Authors | The owner of the GitHub organization [`DataToolsForAll`](https://github.com/DataToolsForAll), [Data Tools for All](https://datatoolsforall.com) | may change the source in this repository directly |
| Reviewers | The owner of the GitHub organization [`DataToolsForAll`](https://github.com/DataToolsForAll), [Data Tools for All](https://datatoolsforall.com) | review every change from anyone else (pull requests) before it is merged |
| Approvers | The owner of the GitHub organization [`DataToolsForAll`](https://github.com/DataToolsForAll), [Data Tools for All](https://datatoolsforall.com) | approve each signing request, two per release (the executables, then the installer), by hand |

Every team member signs in to GitHub and to SignPath with multi-factor authentication.

## How releases are built

- Only by the GitHub Actions workflow in this repository,
  [`.github/workflows/build.yml`](../.github/workflows/build.yml), from the public source, on
  GitHub-hosted runners. Nothing built on a personal computer is released or signed.
- A release starts with a `v<version>` tag on a commit whose `VERSION` file holds that number; the
  workflow refuses a tag that doesn't match. Every build tool it downloads is pinned to a version
  and checked against its SHA-256, and every action it uses is pinned to a commit.
- With signing set up, the workflow sends the executables (`Lightswitch.exe`, `lsw.exe`,
  `lsw-sensors.exe`) to SignPath first, builds the installer and the portable zip from the
  signed files, then sends the installer. Each request waits until an approver has approved it.
  The workflow attaches the release files and their `SHA256SUMS.txt` to the GitHub release,
  and its log is public.
- Every executable and the installer carry the same product name ("Lightswitch") and the same
  product and file version, set in one place (`build/Version.cmake` and `build/VersionInfo.rc.in`).

What is not signed by this project: `libusb-1.0.dll` (a third-party library built from its
source in the same workflow), the uninstaller that NSIS generates inside the installer, and the
portable zip as a file (the executables inside it are signed).

## Privacy

This program will not transfer any information to other networked systems unless specifically
requested by the user or the person installing or operating it.

What was checked in the source to say so (version 0.12.0):

- **Looking for a new version** happens only when the user chooses it in the menu, or once a week
  after the user has ticked **Tell me about new versions** (off at first). It is one HTTPS request to
  api.github.com for the latest release, with the fixed name "Lightswitch" and no information about
  the user or the PC (`Lightswitch/UpdateNet.cpp`, `UpdateWatch.cpp`). **Update now** downloads the
  release's files from GitHub.
- **Smart lights** are looked for only when the user presses **Find smart lights** or **Look
  there**, and when a light the user added and switched on doesn't answer at its address any more.
  After that the program talks only to the lights the user added or is pairing, only on the home
  network: any address that is not private or link-local is refused. What is sent is questions about
  the light and its state, colors, brightness, on and off, and what pairing takes
  (`Lightswitch/lighting/net/`).
- **OpenRGB.** The program connects to an OpenRGB server on this PC, `127.0.0.1` port 6742
  (`Lightswitch/lighting/Lighting.cpp`, `OpenRGBClient.cpp`), to drive the lighting through OpenRGB;
  that connection never leaves the computer.
- **No telemetry and no crash reporting.** There is no other network connection in the program.
- **Installing OpenRGB** happens only when the user clicks the button for it and confirms a
  dialog that says what will run: Windows' package manager, `winget install --id OpenRGB.OpenRGB
  -e --source winget`, which then downloads OpenRGB itself. If winget is missing, the same
  confirmed action opens `https://openrgb.org` in the user's browser.
- **The self-test report** is written to a local file only. Sharing it is up to the user, who
  attaches it to an issue by hand; identifying details are removed from it first.
- **Sound and picture.** The effects that follow the sound or the main display work on the PC only.
  Nothing of either is kept or sent.
- The command-line tool (`lsw.exe`) and the sensor helper (`lsw-sensors.exe`) open no
  network connections at all.

OpenRGB (which Lightswitch can install with winget and talks to on this PC), PawnIO (a driver
the user installs for the sensor helper) and Windows' package manager (winget) are separate
programs with their own privacy policies.

## For maintainers: turning signing on

The workflow's signing steps do nothing until the repository **variables**
`SIGNPATH_ORGANIZATION_ID` and `SIGNPATH_PROJECT_SLUG` are both set (the other three are
optional):

| Repository variable | Value |
|---|---|
| `SIGNPATH_ORGANIZATION_ID` | the organization id from SignPath |
| `SIGNPATH_PROJECT_SLUG` | the project's slug on SignPath |
| `SIGNPATH_SIGNING_POLICY_SLUG` | optional; default `release-signing` |
| `SIGNPATH_EXECUTABLES_CONFIGURATION` | optional; artifact configuration for the executables, default `executables` |
| `SIGNPATH_INSTALLER_CONFIGURATION` | optional; artifact configuration for the installer, default `installer` |

and the repository **secret** `SIGNPATH_API_TOKEN` holds the CI user's API token (it is only
referenced in the workflow, never written into it). Both artifacts arrive at SignPath as the zip
files GitHub makes of them. Artifact configurations that match what the workflow sends; each
signed file must carry the product name "Lightswitch" and the version the workflow passes as the
parameter `version` (the number in `VERSION`, taken from the tag), so a request for any other
file or version is refused:

```xml
<!-- "executables" -->
<artifact-configuration xmlns="http://signpath.io/artifact-configuration/v1">
  <parameters>
    <parameter name="version" required="true" />
  </parameters>
  <zip-file>
    <pe-file path="Lightswitch.exe" product-name="Lightswitch" product-version="${version}">
      <authenticode-sign />
    </pe-file>
    <pe-file path="lsw.exe" product-name="Lightswitch" product-version="${version}">
      <authenticode-sign />
    </pe-file>
    <pe-file path="lsw-sensors.exe" product-name="Lightswitch" product-version="${version}">
      <authenticode-sign />
    </pe-file>
  </zip-file>
</artifact-configuration>

<!-- "installer" -->
<artifact-configuration xmlns="http://signpath.io/artifact-configuration/v1">
  <parameters>
    <parameter name="version" required="true" />
  </parameters>
  <zip-file>
    <pe-file path="Lightswitch-${version}-Setup.exe" product-name="Lightswitch" product-version="${version}">
      <authenticode-sign />
    </pe-file>
  </zip-file>
</artifact-configuration>
```

Each `path` must match exactly one file, so an extra executable in an upload makes the request
fail. The product name and version are those of the files' version resources
(`build/VersionInfo.rc.in`, `installer/Lightswitch.nsi`).

Check these against SignPath's documentation when setting the project up.
