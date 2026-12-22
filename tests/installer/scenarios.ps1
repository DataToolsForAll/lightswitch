# What tools/Test-Installer.ps1 tries, one scenario after another, each in an empty room. The
# words they are made of (Install, Confirm, ...) are defined there; $new is the version in VERSION
# and $olds are the earlier releases.

# The account the test's user has in HKEY_USERS
$account = 'HKU\S-1-5-21-1-2-3-1000'

Scenario 'clean install' {
    Confirm 'exit code 0' ((Install $new) -eq 0)
    Confirm-Installed $new
    Confirm 'a Start menu shortcut' (Shortcut 'Start menu')
    Confirm 'no desktop shortcut' (-not (Shortcut 'Desktop'))
    Confirm 'a silent install starts nothing' (-not (Running))
    Confirm 'the helper is not switched on' (-not (Logged 'lsw-sensors*'))
    Confirm 'the folder''s access list is set' ((Logged 'icacls.exe *Program Files\Lightswitch" /setowner*') -and (Logged 'icacls.exe *Program Files\Lightswitch" /inheritance:r*'))
    Confirm 'no sign-in entry is made' ($null -eq (Value "$branchPath\HKCU\$runKey" 'Lightswitch'))
    Confirm 'nothing is asked' (-not (Logged 'msgbox*'))
}

Scenario 'clean install with options' {
    Confirm 'exit code 0' ((Install $new '/NOSTARTMENU /DESKTOP') -eq 0)
    Confirm-Installed $new
    Confirm 'no Start menu shortcut' (-not (Shortcut 'Start menu'))
    Confirm 'a desktop shortcut' (Shortcut 'Desktop')
}

Scenario 'another folder in Program Files, with spaces and other letters' {
    $other = Join-Path $programFiles ('My lights ' + [char]0x5149 + ' & more')
    Confirm 'exit code 0' ((Install $new "/D=$other") -eq 0)
    Confirm-Installed $new $other
    Confirm 'an upgrade stays there' ((Install $new) -eq 0)
    Confirm-Installed $new $other
    Confirm 'no second folder' (-not (Test-Path -LiteralPath $folderIn))
    [void](Uninstall -From $other)
    Confirm-Gone $other
}

Scenario 'folders it refuses' {
    Confirm 'outside Program Files: 2' ((Install $new "/D=$room\elsewhere") -eq 2)
    Confirm 'nothing made there' (-not (Test-Path -LiteralPath "$room\elsewhere"))
    Confirm 'deeper in Program Files: 2' ((Install $new "/D=$programFiles\a\b") -eq 2)
    New-Item -ItemType Directory -Path "$programFiles\Other product" | Out-Null
    Confirm 'another product''s folder: 2' ((Install $new "/D=$programFiles\Other product") -eq 2)
    Confirm 'nothing put there' (@(Get-ChildItem -LiteralPath "$programFiles\Other product").Count -eq 0)
    Confirm 'nothing registered' (-not (Test-Path -LiteralPath $uninstallKey))
}

foreach ($o in 0, 1) {
    Scenario "upgrade from an earlier release ($($Old[$o]))" ({
        $was = $olds[$o]
        Confirm 'the old one installs' ((Install $was) -eq 0)
        Confirm-Installed $was
        [void](Start-InRoom "$folderIn\lsw-sensors.exe" 'install').WaitForExit(5000)
        Set-RunEntry "$folderIn\Lightswitch.exe"
        Start-Program
        Clear-Log
        Confirm 'exit code 0' ((Install $new) -eq 0)
        Confirm-Installed $new
        Confirm 'the running copy was asked to quit' (Logged 'Lightswitch.exe: asked to quit')
        Confirm 'it runs again' (Running -Soon)
        Confirm 'through Explorer' (Logged 'explorer.exe *')
        Confirm 'the helper was taken away and put back' ((Logged 'lsw-sensors.exe uninstall') -and (Logged 'lsw-sensors.exe install'))
        Confirm 'the helper is on' ((Value $machineKey 'MemorySensors') -eq 1 -and (Test-Path -LiteralPath "$room\task.txt"))
        Confirm 'the sign-in entry stays' ((Value "$branchPath\HKCU\$runKey" 'Lightswitch') -like '*Lightswitch.exe*')
        Confirm 'nothing is asked' (-not (Logged 'msgbox*'))
        [void](Uninstall)
        Confirm-Gone
    }.GetNewClosure())
}

