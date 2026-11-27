# Lists kernel named objects (mutexes, events, sections) whose name mentions Razer/Chroma/Synapse,
# in the Global and the current session's BaseNamedObjects directories, plus Razer processes and
# services. Read-only. Report: razer-objects.txt next to this script.
Add-Type -TypeDefinition @"
using System; using System.Runtime.InteropServices; using System.Collections.Generic;
public static class ObjDir {
 [StructLayout(LayoutKind.Sequential)] struct UNICODE_STRING { public ushort Length; public ushort MaximumLength; public IntPtr Buffer; }
 [StructLayout(LayoutKind.Sequential)] struct OBJECT_ATTRIBUTES { public int Length; public IntPtr RootDirectory; public IntPtr ObjectName; public uint Attributes; public IntPtr SecurityDescriptor; public IntPtr SecurityQualityOfService; }
 [StructLayout(LayoutKind.Sequential)] struct ODI { public UNICODE_STRING Name; public UNICODE_STRING TypeName; }
 [DllImport("ntdll.dll")] static extern int NtOpenDirectoryObject(out IntPtr h, uint access, ref OBJECT_ATTRIBUTES oa);
 [DllImport("ntdll.dll")] static extern int NtQueryDirectoryObject(IntPtr h, IntPtr buf, int len, bool single, bool restart, ref uint ctx, out uint retLen);
 [DllImport("ntdll.dll")] static extern int NtClose(IntPtr h);
 public static List<string> List(string path) {
  var result = new List<string>();
  var us = new UNICODE_STRING(); us.Buffer = Marshal.StringToHGlobalUni(path); us.Length = (ushort)(path.Length*2); us.MaximumLength = (ushort)(us.Length+2);
  IntPtr pus = Marshal.AllocHGlobal(Marshal.SizeOf(us)); Marshal.StructureToPtr(us, pus, false);
  var oa = new OBJECT_ATTRIBUTES(); oa.Length = Marshal.SizeOf(oa); oa.ObjectName = pus; oa.Attributes = 0x40;
  IntPtr h; int st = NtOpenDirectoryObject(out h, 1, ref oa);
  if (st != 0) { result.Add("open failed 0x"+st.ToString("x")); return result; }
  int len = 1<<16; IntPtr buf = Marshal.AllocHGlobal(len); uint ctx = 0; bool restart = true;
  while (true) {
   uint ret; st = NtQueryDirectoryObject(h, buf, len, false, restart, ref ctx, out ret); restart = false;
   if (st != 0 && st != 0x105) break;
   int sz = Marshal.SizeOf(typeof(ODI));
   for (int i=0;;i++) { var e = (ODI)Marshal.PtrToStructure(new IntPtr(buf.ToInt64() + i*sz), typeof(ODI)); if (e.Name.Buffer == IntPtr.Zero) break;
     result.Add(Marshal.PtrToStringUni(e.TypeName.Buffer, e.TypeName.Length/2) + "`t" + Marshal.PtrToStringUni(e.Name.Buffer, e.Name.Length/2)); }
   if (st == 0) break;
  }
  NtClose(h); return result;
 }
}
"@
$sid = (Get-Process -Id $pid).SessionId
$out = @()
foreach ($dir in "\BaseNamedObjects", "\Sessions\$sid\BaseNamedObjects") {
    $all = [ObjDir]::List($dir)
    $out += "== $dir ($($all.Count) objects)"
    $out += $all | Where-Object { $_ -match 'razer|rz|chroma|synapse|openrgb' } | Sort-Object
    $out += "-- all Mutants in $dir --"
    $out += $all | Where-Object { $_ -like 'Mutant*' } | Sort-Object
}
$out += "== Razer processes/services"
$out += Get-Process | Where-Object { $_.Name -match 'razer|rz' } | ForEach-Object { "{0,-28} pid {1,-6} session {2}" -f $_.Name, $_.Id, $_.SessionId }
$out += Get-Service | Where-Object { $_.Name -match 'razer|rz' } | ForEach-Object { "{0,-40} {1}" -f $_.Name, $_.Status }
$out | Set-Content -Path (Join-Path $PSScriptRoot 'razer-objects.txt') -Encoding utf8
$out
