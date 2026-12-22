; Lightswitch Windows installer (NSIS 3). Built by tools/Build-Release.ps1, which passes:
;   /DVERSION=<product version>  /DVERSION4=<file version, four numbers>  /DSTAGE=<folder with the built files>
;   /DSRC=<repository root>  /DOUTFILE=<installer path>  and /DSIGNED=1 when the files are signed
; By hand, from the repository root after a build in out\ (files staged in out\stage):
;   makensis /DVERSION=0.9.0 /DVERSION4=0.9.0.0 "/DSTAGE=$PWD\out\stage" "/DSRC=$PWD" "/DOUTFILE=$PWD\out\Lightswitch-0.9.0-Setup.exe" installer\Lightswitch.nsi
; (PowerShell; full paths, because makensis resolves relative ones from the script's folder)
;
; Per-machine install into a new folder directly inside Program Files (one UAC prompt), upgrade
; in place in the installed version's folder (no folder choice then). Installs the tray
; program, the command-line tool, the memory sensor helper, libusb-1.0.dll and the licence files,
; an entry in Apps & features and, as chosen, Start menu and desktop shortcuts.
;
; What runs with this installer's rights, and what it never does:
;  - Lightswitch.exe is never run from here with administrator rights (it refuses them); the
;    finish page starts it through Explorer, as the signed-in user. A silent run starts it the
;    same way only when it closed a running copy, and never as SYSTEM or in session 0.
;  - lsw-sensors.exe (the helper) is run with its fixed verbs only: "uninstall" before its file is
;    replaced or removed, and "install" again after an upgrade when it was installed before
;    (decided from HKLM, which only administrators can write; never from anything per-user).
;    On an upgrade, "uninstall" runs only from the installed version's folder as HKLM records
;    it, never from a folder this installer hasn't made administrators-only.
;  - The uninstaller works only on the installation HKLM records: run from any other folder (a
;    copy of it, say) it stops before anything is closed, run or deleted. When HKLM records
;    none, it goes on only from a folder directly inside Program Files, and runs no helper.
;  - Nothing in a user's folders is deleted, moved or opened for writing. The uninstaller leaves
;    each account's settings and log in place and says where they are.
;  - The install folder gets an explicit access list: SYSTEM and Administrators full control,
;    Users and app packages read and run; owner Administrators.
;
; Exit codes (a silent run has no other way to say what happened): 0 installed, 1 cancelled, 2
; the folder was refused, 3 this Windows is too old or 32-bit, 4 another installer or uninstaller
; of Lightswitch is open (nothing was done), 5 Lightswitch was still running and could not be
; closed, 6 installed, but the sensor helper that was on before could not be installed again
; (Memory temperatures and CPU fan stay off until it is switched on again in the menu), 8 a file
; was in use or could not be written (what was there before is there again, whole), 9 not enough
; room on the drive (nothing was changed). The uninstaller: 0 removed, 1
; cancelled, 2 it is not the registered installation's (nothing was done), 4 and 5 as above, 7 the
; sensor helper's task could not be removed (nothing was removed; it can be run again). These
; reach only a caller that runs it as "Uninstall.exe /S _?=<install folder>", which waits:
; started without _?= (as Settings > Apps and QuietUninstallString do), it starts a copy of
; itself in the temporary folder and returns at once.

Unicode true
ManifestDPIAware true
SetCompressor /SOLID lzma
RequestExecutionLevel admin

!ifndef VERSION
  !error "VERSION, VERSION4, STAGE, SRC and OUTFILE must be defined on the command line"
!endif

; Names the program uses (see common/AppIds.h)
!define NAME "Lightswitch"
!define EXE "Lightswitch.exe"
!define CLI "lsw.exe"
!define HELPER "lsw-sensors.exe"
!define MACHINE_KEY "SOFTWARE\Lightswitch"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\Lightswitch"
!define WINDOW_CLASS "LightswitchWindow"
!define RUN_KEY "Software\Microsoft\Windows\CurrentVersion\Run"
!define RUN_VALUE "Lightswitch"
; Where Task Manager marks a Run entry as switched off
!define STARTUP_KEY "Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run"
; What comes before an account's key in HKEY_USERS (nothing)
!define USERS_KEY ""
; Held while an installer or uninstaller of Lightswitch is open, in any session
!define SETUP_MUTEX "Global\LightswitchSetup"
; The first build of Windows 10 version 1803 (winbuild::Minimum in common/WinBuild.h)
!define WINDOWS_BUILD 17134
; The tray program's Quit command (CMD_QUIT in Lightswitch/ResourceIds.h)
!define CMD_QUIT 0x4001

Name "${NAME} ${VERSION}"
OutFile "${OUTFILE}"
BrandingText "${NAME} ${VERSION}"
InstallDir "$PROGRAMFILES64\${NAME}"

; Version information: the same product name, product version and file version as the
; executables (Build-Release.ps1 passes the values CMake wrote to version-info.txt), and the
; same company and copyright as build/Version.cmake
VIProductVersion "${VERSION4}"
VIFileVersion "${VERSION4}"
VIAddVersionKey "ProductName" "${NAME}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileDescription" "${NAME} installer"
VIAddVersionKey "FileVersion" "${VERSION4}"
VIAddVersionKey "CompanyName" "Data Tools for All"
VIAddVersionKey "LegalCopyright" "Copyright (C) 2026 Data Tools for All and Lightswitch contributors. GPL-3.0-or-later."

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"
!include "WinVer.nsh"
!include "FileFunc.nsh"
!include "StrFunc.nsh"
${StrStr}
${UnStrStr}

!define MUI_ICON "${SRC}\Lightswitch\icons\app.ico"
!define MUI_UNICON "${SRC}\Lightswitch\icons\app.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEFINISHPAGE_BITMAP "${SRC}\installer\side.bmp"
!define MUI_WELCOMEPAGE_TITLE "Welcome to ${NAME} ${VERSION}"
!define MUI_WELCOMEPAGE_TEXT "$WelcomeText"
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_FUNCTION StartNow
!define MUI_FINISHPAGE_RUN_TEXT "Start ${NAME} now"
!define MUI_FINISHPAGE_TEXT_LARGE
!define MUI_FINISHPAGE_TEXT "${NAME} ${VERSION} is installed. It lives next to the clock; if its sun isn't there, click the small arrow beside the clock.$\r$\n$\r$\nClick the sun for brightness, HDR, sound and lighting. Right-click it for the menu."
!define MUI_DIRECTORYPAGE_TEXT_TOP "${NAME} is installed for everyone who uses this PC, in a folder of its own directly inside Program Files.$\r$\n$\r$\nYou can click Install once the folder below is one that doesn't exist yet."
!define MUI_UNCONFIRMPAGE_TEXT_TOP "${NAME} will be removed from the folder below. Your settings and the log stay; at the end you are told where they are."

!define MUI_COMPONENTSPAGE_NODESC
!define MUI_COMPONENTSPAGE_TEXT_TOP "Tick the shortcuts you want. ${NAME} itself is always installed."

; What the first page says (SetWelcomeText)
Var WelcomeText

!insertmacro MUI_PAGE_WELCOME
!define MUI_PAGE_CUSTOMFUNCTION_SHOW ComponentsShown
!insertmacro MUI_PAGE_COMPONENTS
; Not shown on an upgrade (see SkipDirOnUpgrade)
!define MUI_PAGE_CUSTOMFUNCTION_PRE SkipDirOnUpgrade
!insertmacro MUI_PAGE_DIRECTORY
!define MUI_INSTFILESPAGE_ABORTHEADER_TEXT "Nothing was installed"
!define MUI_INSTFILESPAGE_ABORTHEADER_SUBTEXT "Everything is as it was before. You can run this installer again."
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

; Only one installer or uninstaller at a time: a second one (a double click too many, or winget's
; while this one waits for an answer) would take the files the first is replacing for those of an
; install that was cut off. Windows ends the hold with the process.
!macro OnlyOne un
Function ${un}OnlyOne
  System::Call 'kernel32::CreateMutexW(p 0, i 0, w "${SETUP_MUTEX}") p .r1 ?e'
  Pop $0
  ; ERROR_ALREADY_EXISTS; ERROR_ACCESS_DENIED: another account's
  ${If} $0 = 183
  ${OrIf} $0 = 5
    MessageBox MB_OK|MB_ICONEXCLAMATION "Another installer or uninstaller of ${NAME} is open. Finish or close that one first." /SD IDOK
    SetErrorLevel 4
    Abort
  ${EndIf}
FunctionEnd
!macroend
!insertmacro OnlyOne ""
!insertmacro OnlyOne "un."

; Sets $0 to 1 when the installed Lightswitch.exe is running, in any session: an executable
; that is running cannot be opened for writing. (Decided by the file itself, so no other
; program can pretend to be it.)
!macro IsRunning un
Function ${un}IsRunning
  StrCpy $0 0
  ${IfNot} ${FileExists} "$INSTDIR\${EXE}"
    Return
  ${EndIf}
  System::Call 'kernel32::CreateFileW(w "$INSTDIR\${EXE}", i 0x40000000, i 7, p 0, i 3, i 0x80, p 0) p.r1 ?e'
  Pop $2
  ${If} $1 = -1
    ${If} $2 = 32
      StrCpy $0 1
    ${EndIf}
  ${Else}
    System::Call 'kernel32::CloseHandle(p r1)'
  ${EndIf}
FunctionEnd
!macroend
!insertmacro IsRunning ""
!insertmacro IsRunning "un."

; Set to 1 when AskToQuit has asked a running copy to quit (a silent upgrade starts it again)
Var AskedToQuit

; Looks through the windows of the program's class in this session: $3 is the next one after $3
; (0 at first and at the end), $6 its process id and $7 the program file it belongs to
!macro NextWindow un
Function ${un}NextWindow
  StrCpy $7 ""
  FindWindow $3 "${WINDOW_CLASS}" "" 0 $3
  ${If} $3 = 0
    Return
  ${EndIf}
  System::Call 'user32::GetWindowThreadProcessId(p r3, *i .r6)'
  System::Call 'kernel32::OpenProcess(i 0x1000, i 0, i r6) p.r5'
  ${If} $5 P<> 0
    System::Call 'kernel32::QueryFullProcessImageNameW(p r5, i 0, w .r7, *i ${NSIS_MAX_STRLEN})'
    System::Call 'kernel32::CloseHandle(p r5)'
  ${EndIf}
FunctionEnd
!macroend
!insertmacro NextWindow ""
!insertmacro NextWindow "un."

; Asks the copies of the installed Lightswitch.exe in this session to quit: only windows of its
; class whose process runs exactly that file
!macro AskToQuit un
Function ${un}AskToQuit
  StrCpy $3 0
  next:
    Call ${un}NextWindow
    ${If} $3 = 0
      Return
    ${EndIf}
    ${If} $7 == "$INSTDIR\${EXE}"
      System::Call 'user32::PostMessageW(p r3, i 0x111, p ${CMD_QUIT}, p 0)'
      StrCpy $AskedToQuit 1
    ${EndIf}
    Goto next
FunctionEnd
!macroend
!insertmacro AskToQuit ""
!insertmacro AskToQuit "un."

; A running copy is asked to quit (it hands its devices back first) and given 10 s. One that
; doesn't (or runs in another user's session) is left to the user: Retry or Cancel.
!macro CloseRunning un
Function ${un}CloseRunning
  Call ${un}IsRunning
  ${If} $0 = 0
    Return
  ${EndIf}
  ${IfNot} ${Silent}
    MessageBox MB_OKCANCEL|MB_ICONINFORMATION "${NAME} is running. Click OK to close it and continue." IDOK +3
    SetErrorLevel 1
    Abort
  ${EndIf}
  retry:
  Call ${un}AskToQuit
  StrCpy $4 0
  wait:
    Sleep 500
    Call ${un}IsRunning
    ${If} $0 = 0
      Return
    ${EndIf}
    IntOp $4 $4 + 1
    IntCmp $4 20 0 wait 0
  ${If} ${Silent}
    SetErrorLevel 5
    Abort
  ${EndIf}
  MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "${NAME} is still running (perhaps for another user of this PC).$\r$\n$\r$\nQuit it from its icon's menu, then click Retry." IDRETRY retry
  SetErrorLevel 1
  Abort
