; The installer's own texts for PortugueseBR (the rest of its windows is NSIS' own and translated there).
; To translate one, change what is in quotes and take away "; not translated yet" behind it.
; What starts with $ or ${ stands for a name or a number and stays; $\r$\n is a new line, $\" a quotation mark.
; Lines with ; are written anew by tools/lang.py.

; ---- The pages ----

; the title of the first page
${Text} WelcomeTitle "Welcome to ${NAME} ${VERSION}" ; not translated yet

; the first page; at most 500 characters
${Text} WelcomeNew "${NAME} puts brightness, HDR, sound devices and your PC's lighting in the notification area, next to the clock.$\r$\n$\r$\nNothing about your lighting changes until you switch a device on. The program never runs with administrator rights; only this installer needs them." ; not translated yet

${Text} WelcomeSame "${NAME} ${VERSION} is installed already. This installs it again in the same folder.$\r$\n$\r$\nYour settings and scenes stay as they are." ; not translated yet

; $0: the version that is installed
${Text} WelcomeUpdate "${NAME} version $0 is installed. This replaces it with version ${VERSION} in the same folder.$\r$\n$\r$\nYour settings and scenes stay as they are." ; not translated yet

; below one of the three above; at most 350 characters
${Text} WelcomeUnsigned "This file is not code-signed yet, so Windows shows its publisher as unknown. To check it, compare its SHA-256 with the one on the release page: github.com/DataToolsForAll/lightswitch/releases" ; not translated yet

${Text} ComponentsTop "Tick the shortcuts you want. ${NAME} itself is always installed." ; not translated yet

; instead of the one above when a version is installed; "Install" is the button below, as NSIS names it in your language (InstallBtn in its .nlf file)
${Text} ComponentsTopUpdate "Tick the shortcuts you want. Click Install to start: ${NAME} is closed first if it is running." ; not translated yet

; the three boxes on that page
${Text} SectionMain "${NAME} (required)" ; not translated yet

${Text} SectionStartMenu "Start menu shortcut" ; not translated yet

${Text} SectionDesktop "Desktop shortcut" ; not translated yet

${Text} DirectoryTop "${NAME} is installed for everyone who uses this PC, in a folder of its own directly inside Program Files.$\r$\n$\r$\nYou can click Install once the folder below is one that doesn't exist yet." ; not translated yet

; the title of the page when the installation has stopped
${Text} StoppedTitle "Nothing was installed" ; not translated yet

${Text} StoppedText "Everything is as it was before. You can run this installer again." ; not translated yet

; the last page; the sun is the program's icon
${Text} FinishText "${NAME} ${VERSION} is installed. It lives next to the clock; if its sun isn't there, click the small arrow beside the clock.$\r$\n$\r$\nClick the sun for brightness, HDR, sound and lighting. Right-click it for the menu." ; not translated yet

; a box to tick on the last page
${Text} FinishStart "Start ${NAME} now" ; not translated yet

; the uninstaller's first page
${Text} UninstallTop "${NAME} will be removed from the folder below. Your settings and the log stay; at the end you are told where they are." ; not translated yet

; ---- Questions and notes ----

${Text} OnlyOneOpen "Another installer or uninstaller of ${NAME} is open. Finish or close that one first." ; not translated yet

${Text} WindowsTooOld "${NAME} needs 64-bit Windows 10, version 1803 or newer, or Windows 11." ; not translated yet

${Text} CloseIt "${NAME} is running. Click OK to close it and continue." ; not translated yet

${Text} StillRunning "${NAME} is still running (perhaps for another user of this PC).$\r$\n$\r$\nQuit it from its icon's menu, then click Retry." ; not translated yet

${Text} FolderNotAllowed "${NAME} installs into its own folder directly inside a Program Files folder only.$\r$\n$\r$\nIf an earlier version is installed somewhere else, uninstall it first." ; not translated yet

; $INSTDIR: the folder
${Text} FolderExists "$INSTDIR already exists. Choose a new folder for ${NAME}." ; not translated yet

; $1: the drive ("C:"), $2: a number
${Text} NoRoom "There isn't enough free space on $1. ${NAME} needs $2 MB.$\r$\n$\r$\nNothing was changed. Free up some space, then run this installer again." ; not translated yet

; $R1: a file's name
${Text} FileInUse "Another program is using $R1, so it can't be replaced.$\r$\n$\r$\nClose that program and click Retry, or click Cancel to keep things as they were." ; not translated yet

; ---- What the list of steps says ("Show details") ----

; $R1: a file's name
${Text} FileNotReplaced "$R1 could not be replaced. Everything is as it was before." ; not translated yet

; ${UPDATE}: a folder
${Text} UpdateInUse "Another program is using a file in ${UPDATE}. Close it, then run this installer again." ; not translated yet

; $0, $1: numbers; "Memory temperatures and CPU fan" as in the program's menu
${Text} AccessListNotSet "The install folder's access list could not be set ($0, $1); Memory temperatures and CPU fan will refuse to install" ; not translated yet

; $0: a number
${Text} HelperNotBack "Sensor helper (Memory temperatures and CPU fan) could not be installed again ($0)" ; not translated yet

${Text} HelperBack "Sensor helper (Memory temperatures and CPU fan) installed again" ; not translated yet

; ---- The shortcuts ----

; what a shortcut says when the mouse is over it
${Text} ShortcutComment "HDR, brightness and lighting control" ; not translated yet

; ---- Uninstalling ----

; $R0: a folder; "Settings > Apps" as Windows calls them
${Text} WrongUninstaller "This uninstaller does not belong to the ${NAME} installed in $R0, so it does nothing.$\r$\n$\r$\nTo uninstall ${NAME}, use Settings > Apps." ; not translated yet

${Text} NotRegistered "${NAME} is not registered as installed, and this uninstaller is not in a folder directly inside Program Files, so it does nothing." ; not translated yet

; the name in brackets and the command stay as they are; at most 1000 characters
${Text} TaskNotRemoved "The sensor helper's scheduled task (Lightswitch memory sensors) could not be removed, so ${NAME} was not uninstalled: its files and its entry in Settings > Apps are kept.$\r$\n$\r$\nRun the uninstall again. If it fails again, remove the task in a command prompt run as administrator with$\r$\n  schtasks /Delete /TN $\"Lightswitch memory sensors$\" /F$\r$\nand then uninstall." ; not translated yet

${Text} FansMayStay "The mainboard's fan chip did not answer, so some fans may still run at the speed ${NAME} set.$\r$\n$\r$\nRestart the PC to give them back to the mainboard." ; not translated yet

; at most 1000 characters
${Text} Removed "${NAME} has been removed.$\r$\n$\r$\nYour settings and the log were left in place. To remove them as well, delete:$\r$\n  - the registry key HKEY_CURRENT_USER\Software\Lightswitch$\r$\n  - the folder %LOCALAPPDATA%\Lightswitch$\r$\n  - if they exist, the folders %APPDATA%\Lightswitch (an Alienware key file you copied) and %TEMP%\Lightswitch (a self-test report)$\r$\n(for each account that used ${NAME})." ; not translated yet
