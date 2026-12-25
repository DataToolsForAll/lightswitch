<#
.SYNOPSIS
Tries the installer out on this PC without installing anything: clean installs, upgrades, going
back, failures half-way, uninstalls. Needs no administrator rights and refuses to run with them.

.DESCRIPTION
installer\Lightswitch.nsi writes to Program Files, HKEY_LOCAL_MACHINE and the shortcuts' folders.
This script makes test variants of it (and of the scripts of earlier releases, read from their git
tags) in which every such place is swapped for one below a folder of the test's own and the
registry branch HKCU\Software\LightswitchInstallerTest: the real script holds nothing for
testing. A variant in which a real place is left stops the test before anything is run. The
programs the installers carry, start and close are stand-ins (tests\installer\stub.cpp) that show
nothing. Installers run silently, or, where their pages and questions are what is tried, on a
window station and desktop of the test's own that are never shown. The folder's name has a space and letters
outside this PC's code page, so every run tries such paths too.

Ends with exit code 0 when everything was as expected. The branch is deleted at the end, and the
folder too, unless -Keep is given.

.PARAMETER Toolchain
As for Build-Release.ps1: a folder holding llvm-mingw and NSIS 3 in subfolders. Leave it out when
they are on PATH.

.PARAMETER Folder
Where the test's own folder is made. Default: the temporary folder.

.PARAMETER Old
The tags of the releases to upgrade from and go back to.

.PARAMETER Only
Runs only the scenarios whose name matches this (a wildcard pattern).

.PARAMETER Keep
Keeps the test folder, to look at.

.EXAMPLE
powershell -ExecutionPolicy Bypass -File tools\Test-Installer.ps1 -Toolchain D:\buildtools
#>
param(
    [string]$Toolchain,
    [string]$Folder = $env:TEMP,
    [string[]]$Old = @('v0.9.2', 'v0.11.1'),
    [string]$Only = '*',
    [switch]$Keep
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 3

$repo = Split-Path -Parent $PSScriptRoot
$branch = 'Software\LightswitchInstallerTest'
$branchPath = "HKCU:\$branch"
$uninstallKey = "$branchPath\HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\Lightswitch"
$machineKey = "$branchPath\HKLM\SOFTWARE\Lightswitch"
$runKey = 'Software\Microsoft\Windows\CurrentVersion\Run'
$me = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if ($me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Run this without administrator rights: a mistake in it must not be able to change this PC.'
}

# (made of character codes: this file stays plain ASCII, which Windows PowerShell reads right)
$root = Join-Path ([IO.Path]::GetFullPath($Folder)) ('Lightswitch installer test ' + [char]0xE9 + [char]0x6E2C + [char]0x8A66)
$marker = Join-Path $root 'made-by-Test-Installer.txt'
$build = Join-Path $root 'build'
$room = Join-Path $root 'room'
$system = Join-Path $room 'system'
$programFiles = Join-Path $room 'Program Files'
$folderIn = Join-Path $programFiles 'Lightswitch'
$behavior = Join-Path $room 'behavior'
$logFile = Join-Path $room 'log.txt'
$programs = 'Lightswitch.exe', 'lsw.exe', 'lsw-sensors.exe'
$names = 'Lightswitch.exe', 'lsw.exe', 'lsw-sensors.exe', 'libusb-1.0.dll', 'LICENSE.txt', 'THIRD-PARTY-NOTICES.txt', 'CREDITS.md', 'README.txt'

#--------------------------------------------------------------------------------------------------
# Tools

if ($Toolchain) {
    foreach ($sub in Get-ChildItem -LiteralPath $Toolchain -Directory) {
        foreach ($candidate in @((Join-Path $sub.FullName 'bin'), $sub.FullName)) {
            if ((Test-Path -LiteralPath (Join-Path $candidate 'x86_64-w64-mingw32-clang++.exe')) -or
                (Test-Path -LiteralPath (Join-Path $candidate 'makensis.exe'))) {
                $env:PATH = $candidate + ';' + $env:PATH
                break
            }
        }
    }
}
foreach ($tool in 'x86_64-w64-mingw32-clang++', 'x86_64-w64-mingw32-windres', 'makensis', 'git') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool was not found. Put it on PATH or pass -Toolchain." }
}

