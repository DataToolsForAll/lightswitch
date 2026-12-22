<#
.SYNOPSIS
Builds the program from source and makes the two release files:
  <Product>-<version>-Setup.exe     the installer (per-machine, Program Files)
  <Product>-<version>-portable.zip  the same program to unzip anywhere (without the memory
                                    sensor helper, so no memory temperatures)
Both carry the licence, the third-party notices, the credits and a short README.txt that
points to the project.

<version> is the VERSION file's number. When the tree is not exactly on the tag v<VERSION>, or
has uncommitted changes, "-dev" is added to the file names (the programs' own version resources
keep the number).

.PARAMETER Toolchain
A folder holding the build tools in subfolders, as unpacked from their downloads: llvm-mingw
(llvm-mingw-*-ucrt-x86_64), CMake (cmake-*), Ninja (ninja*) and NSIS 3 (nsis*). Leave it out
when the tools are already on PATH.

.PARAMETER BuildDir
Where to build. Default: out\release in the repository. Made fresh with -Clean. Refused when it
is the repository, a folder above it, a drive root or a folder that holds OutDir, and, unless
-PackageOnly, when it exists, is not empty and holds no CMake build of this project.

.PARAMETER OutDir
Where the release files go. Default: out\dist in the repository.

.PARAMETER StageOnly
Build and copy the files that ship into <BuildDir>\stage, then stop. For a signed release: the
executables in the stage folder are signed next, then -PackageOnly makes the installer and the
zip from them.

.PARAMETER PackageOnly
Make the installer and the zip from <BuildDir>\stage as it is (no build). Needs a build in
BuildDir made by an earlier run with -StageOnly.

.EXAMPLE
powershell -ExecutionPolicy Bypass -File tools\Build-Release.ps1 -Toolchain D:\buildtools
#>
param(
    [string]$Toolchain,
    [string]$BuildDir,
    [string]$OutDir,
    [switch]$Clean,
    [switch]$StageOnly,
    [switch]$PackageOnly
)
if ($StageOnly -and $PackageOnly) { throw '-StageOnly and -PackageOnly exclude each other' }

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 3

$product = 'Lightswitch'
$exe = 'Lightswitch.exe'
$cli = 'lsw.exe'
$helper = 'lsw-sensors.exe'

$repo = Split-Path -Parent $PSScriptRoot
if (-not $BuildDir) { $BuildDir = Join-Path $repo 'out\release' }
if (-not $OutDir) { $OutDir = Join-Path $repo 'out\dist' }

