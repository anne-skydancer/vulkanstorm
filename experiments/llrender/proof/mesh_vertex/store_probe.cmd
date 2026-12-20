@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VC=%%i"
if not defined VC exit /b 2
call "%VC%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 3
cd /d "%~dp0..\..\..\.." || exit /b 4
if not exist ".fixture-tmp\m01" mkdir ".fixture-tmp\m01"
set "TEMP=%CD%\.fixture-tmp\m01"
set "TMP=%TEMP%"
python -B -u -X faulthandler "%~dp0store_probe.py" %*
exit /b %errorlevel%