Scenario 'going back to the last release, and forward again' {
    $was = $olds[-1]
    Confirm 'new installed' ((Install $new) -eq 0)
    [void](Start-InRoom "$folderIn\lsw-sensors.exe" 'install').WaitForExit(5000)
    Start-Program
    Confirm 'back: 0' ((Install $was) -eq 0)
    Confirm-Installed $was
    Confirm 'the old one runs' (Running -Soon)
    Confirm 'the helper is on' ((Value $machineKey 'MemorySensors') -eq 1 -and (Test-Path -LiteralPath "$room\task.txt"))
    Confirm 'forward: 0' ((Install $new) -eq 0)
    Confirm-Installed $new
    Confirm 'the new one runs' (Running -Soon)
    Confirm 'the helper is still on' ((Value $machineKey 'MemorySensors') -eq 1 -and (Test-Path -LiteralPath "$room\task.txt"))
    Confirm 'back once more: 0' ((Install $was) -eq 0)
    [void](Uninstall)
    Confirm-Gone
}

Scenario 'the same version again' {
    [void](Install $new)
    Confirm 'exit code 0' ((Install $new) -eq 0)
    Confirm-Installed $new
    Confirm 'nothing is started that did not run' (-not (Running))
}

Scenario 'the shortcuts stay as the user has them' {
    [void](Install $olds[-1] '/DESKTOP')
    Remove-Item -LiteralPath "$room\Start menu\Lightswitch.lnk"
    Confirm 'exit code 0' ((Install $new) -eq 0)
    Confirm 'a Start menu shortcut taken away does not come back' (-not (Shortcut 'Start menu'))
    Confirm 'the desktop shortcut stays' (Shortcut 'Desktop')
    Confirm 'asked for, it comes' ((Install $new '/STARTMENU') -eq 0 -and (Shortcut 'Start menu'))
    Confirm 'not wanted, it goes' ((Install $new '/NOSTARTMENU') -eq 0 -and -not (Shortcut 'Start menu'))
}

Scenario 'a running copy that takes its time' {
    [void](Install $olds[-1])
    Set-Behavior 'program-slow'
    Start-Program
    Confirm 'exit code 0' ((Install $new) -eq 0)
    Confirm-Installed $new
    Confirm 'it runs again' (Running -Soon)
}

Scenario 'a running copy that does not close' {
    [void](Install $olds[-1])
    [void](Start-InRoom "$folderIn\lsw-sensors.exe" 'install').WaitForExit(5000)
    Set-Behavior 'program-stays'
    Start-Program
    Clear-Log
    Confirm 'exit code 5' ((Install $new) -eq 5)
    Confirm-Installed $olds[-1]
    Confirm 'it still runs' (Running)
    Confirm 'the helper was left alone' (-not (Logged 'lsw-sensors*') -and (Value $machineKey 'MemorySensors') -eq 1)
    Clear-Behavior
    Confirm 'then it works' ((Install $new) -eq 0)
    Confirm-Installed $new
}

foreach ($held in 'Lightswitch.exe', 'lsw.exe', 'libusb-1.0.dll', 'README.txt', 'Uninstall.exe') {
    Scenario "a file in use: $held" ({
        [void](Install $olds[-1])
        [void](Start-InRoom "$folderIn\lsw-sensors.exe" 'install').WaitForExit(5000)
        Start-Program
        # (the program's own file is held by its running copy too: the scan holds it afterwards)
        $scan = Lock-File "$folderIn\$held"
        Clear-Log
        try { $code = Install $new } finally { $scan.Dispose() }
        Confirm "exit code 8 (it is $code)" ($code -eq 8 -or ($held -eq 'Lightswitch.exe' -and $code -eq 5))
        Confirm-Installed $olds[-1]
        Confirm 'the old copy runs' (Running -Soon)
        Confirm 'the helper is on' ((Value $machineKey 'MemorySensors') -eq 1 -and (Test-Path -LiteralPath "$room\task.txt"))
        Confirm 'then it works' ((Install $new) -eq 0)
        Confirm-Installed $new
        Confirm 'the new copy runs' (Running -Soon)
        Confirm 'the helper is still on' ((Value $machineKey 'MemorySensors') -eq 1 -and (Test-Path -LiteralPath "$room\task.txt"))
    }.GetNewClosure())
}

