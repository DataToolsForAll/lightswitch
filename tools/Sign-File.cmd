@echo off
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Copyright (C) 2026 Lightswitch contributors
rem Signs one file with Azure Artifact Signing. Called by Build-Release.ps1, and by makensis for the
rem uninstaller, with these set to full paths (Build-Release.ps1 checks them):
rem   LIGHTSWITCH_SIGNTOOL       signtool.exe of the Windows SDK
rem   LIGHTSWITCH_SIGN_DLIB      Azure.CodeSigning.Dlib.dll, for the same processor as signtool.exe
rem   LIGHTSWITCH_SIGN_METADATA  the metadata file: Endpoint, CodeSigningAccountName, CertificateProfileName
rem With LIGHTSWITCH_SIGN_DRYRUN set to 1 the command is only shown.
rem The certificates live for three days: the time stamp is what keeps a signature valid after that.
setlocal DisableDelayedExpansion
if "%~1"=="" exit /b 2
if "%LIGHTSWITCH_SIGN_DRYRUN%"=="1" (
  echo DRY RUN: "%LIGHTSWITCH_SIGNTOOL%" sign /v /fd SHA256 /tr http://timestamp.acs.microsoft.com /td SHA256 /dlib "%LIGHTSWITCH_SIGN_DLIB%" /dmdf "%LIGHTSWITCH_SIGN_METADATA%" "%~1"
  exit /b 0
)
"%LIGHTSWITCH_SIGNTOOL%" sign /v /fd SHA256 /tr http://timestamp.acs.microsoft.com /td SHA256 /dlib "%LIGHTSWITCH_SIGN_DLIB%" /dmdf "%LIGHTSWITCH_SIGN_METADATA%" "%~1"
exit /b %ERRORLEVEL%
