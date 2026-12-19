@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
cd /d "%~dp0..\..\.." || exit /b 1
set "PKG=%CD%\build-vc180-m1\packages"
if not exist ".fixture-tmp\m01" mkdir ".fixture-tmp\m01"
cd ".fixture-tmp\m01" || exit /b 2
set "TEMP=%CD%"
set "TMP=%CD%"
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VC=%%i"
if not defined VC exit /b 3
call "%VC%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 4
cl /nologo /std:c++20 /EHsc /LD /MD /O2 /W4 /WX /I"%PKG%\include" /Fe:proxy_reduce.dll "%~dp0proxy_reduce.cpp" "%PKG%\lib\release\meshoptimizer.lib"
exit /b %errorlevel%