Scenario 'a file held for a moment only' {
    [void](Install $olds[-1])
    $scan = Lock-File "$folderIn\lsw.exe"
    $p = Start-InRoom (Join-Path $build "Setup-$new.exe") '/S'
    Start-Sleep -Milliseconds 2500
    $scan.Dispose()
    [void]$p.WaitForExit(60000)
    Confirm "exit code 0 (it is $($p.ExitCode))" ($p.ExitCode -eq 0)
    Confirm-Installed $new
}

Scenario 'the helper''s file is let go late' {
    [void](Install $olds[-1])
    [void](Start-InRoom "$folderIn\lsw-sensors.exe" 'install').WaitForExit(5000)
    Set-Behavior 'helper-lingers'
    Confirm 'exit code 0' ((Install $new) -eq 0)
    Confirm-Installed $new
    Confirm 'the helper is on' ((Value $machineKey 'MemorySensors') -eq 1)
    Confirm 'the uninstall waits for it too' ($null -ne (Uninstall))
    Confirm-Gone
}

Scenario 'the helper can not be put back' {
    [void](Install $olds[-1])
    [void](Start-InRoom "$folderIn\lsw-sensors.exe" 'install').WaitForExit(5000)
    Set-Behavior 'helper-install-code' '9'
    Confirm 'exit code 6' ((Install $new) -eq 6)
    Confirm-Installed $new
    Confirm 'no task is left behind' (-not (Test-Path -LiteralPath "$room\task.txt"))
}

Scenario 'a file in use, and the helper can not be put back' {
    [void](Install $olds[-1])
    [void](Start-InRoom "$folderIn\lsw-sensors.exe" 'install').WaitForExit(5000)
    Set-Behavior 'helper-install-code' '9'
    $scan = Lock-File "$folderIn\README.txt"
    try { $code = Install $new } finally { $scan.Dispose() }
    Confirm "exit code 8 (it is $code)" ($code -eq 8)
    Confirm-Installed $olds[-1]
    Confirm 'no task is left behind' (-not (Test-Path -LiteralPath "$room\task.txt"))
}

Scenario 'a full disk' {
    [void](Install $olds[-1])
    Start-Program
    Clear-Log
    New-ItemProperty -LiteralPath $branchPath -Name 'FreeBytes' -Value '100000' | Out-Null
    Confirm 'exit code 9' ((Install $new) -eq 9)
    Confirm-Installed $olds[-1]
    Confirm 'the running copy was not even closed' ((Running) -and -not (Logged '*asked to quit*'))
    Set-ItemProperty -LiteralPath $branchPath -Name 'FreeBytes' -Value '900000000000'
    Confirm 'with room again: 0' ((Install $new) -eq 0)
    Confirm-Installed $new
}

Scenario 'a full disk, nothing installed' {
    New-ItemProperty -LiteralPath $branchPath -Name 'FreeBytes' -Value '100000' | Out-Null
    Confirm 'exit code 9' ((Install $new) -eq 9)
    Confirm 'no folder is left' (-not (Test-Path -LiteralPath $folderIn))
    Confirm 'nothing registered' (-not (Test-Path -LiteralPath $uninstallKey))
}

Scenario 'the PC goes off half-way' {
    [void](Install $olds[-1])
    [void](Start-InRoom "$folderIn\lsw-sensors.exe" 'install').WaitForExit(5000)
    Set-Behavior 'helper-uninstall-hangs'
    $p = Start-InRoom (Join-Path $build "Setup-$new.exe") '/S'
    for ($i = 0; $i -lt 100 -and -not (Logged 'lsw-sensors.exe uninstall'); $i++) { Start-Sleep -Milliseconds 100 }
    $p.Kill()
    [void]$p.WaitForExit(5000)
    Stop-Leftovers
    Clear-Behavior
    foreach ($name in $names) { Confirm "$name is still there" (Test-Path -LiteralPath (Join-Path $folderIn $name)) }
    Confirm 'again: 0' ((Install $new) -eq 0)
    Confirm-Installed $new
    Confirm 'the helper is on' ((Value $machineKey 'MemorySensors') -eq 1 -and (Test-Path -LiteralPath "$room\task.txt"))
}

