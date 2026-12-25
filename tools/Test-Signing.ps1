<#
.SYNOPSIS
Tries the signing step of Build-Release.ps1 without an Azure account: with a stand-in for signtool.exe
and as a dry run. Signs nothing, sends nothing and asks for no sign-in.

.PARAMETER BuildDir
A finished build of Build-Release.ps1 (its "stage" folder and version-info.txt are copied from it).

.PARAMETER Toolchain
As for Build-Release.ps1.

.PARAMETER RealSetup
Also makes the dry run with the signing environment variables of this session: that shows whether
their files are there and complete, and still signs nothing.
#>
param(
    [Parameter(Mandatory)][string]$BuildDir,
    [string]$Toolchain,
    [switch]$RealSetup
)
$ErrorActionPreference = 'Stop'
$vars = 'LIGHTSWITCH_SIGN_METADATA', 'LIGHTSWITCH_SIGN_DLIB', 'LIGHTSWITCH_SIGNTOOL'
$before = @{}
foreach ($v in $vars) { $before[$v] = [Environment]::GetEnvironmentVariable($v) }
$work = Join-Path $env:TEMP ('lightswitch signing ' + [guid]::NewGuid().ToString('N').Substring(0, 8))
$failed = 0
$checks = 0
function Check([bool]$Ok, [string]$What) {
    $script:checks++
    if (-not $Ok) { $script:failed++; Write-Host "FAILED: $What" }
}
function Set-Signing([string]$Metadata, [string]$Dlib, [string]$Tool) {
    $values = $Metadata, $Dlib, $Tool
    for ($i = 0; $i -lt 3; $i++) { [Environment]::SetEnvironmentVariable($vars[$i], $(if ($values[$i]) { $values[$i] } else { $null })) }
}
# One packing run in a copy of the build, in a PowerShell of its own as in a real release
function Invoke-Packing([string]$Name, [string[]]$More = @(), [string]$Library) {
    $build = Join-Path $work "$Name build"
    New-Item -ItemType Directory -Path $build | Out-Null
    Copy-Item -LiteralPath (Join-Path $BuildDir 'stage'), (Join-Path $BuildDir 'version-info.txt') -Destination $build -Recurse
    if ($Library) { Copy-Item -LiteralPath $Library -Destination (Join-Path $build 'stage\libusb-1.0.dll') -Force }
    $arguments = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $PSScriptRoot 'Build-Release.ps1'), '-PackageOnly',
                   '-BuildDir', $build, '-OutDir', (Join-Path $work "$Name out")) + $More
    if ($Toolchain) { $arguments += '-Toolchain', $Toolchain }
    $ErrorActionPreference = 'Continue'
    $text = & powershell.exe @arguments 2>&1 | Out-String
    [pscustomobject]@{ Code = $LASTEXITCODE; Text = $text -replace '\s+', ' '; Build = $build; Out = Join-Path $work "$Name out" }
}
function Get-Setups($Run) { @(Get-ChildItem -LiteralPath $Run.Out -Filter '*-Setup.exe' -ErrorAction SilentlyContinue) }