FunctionEnd
!macroend
!insertmacro CloseRunning ""
!insertmacro CloseRunning "un."

; Waits until the file $R1 can be opened for writing, at most 10 s. The helper's "uninstall"
; stops its task, and Windows may hold the stopped program's file a moment longer: replacing
; or deleting it at once then failed with "Error opening file for writing".
!macro WaitWritable un
Function ${un}WaitWritable
  StrCpy $4 0
  again:
    ${IfNot} ${FileExists} "$R1"
      Return
    ${EndIf}
    System::Call 'kernel32::CreateFileW(w "$R1", i 0x40000000, i 7, p 0, i 3, i 0x80, p 0) p.r1 ?e'
    Pop $2
    ${If} $1 <> -1
      System::Call 'kernel32::CloseHandle(p r1)'
      Return
    ${EndIf}
    ${If} $2 <> 32
      Return ; not "in use": whatever it is, the step that needs the file reports it
    ${EndIf}
    Sleep 250
    IntOp $4 $4 + 1
    IntCmp $4 40 0 again 0
FunctionEnd
!macroend
!insertmacro WaitWritable ""
!insertmacro WaitWritable "un."

; $0 = 1 when $INSTDIR, made into a full path, is a folder directly inside a Program Files
; folder, has no ".." in it and is not itself a link. Never Program Files itself, and never a
; folder deeper down: the access list below is set on the whole tree, and only Program Files
; itself is sure to let no user create or replace the folder before that. (Only a first test:
; the helper checks the real permissions before it does anything.)
!macro StrStrFor un out in find
  !if "${un}" == "un."
    ${UnStrStr} ${out} "${in}" "${find}"
  !else
    ${StrStr} ${out} "${in}" "${find}"
  !endif