Scenario 'the PC goes off when the helper has been taken away' {
    # Its setting is gone then: only the installer knows that it was on
    [void](Install $olds[-1])
    [void](Start-InRoom "$folderIn\lsw-sensors.exe" 'install').WaitForExit(5000)
    Set-Behavior 'helper-uninstall-ends-late'
    $p = Start-InRoom (Join-Path $build "Setup-$new.exe") '/S'
    for ($i = 0; $i -lt 100 -and -not (Logged 'lsw-sensors.exe: all removed'); $i++) { Start-Sleep -Milliseconds 100 }
    $p.Kill()
    [void]$p.WaitForExit(5000)
    Stop-Leftovers
    Clear-Behavior
    Confirm 'the helper is off now' ($null -eq (Value $machineKey 'MemorySensors'))
    Confirm 'again: 0' ((Install $new) -eq 0)
    Confirm-Installed $new
    Confirm 'the helper is on again' ((Value $machineKey 'MemorySensors') -eq 1 -and (Test-Path -LiteralPath "$room\task.txt"))
    # Switched off by the user afterwards, it stays off
    [void](Start-InRoom "$folderIn\lsw-sensors.exe" 'uninstall').WaitForExit(5000)
    Confirm 'once more: 0' ((Install $new) -eq 0)
    Confirm 'what the user switched off stays off' ($null -eq (Value $machineKey 'MemorySensors'))
}

Scenario 'the PC goes off while the old files are deleted' {
    # All are replaced, some of the old ones are gone already: there is no old version to go back to
    [void](Install $olds[-1])
    $all = $names + 'Uninstall.exe'
    New-Item -ItemType Directory -Path "$folderIn\update" | Out-Null
    foreach ($name in $all) { Move-Item -LiteralPath "$folderIn\$name" -Destination "$folderIn\update\$name.old" }
    foreach ($name in $names) { Copy-Item -LiteralPath (Join-Path $build "stage-$new\$name") -Destination $folderIn }
    Copy-Item -LiteralPath "$folderIn\update\Uninstall.exe.old" -Destination "$folderIn\Uninstall.exe"
    [IO.File]::WriteAllText("$folderIn\update\all-replaced", '')
    foreach ($name in $programs) { Remove-Item -LiteralPath "$folderIn\update\$name.old" }
    $scan = Lock-File "$folderIn\README.txt"
    try { $code = Install $new } finally { $scan.Dispose() }
    Confirm "exit code 8 (it is $code)" ($code -eq 8)
    Confirm-Files $new
    Confirm 'again: 0' ((Install $new) -eq 0)
    Confirm-Installed $new
}

Scenario 'two installers at once' {
    [void](Install $new)
    [void](Start-InRoom "$folderIn\lsw-sensors.exe" 'install').WaitForExit(5000)
    Set-Behavior 'helper-uninstall-hangs'
    $first = Start-InRoom (Join-Path $build "Setup-$new.exe") '/S'
    for ($i = 0; $i -lt 100 -and -not (Logged 'lsw-sensors.exe uninstall'); $i++) { Start-Sleep -Milliseconds 100 }
    $second = Start-InRoom (Join-Path $build "Setup-$new.exe") '/S'
    $ended = $second.WaitForExit(15000)
    Confirm 'the second one ends at once, with 4' ($ended -and $second.ExitCode -eq 4)
    Confirm 'the uninstaller does nothing meanwhile either: 4' ($ended -and (Uninstall -Wait) -eq 4)
    Clear-Behavior
    [void]$first.WaitForExit(60000)
    [void]$second.WaitForExit(60000)
    Confirm "the first one goes on: 0 (it is $($first.ExitCode))" ($first.ExitCode -eq 0)
    Confirm-Installed $new
    Confirm 'the helper is on' ((Value $machineKey 'MemorySensors') -eq 1 -and (Test-Path -LiteralPath "$room\task.txt"))
}

