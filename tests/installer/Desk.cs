// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// A desktop of the test's own, for tools/Test-Installer.ps1: the installer's pages are opened,
// read and clicked on it, and never shown. It is on a window station of its own, because Windows
// shows windows only of the interactive one (WinSta0): a second desktop on WinSta0 is never
// switched to, but what its windows paint can still end up on the screen's drawing surface. (The
// price: windows of such a station can't be drawn to a picture either.) Compiled by Add-Type
// (C# 5).
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public sealed class Desk : IDisposable
{
    delegate bool EnumProc(IntPtr window, IntPtr data);
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct StartupInfo
    {
        public int size; public string reserved, desktop, title; public int x, y, w, h, cw, ch, fill, flags; public short show, reserved2;
        public IntPtr reserved3, input, output, error;
    }
    [StructLayout(LayoutKind.Sequential)] struct ProcessInfo { public IntPtr process, thread; public int pid, tid; }

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateDesktopW(string name, IntPtr device, IntPtr mode, int flags, uint access, IntPtr security);
    [DllImport("user32.dll")] static extern bool CloseDesktop(IntPtr desk);
    [DllImport("user32.dll")] static extern bool SetThreadDesktop(IntPtr desk);
    [DllImport("user32.dll")] static extern bool EnumDesktopWindows(IntPtr desk, EnumProc proc, IntPtr data);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr window, EnumProc proc, IntPtr data);
    [DllImport("user32.dll")] static extern int GetWindowLongW(IntPtr window, int index);
    [DllImport("user32.dll")] static extern bool IsWindowEnabled(IntPtr window);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr window, StringBuilder text, int size);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr window, int msg, IntPtr wp, StringBuilder lp);
    [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr window, int msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll")] static extern IntPtr GetDlgItem(IntPtr window, int id);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool CreateProcessW(string exe, StringBuilder line, IntPtr pa, IntPtr ta, bool inherit, int flags, IntPtr env, string folder,
                                      ref StartupInfo si, out ProcessInfo pi);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateWindowStationW(string name, int flags, uint access, IntPtr security);
    [DllImport("user32.dll", SetLastError = true)] static extern bool SetProcessWindowStation(IntPtr station);
    [DllImport("user32.dll")] static extern IntPtr GetProcessWindowStation();
    [DllImport("user32.dll")] static extern bool CloseWindowStation(IntPtr station);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool GetUserObjectInformationW(IntPtr obj, int index, StringBuilder text, int size, out int needed);
    [StructLayout(LayoutKind.Sequential)] struct ObjectFlags { public int inherit, reserved, flags; }
    [DllImport("user32.dll", SetLastError = true)]
    static extern bool GetUserObjectInformationW(IntPtr obj, int index, out ObjectFlags flags, int size, out int needed);

    readonly string name = "LightswitchInstallerTest" + System.Diagnostics.Process.GetCurrentProcess().Id;
    readonly string full;
    readonly IntPtr desk, station, own;

    public Desk()
    {
        own = GetProcessWindowStation();
        // (without a name: only an administrator may give one)
        station = CreateWindowStationW(null, 0, 0x37F | 0xF0000 /* all access */, IntPtr.Zero);
        if (station == IntPtr.Zero)
            throw new Exception("CreateWindowStation failed (" + Marshal.GetLastWin32Error() + ")");
        int needed;
        ObjectFlags flags;
        if (!GetUserObjectInformationW(station, 1 /* UOI_FLAGS */, out flags, 12, out needed) || (flags.flags & 1 /* WSF_VISIBLE */) != 0)
            throw new Exception("The test's window station could be shown: not used");
        var text = new StringBuilder(256);
        if (!GetUserObjectInformationW(station, 2 /* UOI_NAME */, text, 512, out needed) || text.ToString().ToLowerInvariant() == "winsta0")
            throw new Exception("The test's window station is not its own: not used");
        full = text + "\\" + name;
        if (!SetProcessWindowStation(station))
            throw new Exception("SetProcessWindowStation failed (" + Marshal.GetLastWin32Error() + ")");
        try
        {
            desk = CreateDesktopW(name, IntPtr.Zero, IntPtr.Zero, 0, 0x10000000 /* GENERIC_ALL */, IntPtr.Zero);
            if (desk == IntPtr.Zero)
                throw new Exception("CreateDesktop failed (" + Marshal.GetLastWin32Error() + ")");
        }
        finally { SetProcessWindowStation(own); }
    }
    public void Dispose()
    {
        CloseDesktop(desk);
        CloseWindowStation(station);
    }

    // Windows are reached only from a thread on their own desktop
    T There<T>(Func<T> work)
    {
        T result = default(T);
        Exception problem = null;
        var thread = new Thread(() =>
        {
            try
            {
                if (!SetThreadDesktop(desk))
                    throw new Exception("SetThreadDesktop failed");
                result = work();
            }
            catch (Exception e) { problem = e; }
        });
        // (a thread takes a desktop of the station its process is on at that moment)
        SetProcessWindowStation(station);
        try
        {
            thread.Start();
            thread.Join();
        }
        finally { SetProcessWindowStation(own); }
        if (problem != null)
            throw problem;
        return result;
    }

    // Starts a program on this desktop, with this process's environment; gives its process id
    public int Start(string line, string folder)
    {
        var si = new StartupInfo();
        si.size = Marshal.SizeOf(typeof(StartupInfo));
        si.desktop = full;
        ProcessInfo pi;
        if (!CreateProcessW(null, new StringBuilder(line), IntPtr.Zero, IntPtr.Zero, false, 0, IntPtr.Zero, folder, ref si, out pi))
            throw new Exception("Not started (" + Marshal.GetLastWin32Error() + "): " + line);
        CloseHandle(pi.thread);
        CloseHandle(pi.process);
        return pi.pid;
    }

    static string Text(IntPtr window)
    {
        var text = new StringBuilder(4096);
        SendMessageW(window, 0x000D /* WM_GETTEXT */, (IntPtr)4096, text);
        return text.ToString();
    }

    // Windows keeps every window of a station that isn't shown hidden, whatever the program asked
    // for; what counts is whether the program shows the part inside its window
    static bool Shown(IntPtr part) { return (GetWindowLongW(part, -16 /* GWL_STYLE */) & 0x10000000 /* WS_VISIBLE */) != 0; }

    IntPtr Dialog()
    {
        IntPtr found = IntPtr.Zero;
        EnumDesktopWindows(desk, (window, data) =>
        {
            var c = new StringBuilder(64);
            GetClassNameW(window, c, 64);
            if (c.ToString() == "#32770")
                found = window;
            return found == IntPtr.Zero;
        }, IntPtr.Zero);
        return found;
    }

    // The visible texts of the window that is open, one a line; empty when none is
    public string Read()
    {
        return There(() =>
        {
            IntPtr dialog = Dialog();
            if (dialog == IntPtr.Zero)
                return "";
            var lines = new List<string>();
            lines.Add(Text(dialog));
            EnumChildWindows(dialog, (window, data) =>
            {
                string text = Text(window);
                if (Shown(window) && text != "")
                    lines.Add((IsWindowEnabled(window) ? "" : "(disabled) ") + text.Replace("\r\n", " / "));
                return true;
            }, IntPtr.Zero);
            return string.Join("\n", lines.ToArray());
        });
    }

    // Presses the button (or box) with this number; 0: the one with this text
    public bool Press(int id, string label)
    {
        return There(() =>
        {
            IntPtr dialog = Dialog(), button = id != 0 && dialog != IntPtr.Zero ? GetDlgItem(dialog, id) : IntPtr.Zero;
            if (id == 0 && dialog != IntPtr.Zero)
                EnumChildWindows(dialog, (window, data) =>
                {
                    if (Shown(window) && Text(window).Replace("&", "") == label)
                        button = window;
                    return button == IntPtr.Zero;
                }, IntPtr.Zero);
            if (button == IntPtr.Zero || !IsWindowEnabled(button) || !Shown(button))
                return false;
            return PostMessageW(button, 0x00F5 /* BM_CLICK */, IntPtr.Zero, IntPtr.Zero);
        });
    }
}
