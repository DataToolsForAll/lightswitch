# Samples a running program's CPU use for N seconds and lists its busiest threads by name. Read-only.
# Usage: cpu-sample.ps1 [-Name Lightswitch] [-Seconds 30]   Report: cpu-sample.txt next to this script.
param([string]$Name = 'Lightswitch', [int]$Seconds = 30)
Add-Type -TypeDefinition @"
using System; using System.Runtime.InteropServices;
public static class ThreadNames {
 [DllImport("kernel32.dll")] static extern IntPtr OpenThread(uint access, bool inherit, uint id);
 [DllImport("kernel32.dll")] static extern int GetThreadDescription(IntPtr h, out IntPtr desc);
 [DllImport("kernel32.dll")] static extern IntPtr LocalFree(IntPtr p);
 [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
 public static string Get(uint id) {
  IntPtr h = OpenThread(0x0800, false, id); if (h == IntPtr.Zero) return "";
  IntPtr d; string s = ""; if (GetThreadDescription(h, out d) >= 0 && d != IntPtr.Zero) { s = Marshal.PtrToStringUni(d); LocalFree(d); }
  CloseHandle(h); return s;
 }
}
"@
$p = Get-Process $Name -ErrorAction Stop | Select-Object -First 1
$t0 = @{}; foreach ($t in $p.Threads) { $t0[$t.Id] = $t.TotalProcessorTime.TotalMilliseconds }
$c0 = $p.TotalProcessorTime.TotalMilliseconds
Start-Sleep -Seconds $Seconds
$p = Get-Process -Id $p.Id
$c1 = $p.TotalProcessorTime.TotalMilliseconds
$out = @()
$out += "$Name CPU sample {0}  version {1}  uptime {2:N0} s" -f (Get-Date), $p.MainModule.FileVersionInfo.ProductVersion, ((Get-Date) - $p.StartTime).TotalSeconds
$out += "{0} s: {1:N1} ms CPU = {2:N2}% of one core; working set {3:N1} MB; {4} threads; {5} handles" -f $Seconds, ($c1-$c0), (($c1-$c0)/($Seconds*10)), ($p.WorkingSet64/1MB), $p.Threads.Count, $p.HandleCount
$rows = foreach ($t in $p.Threads) { $d = $t.TotalProcessorTime.TotalMilliseconds - $(if ($t0.ContainsKey($t.Id)) { $t0[$t.Id] } else { 0 }); if ($d -gt 0) { [pscustomobject]@{ ms = [math]::Round($d,1); id = $t.Id; name = [ThreadNames]::Get([uint32]$t.Id) } } }
$out += $rows | Sort-Object ms -Descending | ForEach-Object { "  {0,7:N1} ms  thread {1,-6} {2}" -f $_.ms, $_.id, $_.name }
$out | Set-Content -Path (Join-Path $PSScriptRoot 'cpu-sample.txt') -Encoding utf8
$out
