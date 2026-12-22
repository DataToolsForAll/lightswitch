; Lightswitch Windows installer (NSIS 3). Built by tools/Build-Release.ps1, which passes:
;   /DVERSION=<product version>  /DVERSION4=<file version, four numbers>  /DSTAGE=<folder with the built files>
;   /DSRC=<repository root>  /DOUTFILE=<installer path>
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
; Exit codes (a silent run has no other way to say what happened): 0 installed, 1 cancelled,
; 2 the folder was refused, 5 Lightswitch was still running and could not be closed, 6 installed,
; but the sensor helper that was on before could not be installed again (Memory temperatures and
; CPU fan stay off until it is switched on again in the menu), 8 a file was in use and could not be
; replaced (some files may be the new version's: run it again). The uninstaller: 0 removed, 1
; cancelled, 2 it is not the registered installation's (nothing was done), 5 as above, 7 the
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
!include "FileFunc.nsh"
!include "StrFunc.nsh"
${StrStr}
${UnStrStr}

!define MUI_ICON "${SRC}\Lightswitch\icons\app.ico"
!define MUI_UNICON "${SRC}\Lightswitch\icons\app.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "Welcome to ${NAME} ${VERSION}"
!define MUI_WELCOMEPAGE_TEXT "${NAME} puts HDR, monitor brightness and your PC's lighting in the notification area.$\r$\n$\r$\nNothing about your lighting changes until you switch a device on, and the program never runs with administrator rights.$\r$\n$\r$\nClick Next to continue."
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_FUNCTION LaunchAsDesktopUser
!define MUI_FINISHPAGE_RUN_TEXT "Start ${NAME} now"
!define MUI_FINISHPAGE_TEXT "${NAME} has been installed.$\r$\n$\r$\nIt lives in the notification area: click its icon for the flyout (HDR, brightness, lighting), middle-click to switch HDR, right-click for the menu. ${CLI}, the command-line tool, is in the installation folder. A Lian Li Universal Screen gets its own Screen tab."

!define MUI_COMPONENTSPAGE_NODESC

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
; Not shown on an upgrade (see SkipDirOnUpgrade)
!define MUI_PAGE_CUSTOMFUNCTION_PRE SkipDirOnUpgrade
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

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

; Asks the copies of the installed Lightswitch.exe in this session to quit: only windows of its
; class whose process runs exactly that file
!macro AskToQuit un
Function ${un}AskToQuit
  StrCpy $3 0
  next:
    FindWindow $3 "${WINDOW_CLASS}" "" 0 $3
    ${If} $3 = 0
      Return
    ${EndIf}
    System::Call 'user32::GetWindowThreadProcessId(p r3, *i .r5)'
    System::Call 'kernel32::OpenProcess(i 0x1000, i 0, i r5) p.r6'
    ${If} $6 P<> 0
      StrCpy $7 ""
      System::Call 'kernel32::QueryFullProcessImageNameW(p r6, i 0, w .r7, *i ${NSIS_MAX_STRLEN})'
      System::Call 'kernel32::CloseHandle(p r6)'
      ${If} $7 == "$INSTDIR\${EXE}"
        System::Call 'user32::PostMessageW(p r3, i 0x111, p ${CMD_QUIT}, p 0)'
        StrCpy $AskedToQuit 1
      ${EndIf}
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

; 1 while an upgrade has taken the sensor helper's task away and not put it back yet
Var HelperWasOn

; 1 while the files are being replaced
Var Replacing

; The upgrade stopped in between, at a file another program holds: the helper that is there goes
; on, rather than being off without a word (and off for the next upgrade too), and a silent run
; starts the copy it closed again, as at the end of a whole one
Function .onInstFailed
  ${If} $Replacing = 1
    SetErrorLevel 8
  ${EndIf}
  ${If} $HelperWasOn = 1
  ${AndIf} ${FileExists} "$INSTDIR\${HELPER}"
    ExecWait '"$INSTDIR\${HELPER}" install' $0
  ${EndIf}
  ${If} ${Silent}
  ${AndIf} $AskedToQuit == 1
  ${AndIf} ${FileExists} "$INSTDIR\${EXE}"
    Call InServiceContext
    ${If} $0 = 0
      Call LaunchAsDesktopUser
    ${EndIf}
  ${EndIf}
FunctionEnd

Function .onInit
  StrCpy $HelperWasOn 0
  StrCpy $Replacing 0
  ${IfNot} ${RunningX64}
    MessageBox MB_OK|MB_ICONSTOP "${NAME} needs 64-bit Windows."
    Abort
  ${EndIf}
  SetShellVarContext all
  SetRegView 64
  ; Upgrade in place: the folder of the installed version
  ReadRegStr $0 HKLM "${UNINST_KEY}" "InstallLocation"
  ${If} $0 != ""
    StrCpy $INSTDIR $0
  ${EndIf}
  Call ReadOptions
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

; The finish page starts the program through Explorer, so it runs as the signed-in user
; without the installer's administrator rights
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
  Call CloseRunning
  ; The helper, when it is installed (the machine-wide opt-in in HKLM): stopped and its task
  ; removed while its file is replaced, then installed again below. Only from the installed
  ; version's folder, which an earlier install has already made administrators-only; a
  ; helper found anywhere else is never run.
  StrCpy $8 0
  ReadRegDWORD $9 HKLM "${MACHINE_KEY}" "MemorySensors"
  ReadRegStr $R0 HKLM "${UNINST_KEY}" "InstallLocation"
  ${If} $9 = 1
  ${AndIf} $R0 != ""
  ${AndIf} $R0 == $INSTDIR
  ${AndIf} ${FileExists} "$INSTDIR\${HELPER}"
    StrCpy $8 1
    StrCpy $HelperWasOn 1
    ExecWait '"$INSTDIR\${HELPER}" uninstall' $0
    StrCpy $R1 "$INSTDIR\${HELPER}"
    Call WaitWritable
  ${EndIf}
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
  SetOverwrite on
  ; A file that can't be replaced stops the install: a silent one would otherwise leave the old
  ; file and still count as the new version
  AllowSkipFiles off
  StrCpy $Replacing 1
  File "${STAGE}\${EXE}"
  File "${STAGE}\${CLI}"
  File "${STAGE}\${HELPER}"
  File "${STAGE}\libusb-1.0.dll"
  File "${STAGE}\LICENSE.txt"
  File "${STAGE}\THIRD-PARTY-NOTICES.txt"
  File "${STAGE}\CREDITS.md"
  File "${STAGE}\README.txt"
  StrCpy $Replacing 0
  WriteUninstaller "$INSTDIR\Uninstall.exe"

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

; On by default; silent installs can leave it out with /NOSTARTMENU.
Section "Start menu shortcut" SEC_STARTMENU
  CreateShortcut "$SMPROGRAMS\${NAME}.lnk" "$INSTDIR\${EXE}" "" "$INSTDIR\${EXE}" 0 \
    SW_SHOWNORMAL "" "HDR, brightness and lighting control"
SectionEnd

; Off by default: the program lives in the notification area, a desktop icon is optional.
; Silent installs can turn it on with /DESKTOP.
Section /o "Desktop shortcut" SEC_DESKTOP
  CreateShortcut "$DESKTOP\${NAME}.lnk" "$INSTDIR\${EXE}" "" "$INSTDIR\${EXE}" 0 \
    SW_SHOWNORMAL "" "HDR, brightness and lighting control"
SectionEnd

; Command-line options, read at start (declared after the sections so their indices exist)
Function ReadOptions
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
  ; This account's sign-in entry, when it starts this installation (a value in this account's
  ; own registry; nothing in its folders is touched)
  ReadRegStr $0 HKCU "${RUN_KEY}" "${RUN_VALUE}"
  ${UnStrStr} $1 $0 "$INSTDIR\"
  ${If} $1 != ""
    DeleteRegValue HKCU "${RUN_KEY}" "${RUN_VALUE}"
  ${EndIf}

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