# The build folder is deleted with -Clean, and its stage folder on every build. Made full as
# Remove-Item makes it (against PowerShell's location), it must not be the repository, a folder
# above it, a drive root or a folder that holds the release files; and a build deletes in it
# only when it is new, empty or holds a CMake build of this project.
$buildFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($BuildDir).TrimEnd('\')
$repoFull = (Resolve-Path -LiteralPath $repo).ProviderPath.TrimEnd('\')
$outFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir).TrimEnd('\')
$buildRoot = [IO.Path]::GetPathRoot($buildFull + '\').TrimEnd('\')
function Test-Within([string]$Inner, [string]$Outer) {
    $Inner -ieq $Outer -or $Inner.StartsWith($Outer + '\', [StringComparison]::OrdinalIgnoreCase)
}
if (-not $buildRoot -or $buildFull -ieq $buildRoot -or (Test-Within $repoFull $buildFull) -or (Test-Within $outFull $buildFull)) {
    throw "Not a build folder: $buildFull is the repository, a folder above it, a drive root or holds the release folder ($outFull)."
}
if (-not $PackageOnly -and (Test-Path -LiteralPath $buildFull)) {
    $cache = Join-Path $buildFull 'CMakeCache.txt'
    $empty = -not (Get-ChildItem -LiteralPath $buildFull -Force | Select-Object -First 1)
    $ours = (Test-Path -LiteralPath $cache -PathType Leaf) -and
        (Select-String -LiteralPath $cache -Pattern ('^CMAKE_PROJECT_NAME:STATIC=' + [regex]::Escape($product) + '$') -Quiet)
    if (-not $empty -and -not $ours) {
        throw "Not a build folder: $buildFull holds no CMake build of $product. Choose a new or empty folder, or delete it yourself."
    }
}

function Invoke-Tool {
    param([string]$Name, [string[]]$Arguments)
    & $Name @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Name failed (exit code $LASTEXITCODE)" }
}

# The tools: from -Toolchain's subfolders, else from PATH
if ($Toolchain) {
    if (-not (Test-Path -LiteralPath $Toolchain -PathType Container)) { throw "No such folder: $Toolchain" }
    $found = @()
    foreach ($folder in Get-ChildItem -LiteralPath $Toolchain -Directory) {
        foreach ($candidate in @((Join-Path $folder.FullName 'bin'), $folder.FullName)) {
            if ((Test-Path -LiteralPath (Join-Path $candidate 'x86_64-w64-mingw32-clang++.exe')) -or
                (Test-Path -LiteralPath (Join-Path $candidate 'cmake.exe')) -or
                (Test-Path -LiteralPath (Join-Path $candidate 'ninja.exe')) -or
                (Test-Path -LiteralPath (Join-Path $candidate 'makensis.exe'))) {
                $found += $candidate
                break
            }
        }
    }
    $env:PATH = ($found -join ';') + ';' + $env:PATH
}
foreach ($tool in 'x86_64-w64-mingw32-clang++', 'cmake', 'ninja', 'makensis') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        throw "$tool was not found. Put it on PATH or pass -Toolchain with the folder that holds it."
    }
}
# NSIS before 3.09 makes an uninstaller whose temporary folder users can write to (CVE-2023-37378)
$nsisVersion = (& makensis /VERSION | Out-String).Trim()
if ($nsisVersion -notmatch '^v?(\d+)\.(\d+)') { throw "Could not read the NSIS version ('$nsisVersion')" }
if ([int]$Matches[1] -lt 3 -or ([int]$Matches[1] -eq 3 -and [int]$Matches[2] -lt 9)) {
    throw "NSIS $nsisVersion is too old: 3.09 or newer is needed (CVE-2023-37378)"
}
if ($repo.Contains('$') -or $BuildDir.Contains('$')) {
    throw 'The repository and build folder paths must not contain "$" (Ninja mangles it).'
}

# Build
if (-not $PackageOnly) {
    if ($Clean -and (Test-Path -LiteralPath $BuildDir)) { Remove-Item -LiteralPath $BuildDir -Recurse -Force }
    $toolchainFile = Join-Path $repo 'build\mingw-toolchain.cmake'
    Invoke-Tool cmake @('-S', $repo, '-B', $BuildDir, '-G', 'Ninja', "-DCMAKE_TOOLCHAIN_FILE=$toolchainFile", '-DCMAKE_BUILD_TYPE=Release')
    Invoke-Tool cmake @('--build', $BuildDir, '-j', [string][Environment]::ProcessorCount)
}

# The file names: the VERSION file's number, plus "-dev" unless this is exactly the commit
# tagged v<number> with nothing uncommitted.
$version = (Get-Content -LiteralPath (Join-Path $repo 'VERSION') -Raw).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw "Unexpected version '$version' in VERSION" }
# The installer's own version information: the same product and file version the executables
# carry, as CMake worked them out (build\Version.cmake writes them to version-info.txt)
$versionInfo = Join-Path $BuildDir 'version-info.txt'
if (-not (Test-Path -LiteralPath $versionInfo)) { throw "No $versionInfo; build first" }
$productVersion = $null
$fileVersion = $null
foreach ($line in Get-Content -LiteralPath $versionInfo) {
    if ($line -match '^ProductVersion=(.+)$') { $productVersion = $Matches[1].Trim() }
    if ($line -match '^FileVersion=(\d+\.\d+\.\d+\.\d+)$') { $fileVersion = $Matches[1] }
}
if (-not $productVersion -or -not $fileVersion) { throw "Could not read the versions from $versionInfo" }
$release = $false
if ((Get-Command git -ErrorAction SilentlyContinue) -and (Test-Path -LiteralPath (Join-Path $repo '.git'))) {
    # (git may write line-ending notes to stderr, which must not stop the script)
    $saved = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $tags = @(& git -C $repo tag --points-at HEAD 2>$null)
    $tagsOk = $LASTEXITCODE -eq 0
    $dirty = @(& git -C $repo status --porcelain 2>$null)
    $statusOk = $LASTEXITCODE -eq 0
    $ErrorActionPreference = $saved
    $release = $tagsOk -and $statusOk -and ($tags -contains "v$version") -and ($dirty.Count -eq 0)
}
$name = if ($release) { $version } else { "$version-dev" }
Write-Host "$product $name"

# Stage the files that ship
$stage = Join-Path $BuildDir 'stage'
if ($PackageOnly) {
    foreach ($file in $exe, $cli, $helper, 'libusb-1.0.dll', 'LICENSE.txt', 'README.txt') {
        if (-not (Test-Path -LiteralPath (Join-Path $stage $file))) { throw "$file is missing from $stage (run -StageOnly first)" }
    }
} else {
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
    New-Item -ItemType Directory -Path $stage | Out-Null
    foreach ($file in $exe, $cli, $helper, 'libusb-1.0.dll') {
        Copy-Item -LiteralPath (Join-Path $BuildDir $file) -Destination $stage
    }
    Copy-Item -LiteralPath (Join-Path $repo 'LICENSE') -Destination (Join-Path $stage 'LICENSE.txt')
    foreach ($file in 'THIRD-PARTY-NOTICES.txt', 'CREDITS.md') {
        Copy-Item -LiteralPath (Join-Path $repo $file) -Destination $stage
    }
    # A plain text that says what this is and where the project and its documents are (the
    # repository's README.md would have links and pictures that lead nowhere next to the files)
    Copy-Item -LiteralPath (Join-Path $repo 'installer\README.txt') -Destination $stage
}
if ($StageOnly) {
    Write-Host "Staged in $stage"
    return
}

New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

# Installer
$setup = Join-Path $OutDir "$product-$name-Setup.exe"
$defines = @("/DVERSION=$productVersion", "/DVERSION4=$fileVersion", "/DSTAGE=$stage", "/DSRC=$repo", "/DOUTFILE=$setup")
# Its first page says that the files are not signed, unless they are, with a signature Windows trusts
if ((Get-AuthenticodeSignature -LiteralPath (Join-Path $stage $exe)).Status -eq 'Valid') { $defines += '/DSIGNED=1' }
Invoke-Tool makensis (@('/V2') + $defines + (Join-Path $repo "installer\$product.nsi"))

# Portable zip: the program, the command-line tool, libusb and the documents. Not the memory
# sensor helper: it runs with administrator rights, so it belongs only in the folder the
# installer makes (one only administrators can change).
$zip = Join-Path $OutDir "$product-$name-portable.zip"
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
$portable = Get-ChildItem -LiteralPath $stage -File | Where-Object { $_.Name -ne $helper }
Compress-Archive -LiteralPath ($portable | ForEach-Object { $_.FullName }) -DestinationPath $zip

Write-Host "Done:"
Write-Host "  $setup"
Write-Host "  $zip"
