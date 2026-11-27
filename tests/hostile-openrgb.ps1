<#
.SYNOPSIS
A deliberately bad OpenRGB server, for checking that Lightswitch survives one (manual test).

.DESCRIPTION
Listens on 127.0.0.1:6742 (start it while OpenRGB is NOT running) and answers Lightswitch's
OpenRGB client the way a hostile local program could. Lightswitch must stay up and responsive in
every mode: its log says why it disconnected, the tray icon and flyout keep working, its memory
use stays small, and quitting still works.

Modes:
  Oversize   announces a 100 MB controller-data packet (must be refused at once: limit 4 MB)
  Huge       sends 256 controllers of about 3.8 MB each (250 zones with 15 000-byte names; the
             names are cut to 256 characters, and the fetch limit of 32 MB must stop the list
             after a few controllers; memory must stay low)
  ManyZones  one controller whose zone count is 65535 (must be refused: limit 256)
  Trickle    announces a 1 MB packet, then sends one byte every 5 s (the 10 s packet deadline
             must give up on it)
  Flood      after the handshake, streams empty packets without pause (the client must not
             spin: at most 256 per drain)
  Controls   device and zone names full of control characters and line breaks (the log must
             show them on one line, with '?' in their place)

Nothing here touches anything but its own socket. Stop it with Ctrl+C.

.EXAMPLE
powershell -ExecutionPolicy Bypass -File tests\hostile-openrgb.ps1 -Mode Huge
#>
param(
    [ValidateSet('Oversize', 'Huge', 'ManyZones', 'Trickle', 'Flood', 'Controls')]
    [string]$Mode = 'Huge'
)

$ErrorActionPreference = 'Stop'

function Header([uint32]$device, [uint32]$id, [uint32]$size) {
    $b = New-Object byte[] 16
    [Text.Encoding]::ASCII.GetBytes('ORGB').CopyTo($b, 0)
    [BitConverter]::GetBytes($device).CopyTo($b, 4)
    [BitConverter]::GetBytes($id).CopyTo($b, 8)
    [BitConverter]::GetBytes($size).CopyTo($b, 12)
    return $b
}

function ReadExact($stream, [int]$n) {
    $buf = New-Object byte[] $n
    $got = 0
    while ($got -lt $n) {
        $r = $stream.Read($buf, $got, $n - $got)
        if ($r -le 0) { throw 'client closed' }
        $got += $r
    }
    return $buf
}

# A protocol-5 controller: one mode, `zones` zones whose names are `name_len` bytes of `fill`
function Controller([int]$zones, [int]$name_len, [byte]$fill, [string]$name) {
    $ms = New-Object IO.MemoryStream
    $w = New-Object IO.BinaryWriter($ms)
    $str = {
        param([byte[]]$bytes)
        $w.Write([uint16]($bytes.Length + 1)); $w.Write($bytes); $w.Write([byte]0)
    }
    $w.Write([uint32]0)              # data size (filled in below)
    $w.Write([int32]0)               # type
    & $str ([Text.Encoding]::UTF8.GetBytes($name))
    foreach ($s in 'vendor', 'description', 'version', 'serial', 'location') { & $str ([Text.Encoding]::UTF8.GetBytes($s)) }
    $w.Write([uint16]1)              # modes
    $w.Write([int32]0)               # active mode
    & $str ([Text.Encoding]::UTF8.GetBytes('Direct'))
    $w.Write([int32]0)               # value (protocol < 6)
    1..9 | ForEach-Object { $w.Write([uint32]0) } # flags, speed min/max, brightness min/max, colours min/max, speed, brightness
    $w.Write([uint32]0); $w.Write([uint32]1) # direction, colour mode
    $w.Write([uint16]0)              # colours
    $w.Write([uint16]$zones)
    $zname = New-Object byte[] $name_len
    for ($i = 0; $i -lt $name_len; $i++) { $zname[$i] = $fill }
    $count = if ($zones -gt 4096) { 4096 } else { $zones }
    for ($z = 0; $z -lt $count; $z++) {
        & $str $zname
        $w.Write([int32]1); $w.Write([uint32]0); $w.Write([uint32]0); $w.Write([uint32]0) # type, leds min/max/count
        $w.Write([uint16]0)          # matrix
        $w.Write([uint16]0)          # segments (protocol 4+)
        $w.Write([uint32]0)          # flags (protocol 5)
    }
    $w.Write([uint16]0)              # LED count
    $bytes = $ms.ToArray()
    [BitConverter]::GetBytes([uint32]$bytes.Length).CopyTo($bytes, 0)
    return $bytes
}

$listener = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 6742)
$listener.Start()
Write-Host "Hostile OpenRGB server ($Mode) on 127.0.0.1:6742. Ctrl+C to stop."
while ($true) {
    $client = $listener.AcceptTcpClient()
    Write-Host "Client connected"
    $s = $client.GetStream()
    try {
        while ($true) {
            $h = ReadExact $s 16
            $id = [BitConverter]::ToUInt32($h, 8)
            $size = [BitConverter]::ToUInt32($h, 12)
            if ($size -gt 0) { [void](ReadExact $s $size) }
            switch ($id) {
                40 {  # protocol version: 5 (one layout to forge)
                    $s.Write((Header 0 40 4), 0, 16); $s.Write([BitConverter]::GetBytes([uint32]5), 0, 4)
                    if ($Mode -eq 'Flood') {
                        while ($true) { $s.Write((Header 0 9999 0), 0, 16) }
                    }
                }
                0 {   # controller count
                    $n = if ($Mode -eq 'Huge') { 256 } else { 1 }
                    $s.Write((Header 0 0 4), 0, 16); $s.Write([BitConverter]::GetBytes([uint32]$n), 0, 4)
                }
                1 {   # controller data
                    switch ($Mode) {
                        'Oversize' { $s.Write((Header 0 1 (100MB)), 0, 16) }
                        'Trickle' {
                            $s.Write((Header 0 1 (1MB)), 0, 16)
                            while ($true) { $s.Write([byte[]](0), 0, 1); Start-Sleep -Seconds 5 }
                        }
                        'ManyZones' {
                            $body = Controller 65535 8 0x41 'Many zones'
                            $s.Write((Header 0 1 $body.Length), 0, 16); $s.Write($body, 0, $body.Length)
                        }
                        'Controls' {
                            $body = Controller 2 40 0x0A ("Evil`r`n12:00:00.000 Start: forged line`t" + [char]7)
                            $s.Write((Header 0 1 $body.Length), 0, 16); $s.Write($body, 0, $body.Length)
                        }
                        default { # Huge: 250 zones with 15 000-byte names, about 3.8 MB per controller
                            $body = Controller 250 15000 0x5A 'Huge controller'
                            $s.Write((Header 0 1 $body.Length), 0, 16); $s.Write($body, 0, $body.Length)
                        }
                    }
                }
                default { }
            }
        }
    } catch {
        Write-Host "Client gone: $($_.Exception.Message)"
    } finally {
        $client.Close()
    }
}