try {
    New-Item -ItemType Directory -Path $work | Out-Null
    # The stand-in: notes the file it is given, then does as told
    $tool = Join-Path $work 'stand-in signtool.exe'
    Add-Type -OutputType ConsoleApplication -OutputAssembly $tool -TypeDefinition @'
public static class StandIn {
    public static int Main(string[] a) {
        string how = System.Environment.GetEnvironmentVariable("LSW_STAND_IN"), log = System.Environment.GetEnvironmentVariable("LSW_STAND_IN_LOG");
        System.IO.File.AppendAllText(log, string.Join("|", a) + "\n");
        if (how == "fail") return 1;
        // "copy:<signed file>", or "copy:<signed file>|<part of a name>|<another one, for that file>"
        if (how != null && how.StartsWith("copy:")) {
            string[] by = how.Substring(5).Split('|');
            string to = a[a.Length - 1];
            bool other = by.Length == 3 && System.IO.Path.GetFileName(to).IndexOf(by[1], System.StringComparison.OrdinalIgnoreCase) >= 0;
            System.IO.File.Copy(other ? by[2] : by[0], to, true);
        }
        return 0;
    }
}
'@
    $env:LSW_STAND_IN_LOG = Join-Path $work 'calls.txt'
    $dlib = Join-Path $work 'stand-in.dll'
    Set-Content -LiteralPath $dlib -Value 'x'
    $good = Join-Path $work 'metadata.json'
    Set-Content -LiteralPath $good -Value '{"Endpoint":"https://eus.codesigning.azure.net/","CodeSigningAccountName":"secret-account","CertificateProfileName":"secret-profile"}'

    Set-Signing
    $run = Invoke-Packing 'unsigned'
    Check ($run.Code -eq 0 -and (Get-Setups $run).Count -eq 1 -and $run.Text -notmatch 'DRY RUN|Signed by') 'nothing set: packed unsigned'
    Check ((Get-Content -LiteralPath (Join-Path $run.Out 'SHA256SUMS.txt')).Count -eq 2) 'the checksums of both files'
    foreach ($line in Get-Content -LiteralPath (Join-Path $run.Out 'SHA256SUMS.txt')) {
        $sum, $name = $line -split '  ', 2
        Check ((Get-FileHash -LiteralPath (Join-Path $run.Out $name)).Hash -eq $sum) "the checksum of $name"
    }
    $run = Invoke-Packing 'dry without' '-SignDryRun'
    Check ($run.Code -ne 0) 'a dry run needs the setup'

    Set-Signing $good '' $tool
    $run = Invoke-Packing 'part'
    Check ($run.Code -ne 0 -and $run.Text -match 'Not set: LIGHTSWITCH_SIGN_DLIB' -and (Get-Setups $run).Count -eq 0) 'set in part: stopped, and it says what is missing'
    Set-Signing $good (Join-Path $work 'not there.dll') $tool
    $run = Invoke-Packing 'missing'
    Check ($run.Code -ne 0 -and $run.Text -match 'LIGHTSWITCH_SIGN_DLIB: there is no such file') 'a file that is not there: stopped'
    $n = 0
    foreach ($text in 'no json', '{"Endpoint":"https://eus.codesigning.azure.net/","CodeSigningAccountName":"secret-account"}',
                      '{"Endpoint":"https://example.com/","CodeSigningAccountName":"secret-account","CertificateProfileName":"secret-profile"}') {
        $bad = Join-Path $work "bad$n.json"
        Set-Content -LiteralPath $bad -Value $text
        Set-Signing $bad $dlib $tool
        $run = Invoke-Packing "bad$n"
        Check ($run.Code -ne 0 -and $run.Text -match 'LIGHTSWITCH_SIGN_METADATA: ' -and $run.Text -notmatch 'secret-') "metadata $n that can't be right: stopped, its contents not shown"
        $n++
    }
    Check (-not (Test-Path -LiteralPath $env:LSW_STAND_IN_LOG)) 'signtool was not started for any of these'

    Set-Signing $good $dlib $tool
    $run = Invoke-Packing 'dry' '-SignDryRun'
    $shown = [regex]::Matches($run.Text, 'DRY RUN: .*? sign /v /fd SHA256 /tr http://timestamp\.acs\.microsoft\.com /td SHA256 /dlib "[^"]+" /dmdf "[^"]+" "([^"]+)"')
    $names = @($shown | ForEach-Object { Split-Path -Leaf $_.Groups[1].Value })
    Check ($run.Code -eq 0 -and $names.Count -eq 6) "a dry run: six files ($($names -join ', '))"
    Check (($names[0..3] -join ',') -eq 'Lightswitch.exe,lsw.exe,lsw-sensors.exe,libusb-1.0.dll' -and $names[5] -like '*-Setup.exe') 'the programs and the library first, the installer last, the uninstaller between'
    Check ($run.Text -notmatch 'secret-') 'nothing of the metadata'
    Check (-not (Test-Path -LiteralPath $env:LSW_STAND_IN_LOG)) 'a dry run starts no signtool'

    $env:LSW_STAND_IN = 'nothing'
    $run = Invoke-Packing 'does nothing'
    Check ($run.Code -ne 0 -and $run.Text -match 'Windows says of its signature: NotSigned' -and (Get-Setups $run).Count -eq 0) 'signtool says yes but the file has no signature: stopped before the installer'
    $call = @(Get-Content -LiteralPath $env:LSW_STAND_IN_LOG)[0] -split '\|'
    Check (($call[0..6] -join ' ') -eq 'sign /v /fd SHA256 /tr http://timestamp.acs.microsoft.com /td' -and $call[8] -eq '/dlib' -and $call[9] -eq $dlib -and $call[11] -eq $good) 'the arguments arrive whole, with spaces in the paths'

    Remove-Item -LiteralPath $env:LSW_STAND_IN_LOG
    $env:LSW_STAND_IN = 'fail'
    $run = Invoke-Packing 'fails'
    Check ($run.Code -ne 0 -and $run.Text -match 'Signing Lightswitch.exe failed' -and @(Get-Content -LiteralPath $env:LSW_STAND_IN_LOG).Count -eq 2) 'a failure: once more, then stopped'

    # The library has to be the one the program names, and a signature on it changes nothing about that. (Signed
    # with a certificate made here for this alone, which no store ever sees and Windows doesn't trust)
    $env:LSW_STAND_IN = 'nothing'
    Set-Signing
    $library = Join-Path $BuildDir 'stage\libusb-1.0.dll'
    $other = Join-Path $work 'another libusb.dll'
    $bytes = [IO.File]::ReadAllBytes($library)
    $bytes[[int]($bytes.Length / 2)] = $bytes[[int]($bytes.Length / 2)] -bxor 1
    [IO.File]::WriteAllBytes($other, $bytes)
    $run = Invoke-Packing 'another library' @() $other
    Check ($run.Code -ne 0 -and $run.Text -match 'is not the one Lightswitch\.exe was built with' -and (Get-Setups $run).Count -eq 0) 'another build of the library: stopped'
    $realTool = Get-Item -Path "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" -ErrorAction SilentlyContinue | Select-Object -Last 1
    if ($realTool) {
        $rsa = New-Object Security.Cryptography.RSACng 2048
        $request = New-Object Security.Cryptography.X509Certificates.CertificateRequest 'CN=Lightswitch signing test', $rsa,
            ([Security.Cryptography.HashAlgorithmName]::SHA256), ([Security.Cryptography.RSASignaturePadding]::Pkcs1)
        $uses = New-Object Security.Cryptography.OidCollection
        [void]$uses.Add((New-Object Security.Cryptography.Oid '1.3.6.1.5.5.7.3.3'))
        $request.CertificateExtensions.Add((New-Object Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension $uses, $false))
        $made = $request.CreateSelfSigned([DateTimeOffset]::Now.AddDays(-1), [DateTimeOffset]::Now.AddDays(1))
        $pfx = Join-Path $work 'test.pfx'
        [IO.File]::WriteAllBytes($pfx, $made.Export('Pfx', 'test'))
        $signedLibrary = Join-Path $work 'signed libusb.dll'
        Copy-Item -LiteralPath $library -Destination $signedLibrary
        & $realTool.FullName sign /q /fd SHA256 /f $pfx /p test $signedLibrary 2>&1 | Out-Null
        Check ((Get-Item -LiteralPath $signedLibrary).Length -gt $bytes.Length -and (Get-AuthenticodeSignature -LiteralPath $signedLibrary).SignerCertificate) 'the library is signed for the test'
        $run = Invoke-Packing 'signed library' @() $signedLibrary
        Check ($run.Code -eq 0 -and (Get-Setups $run).Count -eq 1) 'the same library, signed: still the one the program names'
    } else { Write-Host 'No signtool here: a signed library was not tried' }
    Set-Signing $good $dlib $tool

    # Real signatures with a time stamp: other programs' files stand in for the signed ones
    $signed = @()
    foreach ($path in "$env:ProgramFiles\Git\cmd\git.exe", "$env:ProgramFiles\Git\bin\git.exe",
                      "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe", "$env:ProgramFiles\dotnet\dotnet.exe",
                      "$env:ProgramFiles\PowerShell\7\pwsh.exe") {
        $file = Get-Item -Path $path -ErrorAction SilentlyContinue | Select-Object -Last 1
        if (-not $file) { continue }
        $its = Get-AuthenticodeSignature -LiteralPath $file.FullName
        if ($its.Status -eq 'Valid' -and $its.TimeStamperCertificate -and $signed.Subject -notcontains $its.SignerCertificate.Subject) {
            $signed += [pscustomobject]@{ Path = $file.FullName; Subject = $its.SignerCertificate.Subject
                                          Profile = @($its.SignerCertificate.Extensions | Where-Object { $_.Oid.Value -eq '2.5.29.37' } | ForEach-Object { $_.EnhancedKeyUsages.Value } |
                                                      Where-Object { $_ -like '1.3.6.1.4.1.311.97.*' -and $_ -notlike '1.3.6.1.4.1.311.97.1.*' }).Count -eq 1
                                          Name = $its.SignerCertificate.GetNameInfo([Security.Cryptography.X509Certificates.X509NameType]::SimpleName, $false) }
        }
    }
    # (first one signed through Azure's service, as the releases are)
    $signed = @($signed | Where-Object { $_.Profile }) + @($signed | Where-Object { -not $_.Profile })
    $usual = @($signed | Where-Object { -not $_.Profile })
    if ($usual.Count) {
        $env:LSW_STAND_IN = 'copy:' + $usual[0].Path
        $run = Invoke-Packing 'no profile'
        Check ($run.Code -ne 0 -and $run.Text -match 'no number of a certificate profile') "a certificate that updates couldn't recognize again: stopped"
    }
    if ($signed.Count -ge 1 -and $signed[0].Profile) {
        $env:LSW_STAND_IN = 'copy:' + $signed[0].Path
        $run = Invoke-Packing 'one signer'
        Check ($run.Code -eq 0 -and [regex]::Matches($run.Text, 'Signed, valid and time-stamped: ').Count -eq 6) 'one signer for all six files: packed'
        Check ($run.Text -match 'time-stamped: signed-uninstaller\.exe' -and -not (Test-Path -LiteralPath (Join-Path $run.Build 'signed-uninstaller.exe'))) 'the uninstaller is among them'
        Check (-not $run.Text.Contains($signed[0].Name)) "the signer's name is not shown"
    }
    if ($signed.Count -ge 2 -and $signed[0].Profile) {
        foreach ($which in 'lsw.exe', 'libusb-1.0.dll', '-Setup.exe', '.tmp') {
            $env:LSW_STAND_IN = 'copy:' + $signed[0].Path + '|' + $which + '|' + $signed[1].Path
            $run = Invoke-Packing "another for $which"
            Check ($run.Code -ne 0 -and $run.Text -match 'has another signer than the files before it' -and $run.Text -notmatch 'Done:') "another signer for ${which}: stopped"
            Check (-not $run.Text.Contains($signed[0].Name) -and -not $run.Text.Contains($signed[1].Name)) 'and neither name is shown'
        }
    } else { Write-Host 'Fewer than two signed programs here: files of two signers were not tried' }

    if ($RealSetup) {
        for ($i = 0; $i -lt 3; $i++) { [Environment]::SetEnvironmentVariable($vars[$i], $before[$vars[$i]]) }
        $run = Invoke-Packing 'real setup' '-SignDryRun'
        Check ($run.Code -eq 0 -and [regex]::Matches($run.Text, 'DRY RUN').Count -eq 6) "this PC's own setup: complete ($(if ($run.Code) { $run.Text }))"
    }
} finally {
    foreach ($v in $vars) { [Environment]::SetEnvironmentVariable($v, $before[$v]) }
    $env:LSW_STAND_IN = $env:LSW_STAND_IN_LOG = $null
    if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
}
Write-Host "$checks checks, $failed failed"
exit [int]($failed -gt 0)