foreach ($cut in 0, 3, 9) {
    # The state an install leaves that ends between two files: $cut of them replaced, the next one
    # moved away and the new one not in its place yet
    Scenario "the PC goes off while files are replaced, after $cut" ({
        [void](Install $olds[-1])
        $all = $names + 'Uninstall.exe'
        New-Item -ItemType Directory -Path "$folderIn\update" | Out-Null
        foreach ($name in $all) {
            $from = if ($name -eq 'Uninstall.exe') { "$folderIn\$name" } else { Join-Path $build "stage-$new\$name" }
            Copy-Item -LiteralPath $from -Destination "$folderIn\update"
        }
        for ($i = 0; $i -le $cut -and $i -lt $all.Count; $i++) {
            Move-Item -LiteralPath (Join-Path $folderIn $all[$i]) -Destination "$folderIn\update\$($all[$i]).old"
            if ($i -lt $cut) { Move-Item -LiteralPath "$folderIn\update\$($all[$i])" -Destination $folderIn }
        }
        if ($cut -lt 9) {
            # An install that can't replace a file brings the old version back, whole
            $scan = Lock-File "$folderIn\README.txt"
            try { $code = Install $new } finally { $scan.Dispose() }
            Confirm "exit code 8 (it is $code)" ($code -eq 8)
            Confirm-Installed $olds[-1]
        } else {
            # All were replaced and one of the old ones is held: the new version is there, whole
            $scan = Lock-File "$folderIn\update\README.txt.old"
            try { $code = Install $new } finally { $scan.Dispose() }
            Confirm "exit code 0 (it is $code)" ($code -eq 0)
        }
        Confirm 'again: 0' ((Install $new) -eq 0)
        Confirm-Installed $new
    }.GetNewClosure())
}