!macroend
!macro InProgramFiles un
Function ${un}InProgramFiles
  StrCpy $0 0
  !insertmacro StrStrFor "${un}" $1 "$INSTDIR" ".."
  ${If} $1 != ""
    Return
  ${EndIf}
  System::Call 'kernel32::GetFullPathNameW(w "$INSTDIR", i ${NSIS_MAX_STRLEN}, w .r3, p 0) i.r4'
  ${If} $4 = 0
    Return
  ${EndIf}
  ${If} ${FileExists} "$3\*.*"
    System::Call 'kernel32::GetFileAttributesW(w "$3") i.r5'
    IntOp $5 $5 & 0x400
    ${If} $5 <> 0
      Return
    ${EndIf}
  ${EndIf}
  ; Something after the Program Files folder, with no further "\" in it
  StrLen $1 "$PROGRAMFILES64\"
  StrCpy $2 "$3\" $1
  StrCpy $6 "$3" "" $1
  ${If} $2 == "$PROGRAMFILES64\"
  ${AndIf} $6 != ""
    !insertmacro StrStrFor "${un}" $7 $6 "\"
    ${If} $7 == ""
      StrCpy $0 1
    ${EndIf}
  ${EndIf}
  StrLen $1 "$PROGRAMFILES32\"
  StrCpy $2 "$3\" $1
  StrCpy $6 "$3" "" $1
  ${If} $2 == "$PROGRAMFILES32\"
  ${AndIf} $6 != ""
    !insertmacro StrStrFor "${un}" $7 $6 "\"
    ${If} $7 == ""
      StrCpy $0 1
    ${EndIf}
  ${EndIf}
FunctionEnd
!macroend
!insertmacro InProgramFiles ""
!insertmacro InProgramFiles "un."

; $0 = 1 when $INSTDIR is the folder of the installed version (recorded in HKLM, which only
; administrators can write) or does not exist yet. Any other folder that already exists, such
; as Common Files or another product's folder, is refused: its tree would be re-owned and its
; access list replaced, and whatever a user could put in it would be run or kept by this
; installer. A new folder directly inside Program Files can't be made or changed by a user
; before the installer creates it.
Function NewOrInstalledFolder
  StrCpy $0 1
  ReadRegStr $1 HKLM "${UNINST_KEY}" "InstallLocation"
  ${If} $1 != ""
  ${AndIf} $1 == $INSTDIR
    Return
  ${EndIf}
  ${If} ${FileExists} "$INSTDIR"
  ${OrIf} ${FileExists} "$INSTDIR\*.*"
    StrCpy $0 0
  ${EndIf}
FunctionEnd

; An upgrade stays in the installed version's folder (.onInit has set $INSTDIR to it): a move
; would leave the old folder, and the old helper's task, behind
Function SkipDirOnUpgrade
  ReadRegStr $0 HKLM "${UNINST_KEY}" "InstallLocation"
  ${If} $0 != ""
    Abort
  ${EndIf}
FunctionEnd

; Every file that is installed: the macro named is inserted once for each
!macro EachFile DO
  !insertmacro ${DO} "${EXE}"
  !insertmacro ${DO} "${CLI}"
  !insertmacro ${DO} "${HELPER}"
  !insertmacro ${DO} "libusb-1.0.dll"
  !insertmacro ${DO} "LICENSE.txt"
  !insertmacro ${DO} "THIRD-PARTY-NOTICES.txt"
  !insertmacro ${DO} "CREDITS.md"
  !insertmacro ${DO} "README.txt"
  !insertmacro ${DO} "Uninstall.exe"
!macroend

; The files are replaced all or none. The new ones are first written into the folder "update"
; inside the install folder (as closed to users as that is), so a full disk or a scanner that
; holds one stops the install before anything was touched. Then each old file is moved there
; (<name>.old) and the new one takes its place; when one can't be, all are moved back.
!define UPDATE "$INSTDIR\update"
; A file there from the moment all are replaced until the old ones are deleted: an install that is
; cut off in between must not bring back those of the old ones that are left
!define ALL_REPLACED "${UPDATE}\all-replaced"

; The new file named is on the disk, not only in Windows' cache: when the PC goes off a moment
; later, the old one is gone already
!macro FlushOne NAME
  System::Call 'kernel32::CreateFileW(w "${UPDATE}\${NAME}", i 0x40000000, i 7, p 0, i 3, i 0x80, p 0) p.r1'
  ${If} $1 P<> -1
    System::Call 'kernel32::FlushFileBuffers(p r1)'
    System::Call 'kernel32::CloseHandle(p r1)'
  ${EndIf}
!macroend

