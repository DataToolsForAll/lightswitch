Lightswitch
===========

Lightswitch is a small Windows tray program: an HDR switch, a brightness slider for every
display, a Night light switch and your PC's RGB lighting in one flyout, and a stats page for
the Lian Li Universal Screen. It is free and open source (GPL, version 3 or later). Made by
Data Tools for All.

The project, with its documents, its releases and its issues:

    https://github.com/DataToolsForAll/lightswitch

There you find what it is and what it works with (README.md), how to use it
(docs/GUIDE.md), what runs with which rights and what it writes where
(docs/HOW-IT-USES-RIGHTS.md), devices and the self-test report (docs/DEVICES.md) and what
changed (CHANGELOG.md). Questions and problems: open an issue there,
or write to support@datatoolsforall.com.

The files
---------

Lightswitch.exe          the tray program
lsw.exe                  the command-line tool: HDR, scenes, lights and brightness (lsw --help)
lsw-sensors.exe          the sensor helper, only in the installed copy
libusb-1.0.dll           a USB library Lightswitch.exe needs for the Lian Li devices
LICENSE.txt              the licence: GNU General Public License, version 3
THIRD-PARTY-NOTICES.txt  the licences of the parts that come from other projects
CREDITS.md               whose work Lightswitch builds on

Portable copy: extract all the files to one folder first. Run from inside the zip, or copied
out on its own, Lightswitch.exe starts without the Lian Li devices.

Removing it
-----------

Installed copy: Settings > Apps > Installed apps > Lightswitch > Uninstall.

Portable copy: if you ticked "Start when signing in" in its Settings menu, untick it, then quit
Lightswitch from its menu and delete this folder.

Both leave your settings and the log. To remove them too, delete the registry key
HKEY_CURRENT_USER\Software\Lightswitch and the folder %LOCALAPPDATA%\Lightswitch. Two more
folders exist only if they were used: %APPDATA%\Lightswitch, if you put the Alienware AW2725QF
key file or a translation there, and %TEMP%\Lightswitch, if the self-test ever wrote its report
there.