Scenario 'the command-line tool runs meanwhile' {
    [void](Install $olds[-1])
    $tool = Start-InRoom "$folderIn\lsw.exe" 'hdr status'
    Confirm 'exit code 0' ((Install $new) -eq 0)
    $left = @(Get-ChildItem -LiteralPath "$folderIn\update" -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
    Confirm "only the running old one is left over ($left)" ("$left" -eq 'lsw.exe.1.gone')
    # The next one runs too when it is replaced: neither may come back later
    $tool2 = Start-InRoom "$folderIn\lsw.exe" 'hdr status'
    Confirm 'once more: 0' ((Install $new) -eq 0)
    $left = @(Get-ChildItem -LiteralPath "$folderIn\update" -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
    Confirm "no old one is left over to go back to ($left)" (@($left | Where-Object { $_ -notlike '*.gone' }).Count -eq 0)
    foreach ($t in $tool, $tool2) { $t.Kill(); [void]$t.WaitForExit(5000) }
    Confirm 'after it has ended: 0' ((Install $new) -eq 0)
    Confirm-Installed $new
}

Scenario 'the access list can not be set' {
    Set-Behavior 'icacls-code' '5'
    Confirm 'exit code 0' ((Install $new) -eq 0)
    Confirm-Installed $new
}

Scenario 'uninstall' {
    [void](Install $new '/DESKTOP')
    [void](Start-InRoom "$folderIn\lsw-sensors.exe" 'install').WaitForExit(5000)
    New-Item -Path "$machineKey\ScreenPort" -Force | Out-Null
    Set-RunEntry "$folderIn\Lightswitch.exe" $account
    New-ItemProperty -LiteralPath "$branchPath\$account\$runKey" -Name 'Other' -Value 'other.exe' | Out-Null
    New-Item -Path "$branchPath\HKCU\Software\Lightswitch\Lighting" -Force | Out-Null
    Start-Program
    [void](Uninstall)
    Confirm-Gone
    Confirm 'the running copy was asked to quit' (Logged 'Lightswitch.exe: asked to quit')
    Confirm 'the sign-in entry is gone' ($null -eq (Value "$branchPath\$account\$runKey" 'Lightswitch'))
    Confirm 'another program''s stays' ((Value "$branchPath\$account\$runKey" 'Other') -eq 'other.exe')
    Confirm 'the settings stay' (Test-Path -LiteralPath "$branchPath\HKCU\Software\Lightswitch\Lighting")
    Confirm 'it installs again' ((Install $new) -eq 0)
    Confirm-Installed $new
}

Scenario 'uninstall by a caller that waits' {
    [void](Install $new)
    Confirm 'exit code 0' ((Uninstall -Wait) -eq 0)
    Confirm 'the entry is gone' (-not (Test-Path -LiteralPath $uninstallKey))
    # (the uninstaller runs from the folder then, so its own file is all that may stay)
    Confirm 'only its own file is left' (@(Get-ChildItem -LiteralPath $folderIn).Count -le 1)
}

Scenario 'uninstall while it does not close' {
    [void](Install $new)
    Set-Behavior 'program-stays'
    Start-Program
    Confirm 'exit code 5' ((Uninstall -Wait) -eq 5)
    Confirm-Installed $new
    Confirm 'it still runs' (Running)
}

Scenario 'uninstall when the helper''s task stays' {
    [void](Install $new)
    [IO.File]::WriteAllText("$room\task.txt", 'left')
    Set-Behavior 'task-stays'
    Confirm 'exit code 7' ((Uninstall -Wait) -eq 7)
    Confirm-Installed $new
}

Scenario 'an uninstaller copied elsewhere' {
    [void](Install $new)
    New-Item -ItemType Directory -Path "$room\elsewhere" | Out-Null
    Copy-Item -LiteralPath "$folderIn\Uninstall.exe" -Destination "$room\elsewhere"
    [IO.File]::WriteAllText("$room\elsewhere\README.txt", 'mine')
    Confirm 'exit code 2' ((Uninstall -Wait -From "$room\elsewhere") -eq 2)
    Confirm 'nothing is deleted there' (Test-Path -LiteralPath "$room\elsewhere\README.txt")
    Confirm-Installed $new
}

Scenario 'installed by an administrator for a standard user' {
    # The uninstaller then runs as the administrator: the entries of the others who are signed in
    [void](Install $new)
    Set-RunEntry "$folderIn\Lightswitch.exe" 'HKU\S-1-5-21-1-2-3-1001'
    Set-RunEntry "$room\portable\Lightswitch.exe" 'HKU\S-1-5-21-1-2-3-1002'
    New-Item -Path "$branchPath\HKU\S-1-5-21-1-2-3-1003" -Force | Out-Null
    [void](Uninstall)
    Confirm-Gone
    Confirm 'the standard user''s sign-in entry is gone' ($null -eq (Value "$branchPath\HKU\S-1-5-21-1-2-3-1001\$runKey" 'Lightswitch'))
    Confirm 'the one of a portable copy stays' ($null -ne (Value "$branchPath\HKU\S-1-5-21-1-2-3-1002\$runKey" 'Lightswitch'))
}

Scenario 'a portable copy before' {
    New-Item -ItemType Directory -Path "$room\portable" | Out-Null
    Copy-Item -LiteralPath (Join-Path $build "stage-$($olds[-1])\Lightswitch.exe") -Destination "$room\portable"
    Set-RunEntry "$room\portable\Lightswitch.exe" $account
    Start-Program "$room\portable\Lightswitch.exe"
    Confirm 'exit code 0' ((Install $new) -eq 0)
    Confirm-Installed $new
    Confirm 'a silent install leaves the portable copy running' (Running "$room\portable\Lightswitch.exe")
    [void](Uninstall)
    Confirm-Gone
    Confirm 'its sign-in entry stays' ((Value "$branchPath\$account\$runKey" 'Lightswitch') -like '*portable*')
    Confirm 'its file stays' (Test-Path -LiteralPath "$room\portable\Lightswitch.exe")
}

#--------------------------------------------------------------------------------------------------
# With the pages, on the test's own desktop

Scenario 'pages: a first install, then "Start now"' {
    # A portable copy runs: the new one takes its place
    New-Item -ItemType Directory -Path "$room\portable" | Out-Null
    Copy-Item -LiteralPath (Join-Path $build "stage-$($olds[-1])\Lightswitch.exe") -Destination "$room\portable"
    $line = "`"$room\portable\Lightswitch.exe`""
    $env:LSTEST_ROOT = $room
    try { [void]$desk.Start($line, $room) } finally { $env:LSTEST_ROOT = $null }
    Confirm 'the portable copy runs' (Running "$room\portable\Lightswitch.exe" -Soon)
    $said = Use-Pages "`"$build\Setup-$new.exe`"" @(
        @('Welcome to', 'Next >'),
        @('Choose Components', 'Next >'),
        @('Destination Folder', 'Install'),
        @('Start Lightswitch now', 'Finish'))
    Confirm 'the last page says where it is' ("$($said[-1])" -like '*next to the clock*')
    Confirm 'it says what is not signed' ("$said" -like '*not code-signed yet*')
    Confirm-Installed $new
    Confirm 'the installed copy runs' (Running -Soon)
    Confirm 'the portable copy has quit' (-not (Running "$room\portable\Lightswitch.exe"))
    Confirm 'nothing is asked' (-not (Logged 'msgbox*'))
}

Scenario 'pages: "Start now" while the portable copy does not quit' {
    New-Item -ItemType Directory -Path "$room\portable" | Out-Null
    Copy-Item -LiteralPath (Join-Path $build "stage-$($olds[-1])\Lightswitch.exe") -Destination "$room\portable"
    [void](Install $new)
    $env:LSTEST_ROOT = $room
    try { [void]$desk.Start("`"$room\portable\Lightswitch.exe`"", $room) } finally { $env:LSTEST_ROOT = $null }
    Confirm 'the portable copy runs' (Running "$room\portable\Lightswitch.exe" -Soon)
    Set-Behavior 'program-stays'
    $wait = New-Object Diagnostics.Stopwatch
    [void](Use-Pages "`"$build\Setup-$new.exe`"" @(
            @('Welcome to', 'Next >'), @('Choose Components', 'Install'), @('Start Lightswitch now', 'Finish', { $wait.Start() })))
    Confirm "the last page closes after 10 s ($([int]$wait.Elapsed.TotalSeconds) s)" ($wait.Elapsed.TotalSeconds -lt 15)
}

Scenario 'pages: an upgrade of a running copy' {
    [void](Install $olds[-1])
    $env:LSTEST_ROOT = $room
    try { [void]$desk.Start("`"$folderIn\Lightswitch.exe`"", $room) } finally { $env:LSTEST_ROOT = $null }
    Confirm 'the old copy runs' (Running -Soon)
    # One file is in use: Retry once in vain, then Cancel
    Set-Behavior 'answers' "1`n4`n2`n"
    $scan = Lock-File "$folderIn\README.txt"
    try {
        [void](Use-Pages "`"$build\Setup-$new.exe`"" @(
                @("version $($olds[-1])", 'Next >'), @('Choose Components', 'Install'), @('Nothing was installed', 'Cancel', {
                        # Put back at once, not only when the window is closed (it may stay open for hours)
                        Confirm-Installed $olds[-1]
                        Confirm 'the old copy runs again before the window is closed' (Running -Soon)
                    })))
    } finally { $scan.Dispose() }
    Confirm-Installed $olds[-1]
    Confirm 'the old copy runs again' (Running -Soon)
    Confirm 'it asked to close the program' (Logged 'msgbox.exe MB_OKCANCEL*is running*')
    Confirm 'it named the file, twice' (@(Log | Where-Object { $_ -like 'msgbox.exe MB_RETRYCANCEL*README.txt*' }).Count -eq 2)
    # And now it works
    Set-Behavior 'answers' "1`n"
    [void](Use-Pages "`"$build\Setup-$new.exe`"" @(
            @('Welcome to', 'Next >'), @('Choose Components', 'Install'), @('Start Lightswitch now', 'Finish')))
    Confirm-Installed $new
    Confirm 'the new copy runs' (Running -Soon)
}

Scenario 'pages: the upgrade is called off' {
    [void](Install $olds[-1])
    $env:LSTEST_ROOT = $room
    try { [void]$desk.Start("`"$folderIn\Lightswitch.exe`"", $room) } finally { $env:LSTEST_ROOT = $null }
    Confirm 'the old copy runs' (Running -Soon)
    Set-Behavior 'answers' "2`n"
    [void](Use-Pages "`"$build\Setup-$new.exe`"" @(
            @('Welcome to', 'Next >'), @('Choose Components', 'Install'), @('Nothing was installed', 'Cancel')))
    Confirm-Installed $olds[-1]
    Confirm 'the old copy was left running' ((Running) -and -not (Logged '*asked to quit*'))
}

Scenario 'pages: uninstall' {
    [void](Install $new)
    $said = Use-Pages "`"$folderIn\Uninstall.exe`"" @(
        @('Uninstalling from', 'Uninstall'),
        @('Uninstallation Complete', 'Close'))
    Confirm-Gone
    Confirm 'it says where the settings are' (Logged 'msgbox.exe MB_OK*HKEY_CURRENT_USER\Software\Lightswitch*')
}