; $0 = 1 when the file named $R1 is in its place now. One another program holds is tried for 10 s.
Function PutInPlace
  retry:
  StrCpy $4 0
  again:
    ClearErrors
    ${If} ${FileExists} "$INSTDIR\$R1"
      ; (one that UndoUpdate couldn't move back is still the one to go back to)
      ${If} ${FileExists} "${UPDATE}\$R1.old"
        Delete "$INSTDIR\$R1"
      ${Else}
        Rename "$INSTDIR\$R1" "${UPDATE}\$R1.old"
      ${EndIf}
    ${EndIf}
    ${IfNot} ${Errors}
      Rename "${UPDATE}\$R1" "$INSTDIR\$R1"
      ${IfNot} ${Errors}
        StrCpy $0 1
        Return
      ${EndIf}
    ${EndIf}
    Sleep 250
    IntOp $4 $4 + 1
    IntCmp $4 40 0 again 0
  MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "Another program is using $R1, so it can't be replaced.$\r$\n$\r$\nClose that program and click Retry, or click Cancel to keep things as they were." /SD IDCANCEL IDRETRY retry
  StrCpy $0 0
FunctionEnd

; The file named $R1 is the old one again, when it was replaced, and the new one is gone
Function PutBack
  ${If} ${FileExists} "${UPDATE}\$R1.old"
    StrCpy $4 0
    again:
      Rename "$INSTDIR\$R1" "${UPDATE}\$R1"
      ClearErrors
      Rename "${UPDATE}\$R1.old" "$INSTDIR\$R1"
      ${If} ${Errors}
        Sleep 250
        IntOp $4 $4 + 1
        IntCmp $4 40 0 again 0
      ${EndIf}
      ; (the old one can't be moved back: the new one is better than none)
      ${IfNot} ${FileExists} "$INSTDIR\$R1"
        Rename "${UPDATE}\$R1" "$INSTDIR\$R1"
      ${EndIf}
  ${EndIf}
  Delete "${UPDATE}\$R1"
FunctionEnd

; The old file named $R1 goes for good. One still in use (${CLI} running in a console, say) goes
; at the next restart; it has another name until then, so that nothing puts it back (a number of
; its own: the one of the update before may be in use still).
Function DropOld
  Delete "${UPDATE}\$R1.old"
  StrCpy $4 0
  ${DoWhile} ${FileExists} "${UPDATE}\$R1.old"
    IntOp $4 $4 + 1
    ClearErrors
    Rename "${UPDATE}\$R1.old" "${UPDATE}\$R1.$4.gone"
    ${IfNot} ${Errors}
      Delete /REBOOTOK "${UPDATE}\$R1.$4.gone"
      ${ExitDo}
    ${EndIf}
    ; (a number that is taken, or a scanner that holds the file: at most 10 s)
    ${If} $4 = 40
      ${ExitDo}
    ${EndIf}
    Sleep 250
  ${Loop}
FunctionEnd

!macro PutBackOne NAME
  StrCpy $R1 "${NAME}"
  Call PutBack
!macroend
; (used in a section: a file that can't be put in its place ends the install. What was there is
; brought back now: with pages, .onInstFailed runs only when the user closes the window.)
!macro PutInPlaceOne NAME
  StrCpy $R1 "${NAME}"
  Call PutInPlace
  ${If} $0 = 0
    Call TakeBack
    Abort "${NAME} could not be replaced. Everything is as it was before."
  ${EndIf}
!macroend
!macro DropOldOne NAME
  StrCpy $R1 "${NAME}"
  Call DropOld
!macroend

!macro DeleteUpdateOne NAME
  Delete /REBOOTOK "${UPDATE}\${NAME}"
  Delete /REBOOTOK "${UPDATE}\${NAME}.old"
!macroend

; Back to what was there before this install, or before one that was cut off (the PC went off)
Function UndoUpdate
  SetOutPath "$INSTDIR"
  !insertmacro EachFile PutBackOne
  Delete "${UPDATE}\*.gone"
  RMDir "${UPDATE}"
FunctionEnd

; The new files are all in their places: the old ones go
Function DropAllOld
  !insertmacro EachFile DropOldOne
  ; (one that couldn't even be renamed is still none to go back to)
  ${IfNot} ${FileExists} "${UPDATE}\*.old"
    Delete "${ALL_REPLACED}"
  ${EndIf}
  Delete "${UPDATE}\*.gone"
  RMDir /REBOOTOK "${UPDATE}"
  ; (what waits for a restart is an old file under another name: no reason to ask for one)
  SetRebootFlag false
FunctionEnd

; On an upgrade the next page is the installing itself, so the button says so
Function ComponentsShown
  ReadRegStr $0 HKLM "${UNINST_KEY}" "InstallLocation"
  ${If} $0 != ""
    SendMessage $mui.ComponentsPage.Text ${WM_SETTEXT} 0 "STR:Tick the shortcuts you want. Click Install to start: ${NAME} is closed first if it is running."
    GetDlgItem $0 $HWNDPARENT 1
    SendMessage $0 ${WM_SETTEXT} 0 "STR:$(^InstallBtn)"
  ${EndIf}
FunctionEnd

; 1 while an upgrade has taken the sensor helper's task away and not put it back yet
Var HelperWasOn

; 1 while the files are being replaced
Var Replacing

; The install stopped in between, at a file another program holds or one that can't be written:
; the old files are put back; the helper that is there goes on, rather than being off without a
; word (and off for the next upgrade too); and the copy that was closed starts again. Of a first
; install nothing stays, so the next one finds a new folder again. (May run twice: the second time
; it only tries again what didn't work.)
Function TakeBack
  ${If} $Replacing = 1
    SetErrorLevel 8
    Call UndoUpdate
    ReadRegStr $0 HKLM "${UNINST_KEY}" "DisplayVersion"
    ${If} $0 == ""
    ${AndIfNot} ${FileExists} "$INSTDIR\${EXE}"
      DeleteRegKey HKLM "${UNINST_KEY}"
      SetOutPath "$TEMP"
      RMDir "$INSTDIR"
    ${EndIf}
  ${EndIf}
  ${If} $HelperWasOn = 1
  ${AndIf} ${FileExists} "$INSTDIR\${HELPER}"
    ExecWait '"$INSTDIR\${HELPER}" install' $0
    ${If} $0 == 9 ; (as in the section below: no task is left while the menu says "off")
      nsExec::Exec '"$SYSDIR\schtasks.exe" /Delete /TN "Lightswitch memory sensors" /F'
      Pop $0
    ${EndIf}
    StrCpy $HelperWasOn 0
    DeleteRegValue HKLM "${UNINST_KEY}" "SensorsWereOn"
  ${EndIf}
  ${If} $AskedToQuit == 1
  ${AndIf} ${FileExists} "$INSTDIR\${EXE}"
    ; (not one that never closed: a second start would only open its flyout)
    StrCpy $3 0
    ${Do}
      Call NextWindow
      ${If} $3 = 0
        Call InServiceContext
        ${If} $0 = 0
          Call LaunchAsDesktopUser
        ${EndIf}
        ${ExitDo}
      ${EndIf}
    ${LoopUntil} $7 == "$INSTDIR\${EXE}"
    StrCpy $AskedToQuit 0
  ${EndIf}
FunctionEnd

Function .onInstFailed
  Call TakeBack
FunctionEnd

; The first page: what this is, or what an upgrade does. Files that are not signed yet (see
; docs/UNSIGNED-BUILDS.md) are said to be, with the way to check them.
Function SetWelcomeText
  ReadRegStr $0 HKLM "${UNINST_KEY}" "DisplayVersion"
  ${If} $0 == ""
    StrCpy $WelcomeText "${NAME} puts brightness, HDR, sound devices and your PC's lighting in the notification area, next to the clock.$\r$\n$\r$\nNothing about your lighting changes until you switch a device on. The program never runs with administrator rights; only this installer needs them."
  ${ElseIf} $0 == "${VERSION}"
    StrCpy $WelcomeText "${NAME} ${VERSION} is installed already. This installs it again in the same folder.$\r$\n$\r$\nYour settings and scenes stay as they are."
  ${Else}
    StrCpy $WelcomeText "${NAME} version $0 is installed. This replaces it with version ${VERSION} in the same folder.$\r$\n$\r$\nYour settings and scenes stay as they are."
  ${EndIf}
!ifndef SIGNED
  StrCpy $WelcomeText "$WelcomeText$\r$\n$\r$\nThis file is not code-signed yet, so Windows shows its publisher as unknown. To check it, compare its SHA-256 with the one on the release page: github.com/DataToolsForAll/lightswitch/releases"
!endif
FunctionEnd

Function .onInit
  StrCpy $HelperWasOn 0
  StrCpy $Replacing 0
  ${IfNot} ${RunningX64}
  ${OrIfNot} ${AtLeastBuild} ${WINDOWS_BUILD}
    MessageBox MB_OK|MB_ICONSTOP "${NAME} needs 64-bit Windows 10, version 1803 or newer, or Windows 11." /SD IDOK
    SetErrorLevel 3
    Abort
  ${EndIf}
  Call OnlyOne
  SetShellVarContext all
  SetRegView 64
  ; Upgrade in place: the folder of the installed version
  ReadRegStr $0 HKLM "${UNINST_KEY}" "InstallLocation"
  ${If} $0 != ""
    StrCpy $INSTDIR $0
  ${EndIf}
  Call ReadOptions
  Call SetWelcomeText
FunctionEnd

; Program Files only: a per-machine install in a folder users can write to would let any
; program replace what administrators start. And a new folder, or the installed one.
Function .onVerifyInstDir
  Call InProgramFiles
  ${If} $0 = 0
    Abort
  ${EndIf}
  Call NewOrInstalledFolder
  ${If} $0 = 0
    Abort
  ${EndIf}
FunctionEnd

; The folder on the stack, made full and with its long names, without a trailing "\" (as given
; where Windows can't do that): two spellings of one folder then compare equal with ==, which
; ignores case
Function un.FolderForm
  Exch $0
  Push $1
  Push $2
  System::Call 'kernel32::GetFullPathNameW(w r0, i ${NSIS_MAX_STRLEN}, w .r1, p 0) i.r2'
  ${If} $2 <> 0
  ${AndIf} $2 < ${NSIS_MAX_STRLEN}
    StrCpy $0 $1
  ${EndIf}
  System::Call 'kernel32::GetLongPathNameW(w r0, w .r1, i ${NSIS_MAX_STRLEN}) i.r2'
  ${If} $2 <> 0
  ${AndIf} $2 < ${NSIS_MAX_STRLEN}
    StrCpy $0 $1
  ${EndIf}
  trim:
    StrCpy $1 $0 1 -1
    ${If} $1 == "\"
      StrCpy $0 $0 -1
      Goto trim
    ${EndIf}
  Pop $2
  Pop $1
  Exch $0
FunctionEnd

; 1 when this uninstaller's folder is the one HKLM records as installed (un.onInit)
Var Registered
; 1 when the fans could not be given back to the mainboard
Var FansKept

; The uninstaller works on the folder it runs from ($INSTDIR: NSIS runs it from a copy in the
; temporary folder with _?= set to that folder). A copy of it run from anywhere else would
; delete files there and remove the real installation's entry, task and settings, so it stops
; here, before anything is closed, run or deleted, unless that folder is the one HKLM records.
; With no record (lost, or an install that stopped before writing it), only a folder directly
; inside Program Files, as the installer itself requires.
Function un.onInit
  Call un.OnlyOne
  SetShellVarContext all
  SetRegView 64
  StrCpy $Registered 0
  StrCpy $FansKept 0
  ReadRegStr $R0 HKLM "${UNINST_KEY}" "InstallLocation"
  ${If} $R0 != ""
    Push $R0
    Call un.FolderForm
    Pop $R1
    Push $INSTDIR
    Call un.FolderForm
    Pop $R2
    ${If} $R1 != $R2
      MessageBox MB_OK|MB_ICONSTOP "This uninstaller does not belong to the ${NAME} installed in $R0, so it does nothing.$\r$\n$\r$\nTo uninstall ${NAME}, use Settings > Apps." /SD IDOK
      SetErrorLevel 2
      Abort
    ${EndIf}
    StrCpy $Registered 1
  ${Else}
    Call un.InProgramFiles
    ${If} $0 = 0
      MessageBox MB_OK|MB_ICONSTOP "${NAME} is not registered as installed, and this uninstaller is not in a folder directly inside Program Files, so it does nothing." /SD IDOK
      SetErrorLevel 2
      Abort
    ${EndIf}
  ${EndIf}
FunctionEnd

; "Start Lightswitch now" on the finish page. A copy run from another folder (the portable one)
; would keep the new one from starting: only one runs at a time, and the second start would just
; open the first one's flyout. So it is asked to quit first; settings are the same for both.
Function StartNow
  StrCpy $R2 0
  StrCpy $3 0
  next:
    Call NextWindow
    ${If} $3 = 0
      Call LaunchAsDesktopUser
      Return
    ${EndIf}
    StrLen $1 "\${EXE}"
    StrCpy $1 $7 "" -$1
    ${If} $1 == "\${EXE}"
    ${AndIf} $7 != "$INSTDIR\${EXE}"
      ; (SYNCHRONIZE, and at most 10 s for it to hand its devices back)
      System::Call 'kernel32::OpenProcess(i 0x100000, i 0, i r6) p.r5'
      System::Call 'user32::PostMessageW(p r3, i 0x111, p ${CMD_QUIT}, p 0)'
      ${If} $5 P<> 0
        System::Call 'kernel32::WaitForSingleObject(p r5, i 10000) i.r4'
        System::Call 'kernel32::CloseHandle(p r5)'
        ${If} $4 <> 0
          StrCpy $R2 5 ; (it doesn't quit: this window has stood still long enough)
        ${EndIf}
      ${EndIf}
      ; (its window is gone: the search starts again)
      StrCpy $3 0
      IntOp $R2 $R2 + 1
      IntCmp $R2 5 0 next 0
      Call LaunchAsDesktopUser
      Return
    ${EndIf}
    Goto next
FunctionEnd

; The program is started through Explorer, so it runs as the signed-in user without the
; installer's administrator rights
Function LaunchAsDesktopUser
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\${EXE}"'
FunctionEnd

; $0 = 1 when this installer runs as SYSTEM or in session 0 (a management tool's install, with no
; signed-in user's desktop to start the program on), or when that can't be told
Function InServiceContext
  StrCpy $0 1
  System::Call 'kernel32::GetCurrentProcessId() i.r1'
  System::Call 'kernel32::ProcessIdToSessionId(i r1, *i .r2) i.r3'
  ${If} $3 = 0
  ${OrIf} $2 = 0
    Return
  ${EndIf}
  ; TOKEN_QUERY; TokenUser, whose first member points at the account's SID; WinLocalSystemSid
  System::Call 'advapi32::OpenProcessToken(p -1, i 8, *p .r4) i.r3'
  ${If} $3 = 0
    Return
  ${EndIf}
  System::Alloc 256
  Pop $5
  System::Call 'advapi32::GetTokenInformation(p r4, i 1, p r5, i 256, *i .r6) i.r3'
  System::Call 'kernel32::CloseHandle(p r4)'
  ${If} $3 <> 0
    System::Call '*$5(p .r6)'
    System::Call 'advapi32::IsWellKnownSid(p r6, i 22) i.r3'
    ${If} $3 = 0
      StrCpy $0 0
    ${EndIf}
  ${EndIf}
  System::Free $5
FunctionEnd

Section "${NAME} (required)" SEC_MAIN
  SectionIn RO
  Call InProgramFiles
  ${If} $0 = 0
    MessageBox MB_OK|MB_ICONSTOP "${NAME} installs into its own folder directly inside a Program Files folder only.$\r$\n$\r$\nIf an earlier version is installed somewhere else, uninstall it first." /SD IDOK
    SetErrorLevel 2
    Abort
  ${EndIf}
  Call NewOrInstalledFolder
  ${If} $0 = 0
    MessageBox MB_OK|MB_ICONSTOP "$INSTDIR already exists. Choose a new folder for ${NAME}." /SD IDOK
    SetErrorLevel 2
    Abort
  ${EndIf}
  Call EnoughRoom
  ${If} $0 = 0
    ; ($1: the drive, $2: the megabytes it needs)
    MessageBox MB_OK|MB_ICONSTOP "There isn't enough free space on $1. ${NAME} needs $2 MB.$\r$\n$\r$\nNothing was changed. Free up some space, then run this installer again." /SD IDOK
    SetErrorLevel 9
    Abort
  ${EndIf}
  Call CloseRunning
  SetOutPath "$INSTDIR"
  ; Only administrators may change the program's folder, whatever the folder above allowed
  nsExec::Exec '"$SYSDIR\icacls.exe" "$INSTDIR" /setowner *S-1-5-32-544 /T /C /Q'
  Pop $0
  nsExec::Exec '"$SYSDIR\icacls.exe" "$INSTDIR" /inheritance:r /grant:r *S-1-5-18:(OI)(CI)F *S-1-5-32-544:(OI)(CI)F *S-1-5-32-545:(OI)(CI)RX *S-1-15-2-1:(OI)(CI)RX *S-1-15-2-2:(OI)(CI)RX /C /Q'
  Pop $1
  ; Recorded as ours as soon as it is administrators-only: if this install stops before the end
  ; (a file held by antivirus, say), running the installer again counts as an upgrade of this
  ; folder instead of refusing a folder that already exists
  ${If} $0 = 0
  ${AndIf} $1 = 0
    WriteRegStr HKLM "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  ${EndIf}
  ${If} $0 <> 0
  ${OrIf} $1 <> 0
    DetailPrint "The install folder's access list could not be set ($0, $1); Memory temperatures and CPU fan will refuse to install"
  ${EndIf}
  ; An install that was cut off may have left files between two places
  ${If} ${FileExists} "${ALL_REPLACED}"
    Call DropAllOld
    ${If} ${FileExists} "${ALL_REPLACED}"
      SetErrorLevel 8
      Abort "Another program is using a file in ${UPDATE}. Close it, then run this installer again."
    ${EndIf}
  ${ElseIf} ${FileExists} "${UPDATE}\*.*"
    Call UndoUpdate
  ${EndIf}
  StrCpy $Replacing 1
  SetOverwrite on
  ; A file that can't be written stops the install: a silent one would otherwise go on without it
  AllowSkipFiles off
  SetOutPath "${UPDATE}"
  File "${STAGE}\${EXE}"
  File "${STAGE}\${CLI}"
  File "${STAGE}\${HELPER}"
  File "${STAGE}\libusb-1.0.dll"
  File "${STAGE}\LICENSE.txt"
  File "${STAGE}\THIRD-PARTY-NOTICES.txt"
  File "${STAGE}\CREDITS.md"
  File "${STAGE}\README.txt"
  WriteUninstaller "${UPDATE}\Uninstall.exe"
  !insertmacro EachFile FlushOne
  SetOutPath "$INSTDIR"
  ; All are there: from here on it takes a moment
  ; The helper, when it is installed (the machine-wide opt-in in HKLM): stopped and its task
  ; removed while its file is replaced, then installed again below. Only from the installed
  ; version's folder, which an earlier install has already made administrators-only; a
  ; helper found anywhere else is never run.
  ; ("SensorsWereOn": an install was cut off after it had taken the helper away)
  StrCpy $8 0
  ReadRegDWORD $9 HKLM "${MACHINE_KEY}" "MemorySensors"
  ${If} $9 <> 1
    ReadRegDWORD $9 HKLM "${UNINST_KEY}" "SensorsWereOn"
  ${EndIf}
  ReadRegStr $R0 HKLM "${UNINST_KEY}" "InstallLocation"
  ${If} $9 = 1
  ${AndIf} $R0 != ""
  ${AndIf} $R0 == $INSTDIR
  ${AndIf} ${FileExists} "$INSTDIR\${HELPER}"
    StrCpy $8 1
    StrCpy $HelperWasOn 1
    WriteRegDWORD HKLM "${UNINST_KEY}" "SensorsWereOn" 1
    ExecWait '"$INSTDIR\${HELPER}" uninstall' $0
    StrCpy $R1 "$INSTDIR\${HELPER}"
    Call WaitWritable
  ${EndIf}
  !insertmacro EachFile PutInPlaceOne
  FileOpen $0 "${ALL_REPLACED}" w
  FileClose $0
  StrCpy $Replacing 0
  Call DropAllOld

  WriteRegStr HKLM "${UNINST_KEY}" "DisplayName" "${NAME}"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINST_KEY}" "Publisher" "Data Tools for All"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayIcon" "$INSTDIR\${EXE}"
  WriteRegStr HKLM "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINST_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKLM "${UNINST_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKLM "${UNINST_KEY}" "EstimatedSize" "$0"

  ; Memory temperatures and CPU fan were on before this upgrade: on again, with the new helper.
  ; When that fails, the exit code says so (a silent upgrade shows nothing).
  ${If} $8 = 1
    StrCpy $0 "not started"
    ClearErrors
    ExecWait '"$INSTDIR\${HELPER}" install' $0
    ${If} ${Errors}
    ${OrIf} $0 <> 0
      DetailPrint "Sensor helper (Memory temperatures and CPU fan) could not be installed again ($0)"
      ; 9: the helper registered its task, could not store its setting and could not remove the
      ; task again. Windows' own tool removes it, so that "off" is true and no task is left
      ; starting the helper while the menu shows it as off.
      ${If} $0 == 9
        nsExec::Exec '"$SYSDIR\schtasks.exe" /Delete /TN "Lightswitch memory sensors" /F'
        Pop $0
      ${EndIf}
      SetErrorLevel 6
    ${Else}
      DetailPrint "Sensor helper (Memory temperatures and CPU fan) installed again"
    ${EndIf}
    StrCpy $HelperWasOn 0
    DeleteRegValue HKLM "${UNINST_KEY}" "SensorsWereOn"
  ${EndIf}

  ; A silent upgrade (winget's) that closed a running copy starts it again, as the signed-in
  ; user, as the finish page would. Not for a management tool's install (SYSTEM, session 0).
  ${If} ${Silent}
  ${AndIf} $AskedToQuit == 1
    Call InServiceContext
    ${If} $0 = 0
      Call LaunchAsDesktopUser
    ${EndIf}
  ${EndIf}
SectionEnd

; On by default for a first install; silent installs can leave it out with /NOSTARTMENU.
Section "Start menu shortcut" SEC_STARTMENU
  CreateShortcut "$SMPROGRAMS\${NAME}.lnk" "$INSTDIR\${EXE}" "" "$INSTDIR\${EXE}" 0 \
    SW_SHOWNORMAL "" "HDR, brightness and lighting control"
SectionEnd

; Off by default: the program lives in the notification area, a desktop icon is optional.
; Silent installs can turn it on with /DESKTOP. (For an upgrade, see ReadOptions.)
Section /o "Desktop shortcut" SEC_DESKTOP
  CreateShortcut "$DESKTOP\${NAME}.lnk" "$INSTDIR\${EXE}" "" "$INSTDIR\${EXE}" 0 \
    SW_SHOWNORMAL "" "HDR, brightness and lighting control"
SectionEnd

; A shortcut that is there and not wanted (its box unticked in an upgrade) goes
Section "-Shortcuts not wanted"
  ${IfNot} ${SectionIsSelected} ${SEC_STARTMENU}
    Delete "$SMPROGRAMS\${NAME}.lnk"
  ${EndIf}
  ${IfNot} ${SectionIsSelected} ${SEC_DESKTOP}
    Delete "$DESKTOP\${NAME}.lnk"
  ${EndIf}
SectionEnd

; $0 = 1 when the drive has room for the files: twice their size (while an upgrade replaces them,
; the old and the new ones are both there) and a little. Otherwise 0, with the drive in $1 and the
; megabytes needed in $2. A drive that doesn't say how much is free counts as having enough.
Function EnoughRoom
  SectionGetSize ${SEC_MAIN} $2 ; (KB)
  IntOp $2 $2 * 2
  IntOp $2 $2 / 1024
  IntOp $2 $2 + 5
  ${GetRoot} "$INSTDIR" $1
  StrCpy $0 1
  StrCpy $R8 ""
  System::Call 'kernel32::GetDiskFreeSpaceExW(w "$1\", *l .R8, p 0, p 0) i.r4'
  ${If} $R8 != ""
    System::Int64Op $R8 / 1048576
    Pop $3
    System::Int64Op $3 < $2
    Pop $3
    ${If} $3 = 1
      StrCpy $0 0
    ${EndIf}
  ${EndIf}
FunctionEnd

; Command-line options, read at start (declared after the sections so their indices exist).
; Of a version that is installed, the shortcuts that are there now are kept as they are: one the
; user deleted doesn't come back with an upgrade. The options come before that.
Function ReadOptions
  ReadRegStr $0 HKLM "${UNINST_KEY}" "DisplayVersion" ; (written last: that install was a whole one)
  ${If} $0 != ""
    ${IfNot} ${FileExists} "$SMPROGRAMS\${NAME}.lnk"
      SectionSetFlags ${SEC_STARTMENU} 0
    ${EndIf}
    ${If} ${FileExists} "$DESKTOP\${NAME}.lnk"
      SectionSetFlags ${SEC_DESKTOP} ${SF_SELECTED}
    ${EndIf}
  ${EndIf}
  ${GetParameters} $0
  ClearErrors
  ${GetOptions} $0 "/DESKTOP" $1
  ${IfNot} ${Errors}
    SectionSetFlags ${SEC_DESKTOP} ${SF_SELECTED}
  ${EndIf}
  ClearErrors
  ${GetOptions} $0 "/NOSTARTMENU" $1
  ${IfNot} ${Errors}
    SectionSetFlags ${SEC_STARTMENU} 0
  ${EndIf}
  ClearErrors
  ${GetOptions} $0 "/STARTMENU" $1
  ${IfNot} ${Errors}
    SectionSetFlags ${SEC_STARTMENU} ${SF_SELECTED}
  ${EndIf}
  ClearErrors
  ${GetOptions} $0 "/NODESKTOP" $1
  ${IfNot} ${Errors}
    SectionSetFlags ${SEC_DESKTOP} 0
  ${EndIf}
FunctionEnd

; The sign-in entries that start this installation, of every account that is signed in: the
; uninstaller often runs as an administrator whose password was typed on a standard user's
; desktop, and that user's entry would stay. (Values in the accounts' own registry; nothing in
; their folders is touched. The registry of an account that isn't signed in is not loaded: its
; entry stays and does nothing.)
Function un.RemoveSignInEntries
  StrCpy $R3 0
  next:
    EnumRegKey $R4 HKU "${USERS_KEY}" $R3
    ${If} $R4 == ""
      Return
    ${EndIf}
    IntOp $R3 $R3 + 1
    ReadRegStr $R5 HKU "${USERS_KEY}$R4\${RUN_KEY}" "${RUN_VALUE}"
    ${UnStrStr} $R6 $R5 "$INSTDIR\"
    ${If} $R6 != ""
      DeleteRegValue HKU "${USERS_KEY}$R4\${RUN_KEY}" "${RUN_VALUE}"
      DeleteRegValue HKU "${USERS_KEY}$R4\${STARTUP_KEY}" "${RUN_VALUE}"
    ${EndIf}
    Goto next
FunctionEnd

Section "Uninstall"
  Call un.CloseRunning
  ; The memory sensor helper: its task stopped and removed, and its HKLM value. The helper is
  ; started only from the installed version's folder as HKLM records it (un.onInit), as the
  ; install does; without that record the task is left to Windows' own tool and no file from
  ; this folder is started.
  ${If} ${FileExists} "$INSTDIR\${HELPER}"
  ${AndIf} $Registered = 1
    ExecWait '"$INSTDIR\${HELPER}" uninstall' $0
    ; 14: the fans couldn't be given back
    ${If} $0 == 14
      StrCpy $FansKept 1
    ${EndIf}
  ${EndIf}
  ; Whatever that did, and also when the helper's file is gone (antivirus may have taken it),
  ; Windows' own tool looks for the task and removes it. A task left behind starts its file as
  ; SYSTEM at every sign-in, and a later install into this folder would put that file back.
  ; (schtasks /Query: 0 when the task is there; "error" when schtasks could not be started.)
  nsExec::Exec '"$SYSDIR\schtasks.exe" /Query /TN "Lightswitch memory sensors"'
  Pop $0
  ${If} $0 == 0
    nsExec::Exec '"$SYSDIR\schtasks.exe" /Delete /TN "Lightswitch memory sensors" /F'
    Pop $0
    nsExec::Exec '"$SYSDIR\schtasks.exe" /Query /TN "Lightswitch memory sensors"'
    Pop $0
    ; Still there: nothing is removed, so the installation stays registered and this uninstall
    ; can be run again
    ${If} $0 == 0
      MessageBox MB_OK|MB_ICONEXCLAMATION "The sensor helper's scheduled task (Lightswitch memory sensors) could not be removed, so ${NAME} was not uninstalled: its files and its entry in Settings > Apps are kept.$\r$\n$\r$\nRun the uninstall again. If it fails again, remove the task in a command prompt run as administrator with$\r$\n  schtasks /Delete /TN $\"Lightswitch memory sensors$\" /F$\r$\nand then uninstall." /SD IDOK
      SetErrorLevel 7
      Abort
    ${EndIf}
  ${EndIf}
  ${If} ${FileExists} "$INSTDIR\${HELPER}"
    StrCpy $R1 "$INSTDIR\${HELPER}"
    Call un.WaitWritable
  ${EndIf}
  ; Fan control (only there when it was unlocked and in use): the helper's uninstall above has given
  ; the fans back to the mainboard and removed its service. Where the helper couldn't be started,
  ; Windows' own tool stops and removes the service, which gives the fans back as it stops.
  nsExec::Exec '"$SYSDIR\sc.exe" query LightswitchFans'
  Pop $1
  ${If} $1 == 0
    nsExec::Exec '"$SYSDIR\sc.exe" stop LightswitchFans'
    Pop $1
    Sleep 5000
    nsExec::Exec '"$SYSDIR\sc.exe" delete LightswitchFans'
    Pop $1
  ${EndIf}
  ${If} $FansKept = 1
    MessageBox MB_OK|MB_ICONEXCLAMATION "The mainboard's fan chip did not answer, so some fans may still run at the speed ${NAME} set.$\r$\n$\r$\nRestart the PC to give them back to the mainboard." /SD IDOK
  ${EndIf}
  DeleteRegKey HKLM "${MACHINE_KEY}\Fans"
  DeleteRegValue HKLM "${MACHINE_KEY}" "MemorySensors"
  ; The helper's memory of the Universal Screen's port (written by the helper only; kept by its
  ; uninstall, which an upgrade runs too)
  DeleteRegKey HKLM "${MACHINE_KEY}\ScreenPort"
  DeleteRegKey /ifempty HKLM "${MACHINE_KEY}"
  Call un.RemoveSignInEntries

  ; A file still in use goes at the next restart, and the folder with it: a folder left behind
  ; with no InstallLocation would be refused by the next install as one that already exists
  Delete /REBOOTOK "$INSTDIR\${EXE}"
  Delete /REBOOTOK "$INSTDIR\${CLI}"
  Delete /REBOOTOK "$INSTDIR\${HELPER}"
  ; The PawnIO modules an administrator may have placed beside the helper (it looks there first);
  ; the folder is administrators-only, so nothing a user put there is deleted
  Delete /REBOOTOK "$INSTDIR\LpcIO.bin"
  Delete /REBOOTOK "$INSTDIR\SmbusPIIX4.bin"
  Delete /REBOOTOK "$INSTDIR\SmbusI801.bin"
  Delete /REBOOTOK "$INSTDIR\AMDFamily17.bin"
  Delete /REBOOTOK "$INSTDIR\IntelMSR.bin"
  Delete /REBOOTOK "$INSTDIR\libusb-1.0.dll"
  Delete /REBOOTOK "$INSTDIR\LICENSE.txt"
  Delete /REBOOTOK "$INSTDIR\THIRD-PARTY-NOTICES.txt"
  Delete /REBOOTOK "$INSTDIR\CREDITS.md"
  Delete /REBOOTOK "$INSTDIR\README.txt"
  Delete /REBOOTOK "$INSTDIR\Uninstall.exe"
  ; What an update that was cut off, or that found an old file in use, left behind
  !insertmacro EachFile DeleteUpdateOne
  Delete /REBOOTOK "${UPDATE}\*.gone"
  Delete /REBOOTOK "${ALL_REPLACED}"
  RMDir /REBOOTOK "${UPDATE}"
  RMDir /REBOOTOK "$INSTDIR"
  Delete "$SMPROGRAMS\${NAME}.lnk"
  Delete "$DESKTOP\${NAME}.lnk"
  DeleteRegKey HKLM "${UNINST_KEY}"

  ; Each account's settings and log stay: this uninstaller runs with administrator rights and
  ; deletes nothing in a place a user can write to. It says where they are.
  ${IfNot} ${Silent}
    MessageBox MB_OK|MB_ICONINFORMATION "${NAME} has been removed.$\r$\n$\r$\nYour settings and the log were left in place. To remove them as well, delete:$\r$\n  - the registry key HKEY_CURRENT_USER\Software\Lightswitch$\r$\n  - the folder %LOCALAPPDATA%\Lightswitch$\r$\n  - if they exist, the folders %APPDATA%\Lightswitch (an Alienware key file you copied) and %TEMP%\Lightswitch (a self-test report)$\r$\n(for each account that used ${NAME})."
  ${EndIf}
SectionEnd
