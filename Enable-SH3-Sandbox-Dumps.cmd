@echo off
setlocal
if /I not "%USERNAME%"=="WDAGUtilityAccount" goto outside
if not exist "C:\SH3_Tools\Start-Guest.ps1" goto outside
if not exist "C:\SH3_Logs\" goto outside
set "key=HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\sh3.exe"
set "dumps=C:\SH3_Logs\SH3-CrashDumps"
reg.exe query "%key%" /reg:64 >nul 2>&1
if not errorlevel 1 goto existing
echo Enable Windows minidumps only for sh3.exe in this sandbox?
echo Up to two dumps will remain in %dumps% on the host.
echo Dumps may contain private game data. No files are uploaded.
choice.exe /C YN /M "Enable"
if not "%ERRORLEVEL%"=="1" exit /b 0
if not exist "%dumps%\" mkdir "%dumps%"
if not exist "%dumps%\" goto failed
reg.exe add "%key%" /v DumpType /t REG_DWORD /d 1 /reg:64 || goto failed
reg.exe add "%key%" /v DumpCount /t REG_DWORD /d 2 /reg:64 || goto failed
reg.exe add "%key%" /v DumpFolder /t REG_EXPAND_SZ /d "%dumps%" /reg:64 || goto failed
echo Enabled for this sandbox session.
pause
exit /b 0
:existing
echo Existing SH3 dump settings left unchanged.
reg.exe query "%key%" /reg:64
pause
exit /b 0
:outside
echo Run this file only inside the SH3 Windows Sandbox.
pause
exit /b 1
:failed
echo Setup incomplete. Check administrator rights and the mapped folder.
pause
exit /b 1