function Invoke-Tool([string]$Name, [string[]]$Arguments) {
    # (tools write warnings to stderr, which must not stop the script: the exit code decides)
    $ErrorActionPreference = 'Continue'
    $output = & $Name @Arguments 2>&1 | ForEach-Object { "$_" }
    if ($LASTEXITCODE -ne 0) { throw "$Name failed ($LASTEXITCODE):`n$($output -join "`n")" }
    $output
}

# Ends what this test started and left running: programs whose file is in the test's folder
function Stop-Leftovers {
    for ($i = 0; $i -lt 20; $i++) {
        $left = @(Get-Process -ErrorAction SilentlyContinue | Where-Object {
                $path = $null
                try { $path = $_.Path } catch { $path = $null }
                $path -and $path.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase)
            })
        if (-not $left.Count) { return }
        foreach ($p in $left) { try { $p.Kill(); [void]$p.WaitForExit(2000) } catch { } }
        Start-Sleep -Milliseconds 100
    }
    throw 'Programs of the test are still running'
}

function Remove-Tree([string]$Path) {
    if (-not $Path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) { throw "Not the test's folder: $Path" }
    for ($i = 0; (Test-Path -LiteralPath $Path) -and $i -lt 40; $i++) {
        try { Remove-Item -LiteralPath $Path -Recurse -Force -ErrorAction Stop }
        catch {
            # (a program that was just being started when the leftovers were ended, or a scanner)
            Start-Sleep -Milliseconds 200
            Stop-Leftovers
        }
    }
    if (Test-Path -LiteralPath $Path) { throw "Could not delete $Path" }
}

function Remove-Branch {
    if (Test-Path -LiteralPath $branchPath) { Remove-Item -LiteralPath $branchPath -Recurse -Force }
}

#--------------------------------------------------------------------------------------------------
# Test variants of the installer

# The script with every place outside the test swapped for one of the test's own
function Convert-Script([string]$Text) {
    $Text = $Text -replace "`r?`n", "`r`n"
    $replace = [ordered]@{
        'RequestExecutionLevel admin'                       = 'RequestExecutionLevel user'
        '$PROGRAMFILES64'                                   = $programFiles
        '$PROGRAMFILES32'                                   = "$room\Program Files (x86)"
        # (Windows' tools: stand-ins that say what they are, also in their names. An antivirus program rightly
        # suspects a program that only calls itself icacls.exe or explorer.exe)
        '$SYSDIR\'                                          = "$system\stand-in-"
        '$WINDIR\'                                          = "$system\stand-in-"
        '$SYSDIR'                                           = $system
        '$WINDIR'                                           = $system
        '$SMPROGRAMS'                                       = "$room\Start menu"
        '$DESKTOP'                                          = "$room\Desktop"
        '!define MACHINE_KEY "SOFTWARE\'                    = "!define MACHINE_KEY `"$branch\HKLM\SOFTWARE\"
        '!define UNINST_KEY "Software\'                     = "!define UNINST_KEY `"$branch\HKLM\Software\"
        '!define USERS_KEY ""'                              = "!define USERS_KEY `"$branch\HKU\`""
        ' HKCU "${RUN_KEY}"'                                = " HKCU `"$branch\HKCU\`${RUN_KEY}`""
        ' HKCU "${STARTUP_KEY}"'                            = " HKCU `"$branch\HKCU\`${STARTUP_KEY}`""
        ' HKLM '                                            = ' HKCU '
        ' HKU '                                             = ' HKCU '
        '"LightswitchWindow"'                               = '"LightswitchInstallerTestWindow"'
        '"Global\LightswitchSetup"'                         = '"Local\LightswitchInstallerTestSetup"'
        # (the scenarios go by the English texts, whatever Windows speaks)
        "Function .onInit`r`n"                              = "Function .onInit`r`n  StrCpy `$LANGUAGE 1033`r`n"
        "Function un.onInit`r`n"                            = "Function un.onInit`r`n  StrCpy `$LANGUAGE 1033`r`n"
    }
    foreach ($from in $replace.Keys) { $Text = $Text.Replace($from, $replace[$from]) }
    $boxes = 0
    $lines = foreach ($line in $Text -split "`r?`n") {
        if ($line -match '^(\s*)MessageBox\s+(\S+)\s+"((?:[^"]|\$\\")*)"(?:\s+/SD\s+(ID\w+))?(?:\s+(ID\w+)\s+(\S+))?\s*$') {
            # Questions and notes go to a stand-in that answers as the test says. NSIS leaves a
            # box out of a silent run only when it has /SD.
            $boxes++
            $in = $Matches[1]
            $number = @{ IDOK = 1; IDCANCEL = 2; IDRETRY = 4 }
            $shown = '{0}  ExecWait `"{1}\msgbox.exe" {2} "{3}"` $R9' -f $in, $system, $Matches[2], $Matches[3]
            if ($Matches.ContainsKey(4) -and $Matches[4]) {
                "$in  StrCpy `$R9 $($number[$Matches[4]])"
                "$in  IfSilent +2"
            }
            $shown
            if ($Matches.ContainsKey(5) -and $Matches[5]) { "$in  IntCmp `$R9 $($number[$Matches[5]]) $($Matches[6])" }
        } elseif ($line -match 'kernel32::GetDiskFreeSpaceExW') {
            # A disk as full as the test says (the value holds the free bytes)
            $line
            '  ReadRegStr $R9 HKCU "' + $branch + '" "FreeBytes"'
            '  StrCmp $R9 "" +2'
            '  StrCpy $R8 $R9'
        } else { $line }
    }
    $Text = $lines -join "`r`n"
    # Nothing real may be left
    $code = @($Text -split "`r`n" | Where-Object { $_ -notmatch '^\s*;' })
    $real = @($code | Where-Object {
            $_ -match 'HKLM|HKU\b|HKCR|SHCTX|SHELL_CONTEXT|RequestExecutionLevel admin|^\s*MessageBox\b' -and $_ -notmatch [regex]::Escape($branch) -or
            $_ -cmatch '\$(PROGRAMFILES|COMMONFILES|SYSDIR|WINDIR|DESKTOP|SMPROGRAMS|SMSTARTUP|STARTMENU|QUICKLAUNCH|APPDATA|LOCALAPPDATA|PROFILE|DOCUMENTS|EXEDIR)' -or
            ($_ -match '\bHKCU\b' -and $_ -notmatch [regex]::Escape($branch) -and $_ -notmatch 'HKCU "\$\{(UNINST|MACHINE)_KEY\}|HKCU "\$\{USERS_KEY\}') -or
            $_ -match '"LightswitchWindow"|"Global\\'
        })
    if ($real.Count) { throw "The test variant would touch this PC:`n$($real -join "`n")" }
    if ($boxes -lt 5 -or -not $Text.Contains($programFiles) -or -not $Text.Contains('LightswitchInstallerTestWindow')) {
        throw 'The script has changed in a way this test does not follow: look at Convert-Script.'
    }
    $Text
}

# The stand-in program with a version of its own, so an installed file says where it came from
function New-Stub([string]$Version, [string]$Path) {
    $rc = Join-Path $build 'version.rc'
    $numbers = ($Version -split '\.') -join ','
    [IO.File]::WriteAllText($rc, (@"
1 VERSIONINFO FILEVERSION $numbers,0 PRODUCTVERSION $numbers,0
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904B0"
    BEGIN
      VALUE "CompanyName", "Overbuilt Works"
      VALUE "FileDescription", "Stand-in program of Lightswitch's installer test (tests/installer/stub.cpp)"
      VALUE "FileVersion", "$Version"
      VALUE "ProductName", "Lightswitch installer test"
      VALUE "ProductVersion", "$Version"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x0409, 1200
  END
END
"@ + "`r`n"))
    Push-Location -LiteralPath $build
    try {
        [void](Invoke-Tool x86_64-w64-mingw32-windres @('version.rc', 'version.o'))
        [void](Invoke-Tool x86_64-w64-mingw32-clang++ @('-O1', '-std=gnu++20', '-DUNICODE', '-D_UNICODE', '-static', '-municode', '-mwindows', '-o', 'stub.exe', 'stub.cpp', 'version.o', '-ladvapi32', '-lshell32'))
    } finally { Pop-Location }
    Move-Item -LiteralPath (Join-Path $build 'stub.exe') -Destination $Path -Force
}

function New-Setup([string]$Version, [string]$Script, [byte[]]$Padding) {
    $stage = Join-Path $build "stage-$Version"
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    New-Stub $Version (Join-Path $stage 'Lightswitch.exe')
    foreach ($name in $programs | Where-Object { $_ -ne 'Lightswitch.exe' }) {
        Copy-Item -LiteralPath (Join-Path $stage 'Lightswitch.exe') -Destination (Join-Path $stage $name)
    }
    foreach ($name in $names | Where-Object { $_ -notin $programs }) {
        [IO.File]::WriteAllText((Join-Path $stage $name), "$name of $Version")
    }
    $nsi = Join-Path $build "Lightswitch-$Version.nsi"
    [IO.File]::WriteAllText($nsi, (Convert-Script $Script), (New-Object Text.UTF8Encoding($true)))
    $setup = Join-Path $build "Setup-$Version.exe"
    [void](Invoke-Tool makensis @('/V2', '/INPUTCHARSET', 'UTF8', "/DVERSION=$Version", "/DVERSION4=$Version.0", "/DSTAGE=$stage",
            "/DSRC=$repo", "/DOUTFILE=$setup", $nsi))
}

#--------------------------------------------------------------------------------------------------
# What the scenarios are made of

$script:failed = @()
$script:checks = 0
$script:scenario = ''
function Confirm([string]$What, [bool]$Good) {
    $script:checks++
    if ($Good) { return }
    $script:failed += "$($script:scenario): $What"
    Write-Host "    NOT AS EXPECTED: $What" -ForegroundColor Red
}

function New-Room {
    Stop-Leftovers
    Remove-Tree $room
    Remove-Branch
    foreach ($d in $system, $programFiles, "$room\Program Files (x86)", "$room\Start menu", "$room\Desktop", $behavior, "$room\temp") {
        New-Item -ItemType Directory -Force -Path $d | Out-Null
    }
    foreach ($tool in 'stand-in-icacls', 'stand-in-schtasks', 'stand-in-sc', 'stand-in-explorer', 'msgbox') {
        Copy-Item -LiteralPath (Join-Path $build "stage-$new\Lightswitch.exe") -Destination (Join-Path $system "$tool.exe")
    }
    New-Item -Path "$branchPath\HKCU\$runKey" -Force | Out-Null
}

function Start-InRoom([string]$Exe, [string]$Arguments) {
    $info = New-Object Diagnostics.ProcessStartInfo($Exe, $Arguments)
    $info.UseShellExecute = $false
    $info.WorkingDirectory = $room
    $info.EnvironmentVariables['LSTEST_ROOT'] = $room
    $info.EnvironmentVariables['TEMP'] = "$room\temp"
    $info.EnvironmentVariables['TMP'] = "$room\temp"
    [Diagnostics.Process]::Start($info)
}

# Runs an installer silently and gives its exit code
function Install([string]$Version, [string]$Options = '') {
    $p = Start-InRoom (Join-Path $build "Setup-$Version.exe") ("/S $Options".Trim())
    if (-not $p.WaitForExit(90000)) { Stop-Leftovers; return 'did not end' }
    $p.ExitCode
}

# Runs the installed uninstaller silently. With -Wait as a caller that wants its exit code runs
# it (from the folder itself, which then can't go); without, as Settings > Apps does, waiting
# until its copy in the temporary folder has ended.
function Uninstall([switch]$Wait, [string]$From = $folderIn) {
    $p = Start-InRoom (Join-Path $From 'Uninstall.exe') $(if ($Wait) { "/S _?=$From" } else { '/S' })
    if (-not $p.WaitForExit(90000)) { Stop-Leftovers; return 'did not end' }
    if (-not $Wait) {
        # (on a busy PC its copy may start a while after it has ended: gone counts once it was seen, or after 10 s)
        $seen = $false
        for ($i = 0; $i -lt 400; $i++) {
            $copies = @(Get-Process -ErrorAction SilentlyContinue | Where-Object {
                    $path = $null
                    try { $path = $_.Path } catch { $path = $null }
                    $path -and $path.StartsWith("$room\temp\", [StringComparison]::OrdinalIgnoreCase)
                })
            if ($copies.Count) { $seen = $true }
            elseif ($seen -or $i -ge 100 -or -not (Test-Path -LiteralPath (Join-Path $From 'Uninstall.exe'))) { break }
            Start-Sleep -Milliseconds 100
        }
    }
    $p.ExitCode
}

function Set-Behavior([string]$Name, [string]$Text = '1') { [IO.File]::WriteAllText((Join-Path $behavior $Name), $Text) }
function Clear-Behavior { Get-ChildItem -LiteralPath $behavior | Remove-Item -Force }
function Log { if (Test-Path -LiteralPath $logFile) { @([IO.File]::ReadAllLines($logFile)) } else { @() } }
function Clear-Log { if (Test-Path -LiteralPath $logFile) { Remove-Item -LiteralPath $logFile -Force } }
function Logged([string]$Pattern) { @(Log | Where-Object { $_ -like $Pattern }).Count -gt 0 }

function Value([string]$Key, [string]$Name) {
    $k = Get-Item -LiteralPath $Key -ErrorAction SilentlyContinue
    if ($k) { $k.GetValue($Name) }
}

# A copy started from this file runs; with -Soon, or will within a few seconds
function Running([string]$Path = "$folderIn\Lightswitch.exe", [switch]$Soon) {
    for ($i = 0; $i -lt 50; $i++) {
        foreach ($p in @(Get-Process -Name 'Lightswitch' -ErrorAction SilentlyContinue)) {
            $its = $null
            try { $its = $p.Path } catch { $its = $null }
            if ($its -eq $Path) { return $true }
        }
        if (-not $Soon) { return $false }
        Start-Sleep -Milliseconds 100
    }
    $false
}
function Start-Program([string]$Path = "$folderIn\Lightswitch.exe") {
    [void](Start-InRoom $Path '')
    for ($i = 0; $i -lt 50 -and -not (Logged "*running: $Path"); $i++) { Start-Sleep -Milliseconds 100 }
    if (-not (Running $Path)) { throw 'The stand-in program did not start' }
}

# The files in the folder are those of this version, all of them, and nothing besides
function Confirm-Files([string]$Version, [string]$In = $folderIn) {
    foreach ($name in $names) {
        $file = Join-Path $In $name
        if (-not (Test-Path -LiteralPath $file)) { Confirm "$name is there" $false; continue }
        $of = if ($name -in $programs) {
            $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($file)
            "$($info.FileMajorPart).$($info.FileMinorPart).$($info.FileBuildPart)"
        }
        else { [IO.File]::ReadAllText($file) -replace '^.* of ', '' }
        Confirm "$name is the one of $Version (it is $of)" ($of -eq $Version)
    }
    Confirm 'the uninstaller is there' (Test-Path -LiteralPath (Join-Path $In 'Uninstall.exe'))
    $extra = @(Get-ChildItem -LiteralPath $In -Force | Where-Object { $_.Name -notin ($names + 'Uninstall.exe') } | ForEach-Object { $_.Name })
    Confirm "nothing else is in the folder ($($extra -join ', '))" ($extra.Count -eq 0)
}

# The installed version is this one, whole: its files and its entry
function Confirm-Installed([string]$Version, [string]$In = $folderIn) {
    Confirm-Files $Version $In
    Confirm 'the entry in Settings > Apps has this version' ((Value $uninstallKey 'DisplayVersion') -eq $Version)
    Confirm 'the entry has the folder' ((Value $uninstallKey 'InstallLocation') -eq $In)
    Confirm 'the entry has the uninstall command' ((Value $uninstallKey 'QuietUninstallString') -eq "`"$In\Uninstall.exe`" /S")
    $size = Value $uninstallKey 'EstimatedSize'
    Confirm 'the entry has the size' ($size -gt 10 -and $size -lt 10000)
}

# Nothing is left of it, but what belongs to the user
function Confirm-Gone([string]$From = $folderIn) {
    Confirm 'the folder is gone' (-not (Test-Path -LiteralPath $From))
    Confirm 'the entry in Settings > Apps is gone' (-not (Test-Path -LiteralPath $uninstallKey))
    Confirm 'nothing is left in HKLM' (-not (Test-Path -LiteralPath $machineKey))
    Confirm 'the shortcuts are gone' (@(Get-ChildItem -LiteralPath "$room\Start menu", "$room\Desktop").Count -eq 0)
    Confirm 'the helper''s task is gone' (-not (Test-Path -LiteralPath "$room\task.txt"))
    Confirm 'nothing of it runs' (@(Get-Process -Name 'Lightswitch', 'lsw-sensors' -ErrorAction SilentlyContinue | Where-Object {
                $path = $null
                try { $path = $_.Path } catch { $path = $null }
                $path -and $path.StartsWith($From + '\', [StringComparison]::OrdinalIgnoreCase) }).Count -eq 0)
}

function Shortcut([string]$Where) { Test-Path -LiteralPath "$room\$Where\Lightswitch.lnk" }
function Set-RunEntry([string]$Exe, [string]$User = 'HKCU') {
    $key = "$branchPath\$User\$runKey"
    New-Item -Path $key -Force | Out-Null
    New-ItemProperty -LiteralPath $key -Name 'Lightswitch' -Value "`"$Exe`" --autostart" -Force | Out-Null
}

# Runs an installer or uninstaller with its pages, on the test's own desktop. $Steps are the
# buttons to press, one after another, each on the page that has this text: @('text', button), or
# @('text', button, { what is looked at before it is pressed }). Gives what every page said.
function Use-Pages([string]$Line, [object[]]$Steps) {
    $saved = $env:LSTEST_ROOT, $env:TEMP, $env:TMP
    $env:LSTEST_ROOT = $room; $env:TEMP = "$room\temp"; $env:TMP = "$room\temp"
    try { [void]$desk.Start($Line, $room) } finally { $env:LSTEST_ROOT, $env:TEMP, $env:TMP = $saved }
    $said = @()
    foreach ($step in $Steps) {
        $page = ''
        for ($i = 0; $i -lt 300; $i++) {
            $page = $desk.Read()
            if ($page -like "*$($step[0])*") { break }
            Start-Sleep -Milliseconds 100
        }
        if ($page -notlike "*$($step[0])*") { Confirm "a page with '$($step[0])' (it is: $page)" $false; Stop-Leftovers; return $said }
        $said += $page
        if ($step.Count -gt 2) { & $step[2] }
        $pressed = $false
        for ($i = 0; $i -lt 100 -and -not $pressed; $i++) {
            $pressed = $desk.Press(0, $step[1])
            if (-not $pressed) { Start-Sleep -Milliseconds 100 }
        }
        Confirm "'$($step[1])' can be pressed on the page with '$($step[0])'" $pressed
        Start-Sleep -Milliseconds 200
    }
    for ($i = 0; $i -lt 200 -and $desk.Read(); $i++) { Start-Sleep -Milliseconds 100 }
    Confirm 'its window has closed' (-not $desk.Read())
    $said
}

# Holds a file open as an antivirus scan does, so it can't be replaced, until disposed
function Lock-File([string]$Path) { [IO.File]::Open($Path, 'Open', 'Read', 'Read') }

Add-Type -Path (Join-Path $repo 'tests\installer\Desk.cs')
$desk = New-Object Desk

$script:scenarios = [ordered]@{}
function Scenario([string]$Name, [scriptblock]$Body) { $script:scenarios[$Name] = $Body }

. (Join-Path $repo 'tests\installer\scenarios.ps1')

#--------------------------------------------------------------------------------------------------
# The run

if ((Test-Path -LiteralPath $root) -and -not (Test-Path -LiteralPath $marker)) { throw "Not made by this test: $root" }
New-Item -ItemType Directory -Force -Path $build | Out-Null
[IO.File]::WriteAllText($marker, 'Made by tools\Test-Installer.ps1; can be deleted.')
$new = (Get-Content -LiteralPath (Join-Path $repo 'VERSION') -Raw).Trim()
$clock = [Diagnostics.Stopwatch]::StartNew()
try {
    Stop-Leftovers
    Remove-Branch
    Copy-Item -LiteralPath (Join-Path $repo 'tests\installer\stub.cpp') -Destination $build -Force
    New-Setup $new ([IO.File]::ReadAllText((Join-Path $repo 'installer\Lightswitch.nsi')))
    $olds = @()
    foreach ($tag in $Old) {
        $text = (Invoke-Tool git @('-C', $repo, 'show', "${tag}:installer/Lightswitch.nsi")) -join "`r`n"
        New-Setup $tag.TrimStart('v') $text
        $olds += $tag.TrimStart('v')
    }
    Write-Host "Test variants of $((@($new) + $olds) -join ', ') made ($([int]$clock.Elapsed.TotalSeconds) s)"
    foreach ($name in $script:scenarios.Keys) {
        if ($name -notlike $Only) { continue }
        $script:scenario = $name
        $before = $script:failed.Count
        New-Room
        try { & $script:scenarios[$name] } catch { Confirm "it ran to its end: $_ $($_.InvocationInfo.PositionMessage)" $false }
        Write-Host ('  {0}  {1}' -f $(if ($script:failed.Count -eq $before) { 'ok    ' } else { 'FAILED' }), $name)
        if ($script:failed.Count -ne $before) { Log | ForEach-Object { Write-Host "      log: $_" } }
    }
} finally {
    Stop-Leftovers
    Remove-Branch
    $desk.Dispose()
    if (-not $Keep) { Remove-Tree $root }
}
Write-Host "$($script:checks) checks, $($script:failed.Count) not as expected ($([int]$clock.Elapsed.TotalSeconds) s)"
foreach ($f in $script:failed) { Write-Host "  $f" }
if ($script:failed.Count -or -not $script:checks) { exit 1 }
