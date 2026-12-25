<#
.SYNOPSIS
Builds the program from source and makes the two release files:
  <Product>-<version>-Setup.exe     the installer (per-machine, Program Files)
  <Product>-<version>-portable.zip  the same program to unzip anywhere (without the memory
                                    sensor helper, so no memory temperatures)
  SHA256SUMS.txt                    their checksums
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
Make the installer and the zip from <BuildDir>\stage as it is (no build). Needs <BuildDir>\stage
and <BuildDir>\version-info.txt, from an earlier run with -StageOnly or from the release
workflow's artifact "lightswitch-stage-v<version>".

.PARAMETER SignDryRun
Goes through the signing without signing: checks what it needs and shows each command. Nothing
is sent anywhere, and the files stay unsigned.

.NOTES
Code signing with Azure Artifact Signing. Off unless these environment variables are set; with
only some of them set, or a file missing, the script stops before it builds anything:
  LIGHTSWITCH_SIGN_METADATA  the metadata file (JSON: Endpoint, CodeSigningAccountName,
                             CertificateProfileName). Keep it outside the repository.
  LIGHTSWITCH_SIGN_DLIB      Azure.CodeSigning.Dlib.dll (Artifact Signing Client Tools)
  LIGHTSWITCH_SIGNTOOL       signtool.exe of the Windows SDK, for the same processor as the dlib
The one who runs it must be signed in to Azure already (az login) and may sign with the profile;
this script asks for no sign-in and shows nothing of the metadata file. Signed are the three
programs, libusb-1.0.dll (another project's library, but built here from its source, and updates of
a signed portable copy check it), the uninstaller and the installer, each with a time stamp. Each is checked afterwards:
Windows has to trust its signature, and all have to have the same signer.

