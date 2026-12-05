<#
    RGB audit (read-only)

    Collects what RGB software, services, drivers and devices are on this PC, so
    conflicting lighting software can be identified. It does NOT change anything.

    Run: right-click this file -> "Run with PowerShell".
    (Running from an elevated PowerShell gives a few more details, but isn't required.)

    Output: rgb-audit.txt next to this script.
    Read rgb-audit.txt before sharing it: it can contain your PC and account names, your
    devices' serial numbers (in the USB ids) and every program that starts with Windows.
#>

$ErrorActionPreference = 'SilentlyContinue'
$out = Join-Path $PSScriptRoot 'rgb-audit.txt'
$lines = New-Object System.Collections.Generic.List[string]
Write-Host 'RGB audit - read-only, takes about a minute...'
function Section($title) {
    if ($lines.Count -gt 0) { $lines | Out-File -FilePath $out -Encoding UTF8 }
    Write-Host "Checking: $title ..."
    $lines.Add(''); $lines.Add("===== $title =====")
}
function Add($text) { $lines.Add([string]$text) }

$pattern = 'GIGABYTE|Gigabyte|GCC|AORUS|RGB|Fusion|\bENE\b|\bITE\b|Lian ?Li|LIAN LI|L-Connect|LConnect|OpenRGB|SignalRGB|Razer|RAZER|Synapse|Chroma|iCUE|Corsair|CORSAIR|Armoury|ASUS|Aura|\bMSI\b|Mystic|NZXT|G\.?SKILL|G\.?Skill|Trident|ARCTIC|Arctic|PawnIO|WinRing|inpout|GLCKIO|GVCI|gdrv|AsIO|MsIo|IOMap|Polychromatic|EasyTune|AppCenter|Lighting'

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
Add "RGB audit - $(Get-Date -Format 'yyyy-MM-dd HH:mm')"
$os = Get-CimInstance Win32_OperatingSystem
Add "Windows: $($os.Caption) build $($os.BuildNumber)   Admin: $isAdmin"
$bb = Get-CimInstance Win32_BaseBoard
$bios = Get-CimInstance Win32_BIOS
Add "Motherboard: $($bb.Manufacturer) $($bb.Product)   BIOS: $($bios.SMBIOSBIOSVersion) ($($bios.ReleaseDate))"

Section 'Installed programs (matching RGB vendors)'
$uninstallKeys = @(
    'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*',
    'HKLM:\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*',
    'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*')
Get-ItemProperty $uninstallKeys | Where-Object { $_.DisplayName -and (($_.DisplayName + ' ' + $_.Publisher) -cmatch $pattern) } |
    Sort-Object DisplayName -Unique | ForEach-Object {
        Add ("{0} | {1} | {2} | {3}" -f $_.DisplayName, $_.DisplayVersion, $_.Publisher, $_.InstallLocation)
    }
Get-AppxPackage | Where-Object { ($_.Name + ' ' + $_.Publisher) -cmatch $pattern } | ForEach-Object {
    Add ("[Store app] {0} {1}" -f $_.Name, $_.Version)
}

Section 'Services (matching)'
Get-CimInstance Win32_Service | Where-Object { ($_.Name + ' ' + $_.DisplayName + ' ' + $_.PathName) -cmatch $pattern } |
    Sort-Object Name | ForEach-Object {
        Add ("{0} | {1} | {2} | {3} | {4}" -f $_.Name, $_.DisplayName, $_.State, $_.StartMode, $_.PathName)
    }

Section 'Kernel drivers (matching)'
Get-CimInstance Win32_SystemDriver | Where-Object { ($_.Name + ' ' + $_.DisplayName + ' ' + $_.PathName) -cmatch $pattern } |
    Sort-Object Name | ForEach-Object {
        Add ("{0} | {1} | {2} | {3} | {4}" -f $_.Name, $_.DisplayName, $_.State, $_.StartMode, $_.PathName)
    }

Section 'Driver packages (pnputil, matching)'
$pnp = & pnputil.exe /enum-drivers 2>$null
if ($pnp) {
    $block = @()
    foreach ($l in $pnp + '') {
        if ($l.Trim() -eq '') {
            $text = $block -join ' | '
            if ($text -cmatch $pattern) { Add $text }
            $block = @()
        } else { $block += $l.Trim() }
    }
} else { Add '(pnputil unavailable)' }

Section 'Running processes (matching)'
Get-CimInstance Win32_Process | Where-Object { ($_.Name + ' ' + $_.ExecutablePath) -cmatch $pattern } |
    Sort-Object Name | ForEach-Object { Add ("{0} (pid {1}) | {2}" -f $_.Name, $_.ProcessId, $_.ExecutablePath) }

Section 'Scheduled tasks (matching)'
Get-ScheduledTask | Where-Object { ($_.TaskName + ' ' + $_.TaskPath + ' ' + (($_.Actions | ForEach-Object { $_.Execute }) -join ' ')) -cmatch $pattern } |
    ForEach-Object { Add ("{0}{1} | {2} | {3}" -f $_.TaskPath, $_.TaskName, $_.State, (($_.Actions | ForEach-Object { $_.Execute + ' ' + $_.Arguments }) -join '; ')) }

Section 'Startup entries'
foreach ($k in 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run', 'HKLM:\Software\Microsoft\Windows\CurrentVersion\Run', 'HKLM:\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Run') {
    $p = Get-ItemProperty $k
    if ($p) { $p.PSObject.Properties | Where-Object { $_.Name -notlike 'PS*' } | ForEach-Object { Add ("{0} | {1} = {2}" -f $k, $_.Name, $_.Value) } }
}
foreach ($d in [Environment]::GetFolderPath('Startup'), [Environment]::GetFolderPath('CommonStartup')) {
    Get-ChildItem $d | ForEach-Object { Add ("Startup folder: {0}" -f $_.FullName) }
}

Section 'USB / HID devices of interest'
# 048D = ITE (Gigabyte RGB Fusion), 0416/1A86/1CBE/0CF2 = Lian Li, 1532 = Razer, 1044 = Gigabyte
Get-PnpDevice -PresentOnly | Where-Object {
    $_.InstanceId -match 'VID_(048D|0416|1A86|1CBE|0CF2|1532|1044)' -or $_.FriendlyName -cmatch $pattern
} | Sort-Object InstanceId | ForEach-Object {
    $drv = (Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName 'DEVPKEY_Device_DriverInfPath').Data
    $svc = (Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName 'DEVPKEY_Device_Service').Data
    Add ("{0} | {1} | {2} | {3} | inf={4} svc={5}" -f $_.Status, $_.Class, $_.FriendlyName, $_.InstanceId, $drv, $svc)
}

Section 'Windows Dynamic Lighting'
Get-ItemProperty 'HKCU:\Software\Microsoft\Lighting' | Format-List | Out-String -Stream | Where-Object { $_.Trim() } | ForEach-Object { Add $_ }

Section 'OpenRGB'
$orgbDir = Join-Path $env:APPDATA 'OpenRGB'
Add "Config folder: $orgbDir exists=$(Test-Path $orgbDir)"
if (Test-Path "$orgbDir\OpenRGB.json") {
    $cfg = Get-Content "$orgbDir\OpenRGB.json" -Raw
    Add "OpenRGB.json (first 3000 chars):"
    Add ($cfg.Substring(0, [Math]::Min(3000, $cfg.Length)))
}
$listen = Get-NetTCPConnection -State Listen -LocalPort 6742
Add "SDK server listening on 6742: $([bool]$listen)"
Get-ChildItem "$orgbDir\logs" | Sort-Object LastWriteTime -Descending | Select-Object -First 1 | ForEach-Object {
    Add "Latest log: $($_.FullName)"
    Get-Content $_.FullName -Tail 150 | ForEach-Object { Add "  $_" }
}

Section 'Razer Chroma SDK'
foreach ($f in "$env:WINDIR\System32\RzChromaSDK64.dll", "$env:ProgramFiles\Razer Chroma SDK\bin\RzChromaSDK64.dll", "${env:ProgramFiles(x86)}\Razer Chroma SDK\bin\RzChromaSDK64.dll") {
    if (Test-Path $f) { Add ("Found {0} ({1})" -f $f, (Get-Item $f).VersionInfo.FileVersion) }
}

Section 'Lian Li'
Get-ChildItem "$env:APPDATA\L-Connect-3", "$env:LOCALAPPDATA\L-Connect-3", "$env:ProgramData\Lian-Li" -Directory | ForEach-Object { Add "Folder: $($_.FullName)" }

$lines | Out-File -FilePath $out -Encoding UTF8
Write-Host "Done. Report written to $out"
Write-Host 'Nothing was changed on your PC. You can close this window.'
Start-Sleep -Seconds 4