.EXAMPLE
powershell -ExecutionPolicy Bypass -File tools\Build-Release.ps1 -Toolchain D:\buildtools
#>
param(
    [string]$Toolchain,
    [string]$BuildDir,
    [string]$OutDir,
    [switch]$Clean,
    [switch]$StageOnly,
    [switch]$PackageOnly,
    [switch]$SignDryRun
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

# Signing: all of it checked before anything is built
$signVars = 'LIGHTSWITCH_SIGN_METADATA', 'LIGHTSWITCH_SIGN_DLIB', 'LIGHTSWITCH_SIGNTOOL'
$signUnset = @($signVars | Where-Object { -not [Environment]::GetEnvironmentVariable($_) })
$signing = $signUnset.Count -eq 0
if (-not $signing -and $signUnset.Count -lt $signVars.Count) { throw "Signing is set up in part only. Not set: $($signUnset -join ', ')" }
if ($SignDryRun -and -not $signing) { throw "-SignDryRun needs $($signVars -join ', ')" }
$env:LIGHTSWITCH_SIGN_DRYRUN = if ($SignDryRun) { '1' } else { $null }
$signFile = Join-Path $PSScriptRoot 'Sign-File.cmd'
if ($signing) {
    foreach ($var in $signVars) {
        $path = [Environment]::GetEnvironmentVariable($var)
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "${var}: there is no such file" }
        $path = (Resolve-Path -LiteralPath $path).ProviderPath
        # (cmd.exe would read these as its own)
        if ($path -match '[%"!^]') { throw "${var}: the path must not contain any of % `" ! ^" }
        [Environment]::SetEnvironmentVariable($var, $path)
    }
    $metadata = $null
    try { $metadata = Get-Content -LiteralPath $env:LIGHTSWITCH_SIGN_METADATA -Raw | ConvertFrom-Json } catch { }
    foreach ($field in 'Endpoint', 'CodeSigningAccountName', 'CertificateProfileName') {
        if (-not $metadata -or -not $metadata.PSObject.Properties[$field] -or -not $metadata.$field) {
            throw "LIGHTSWITCH_SIGN_METADATA: the file has no $field, or is no JSON"
        }
    }
    if ($metadata.Endpoint -notmatch '^https://[a-z0-9-]+\.codesigning\.azure\.net/?$') {
        throw 'LIGHTSWITCH_SIGN_METADATA: Endpoint is not an address of Azure Artifact Signing (https://<region>.codesigning.azure.net)'
    }
}

# Every signed file has to have a signature Windows trusts, with a time stamp, and all of them the same
# signer: a signed copy of the program updates only to files with its own signer's subject
# (SignedAlike in Lightswitch\UpdateFiles.cpp). Names stay out of this script and out of what it says.
$script:releaseSigner = $null
function Test-Signed([string]$File) {
    if ($SignDryRun) { return }
    $name = Split-Path -Leaf $File
    $signature = Get-AuthenticodeSignature -LiteralPath $File
    if ($signature.Status -ne 'Valid') { throw "$name was signed, but Windows says of its signature: $($signature.Status)" }
    if (-not $signature.TimeStamperCertificate) { throw "$name was signed without a time stamp" }
    $signer = [pscustomobject]@{
        Name = $signature.SignerCertificate.GetNameInfo([Security.Cryptography.X509Certificates.X509NameType]::SimpleName, $false)
        Subject = $signature.SignerCertificate.Subject
        Root = $null
        Profile = $null
    }
    # What a signed copy compares besides (see Signer in Lightswitch\UpdateFiles.hpp): the authority at the
    # top, and the number of the certificate profile, without which every new certificate is a new signer
    $chain = New-Object Security.Cryptography.X509Certificates.X509Chain
    $chain.ChainPolicy.RevocationMode = 'NoCheck'
    $chain.ChainPolicy.VerificationFlags = 'IgnoreNotTimeValid'
    [void]$chain.Build($signature.SignerCertificate)
    $signer.Root = $chain.ChainElements[$chain.ChainElements.Count - 1].Certificate.Thumbprint
    $uses = @($signature.SignerCertificate.Extensions | Where-Object { $_.Oid.Value -eq '2.5.29.37' } | ForEach-Object { $_.EnhancedKeyUsages } | ForEach-Object { $_.Value })
    if ($uses -notcontains '1.3.6.1.5.5.7.3.3') { throw "The certificate that signed $name is not for signing code" }
    $signer.Profile = @($uses | Where-Object { $_ -like '1.3.6.1.4.1.311.97.*' -and $_ -notlike '1.3.6.1.4.1.311.97.1.*' }) -join ' '
    if (-not $signer.Name) { throw "The certificate that signed $name has no name" }
    # (everybody can read a signature: a home address is not to get into one)
    if ($signer.Subject -match '(^|[,+]\s*)(STREET|PostalCode|OID\.2\.5\.4\.(9|16|17|18)|E)=') {
        throw "The certificate that signed $name holds a street address, postal code or e-mail address, which everybody could read. Make a certificate profile without it."
    }
    if (-not $script:releaseSigner) { $script:releaseSigner = $signer }
    if ($signer.Name -cne $script:releaseSigner.Name -or $signer.Subject -cne $script:releaseSigner.Subject -or
        $signer.Root -cne $script:releaseSigner.Root -or $signer.Profile -cne $script:releaseSigner.Profile) {
        throw "$name has another signer than the files before it: every file of a release needs the same one"
    }
    if (-not $signer.Profile -or $signer.Profile -match ' ') {
        throw "The certificate that signed $name has no number of a certificate profile: signed copies could never be updated"
    }
    Write-Host "Signed, valid and time-stamped: $name"
}
function Invoke-Signing([string[]]$Files) {
    foreach ($file in $Files) {
        # (one more try: the service or the time stamp server may be busy)
        for ($try = 1; ; $try++) {
            & $signFile $file | Out-Host
            if ($LASTEXITCODE -eq 0) { break }
            if ($try -eq 2) { throw "Signing $(Split-Path -Leaf $file) failed (exit code $LASTEXITCODE)" }
            Start-Sleep -Seconds 5
        }
        Test-Signed $file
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

# The library a program names, by its digest, is the one it is packed with: a signed copy loads and takes no
# other. The digest leaves the signature out (common\PeDigest.hpp), so it is the same before signing and after.
function Get-ProgramDigest([string]$File) {
    $b = [IO.File]::ReadAllBytes($File)
    $optional = [BitConverter]::ToInt32($b, 60) + 24
    $entry = $optional + $(if ([BitConverter]::ToUInt16($b, $optional) -eq 0x20B) { 112 } else { 96 }) + 32
    $end = [BitConverter]::ToInt32($b, $entry)
    if (-not $end) { $end = $b.Length }
    $hash = [Security.Cryptography.SHA256]::Create()
    $checksum = $optional + 64
    [void]$hash.TransformBlock($b, 0, $checksum, $null, 0)
    [void]$hash.TransformBlock($b, $checksum + 4, $entry - $checksum - 4, $null, 0)
    [void]$hash.TransformBlock($b, $entry + 8, $end - $entry - 8, $null, 0)
    [void]$hash.TransformFinalBlock((New-Object byte[] 8), 0, (8 - $end % 8) % 8)
    ([BitConverter]::ToString($hash.Hash) -replace '-').ToLowerInvariant()
}
function Test-Library {
    $named = [regex]::Match([Text.Encoding]::Unicode.GetString([IO.File]::ReadAllBytes((Join-Path $stage $exe))), 'libusb-1\.0\.dll=([0-9a-f]{64})')
    if (-not $named.Success) { throw "$exe doesn't name the library that belongs to it" }
    if ($named.Groups[1].Value -cne (Get-ProgramDigest (Join-Path $stage 'libusb-1.0.dll'))) { throw "libusb-1.0.dll is not the one $exe was built with" }
}
Test-Library

New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

if ($signing) {
    Invoke-Signing ($exe, $cli, $helper, 'libusb-1.0.dll' | ForEach-Object { Join-Path $stage $_ })
}

# Installer
$setup = Join-Path $OutDir "$product-$name-Setup.exe"
$defines = @("/DVERSION=$productVersion", "/DVERSION4=$fileVersion", "/DSTAGE=$stage", "/DSRC=$repo", "/DOUTFILE=$setup")
# Its first page says that the files are not signed, unless they are, with a signature Windows trusts
if ((Get-AuthenticodeSignature -LiteralPath (Join-Path $stage $exe)).Status -eq 'Valid') { $defines += '/DSIGNED=1' }
$uninstallerCopy = Join-Path $buildFull 'signed-uninstaller.exe'
if (Test-Path -LiteralPath $uninstallerCopy) { Remove-Item -LiteralPath $uninstallerCopy -Force }
if ($signing) { $defines += "/DSIGN_UNINSTALLER=$signFile", "/DUNINSTALLER_COPY=$uninstallerCopy" }
Invoke-Tool makensis (@('/V2') + $defines + (Join-Path $repo "installer\$product.nsi"))
if ($signing) {
    # (the uninstaller is signed while it is packed: a copy of it, as it went in, is checked)
    if (-not (Test-Path -LiteralPath $uninstallerCopy)) { throw 'The uninstaller was not signed' }
    Test-Signed $uninstallerCopy
    Remove-Item -LiteralPath $uninstallerCopy -Force
    Invoke-Signing $setup
}

# Portable zip: the program, the command-line tool, libusb and the documents. Not the memory
# sensor helper: it runs with administrator rights, so it belongs only in the folder the
# installer makes (one only administrators can change).
$zip = Join-Path $OutDir "$product-$name-portable.zip"
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
$portable = Get-ChildItem -LiteralPath $stage -File | Where-Object { $_.Name -ne $helper }
Compress-Archive -LiteralPath ($portable | ForEach-Object { $_.FullName }) -DestinationPath $zip

# The checksums (LF line ends, so that "sha256sum -c" reads the file too)
$sums = foreach ($file in $setup, $zip) {
    "{0}  {1}" -f (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant(), (Split-Path -Leaf $file)
}
$sumsFile = Join-Path $OutDir 'SHA256SUMS.txt'
[IO.File]::WriteAllText($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($sumsFile), (($sums -join "`n") + "`n"), [Text.Encoding]::ASCII)

Write-Host "Done:"
Write-Host "  $setup"
Write-Host "  $zip"
Write-Host "  $sumsFile"
