@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VC=%%i"
if not defined VC exit /b 2
call "%VC%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 3
cd /d "%~dp0..\..\.." || exit /b 4
if not defined RENDER_GL_INCLUDE set "RENDER_GL_INCLUDE=%CD%\build-vc180-m1\packages\include"
if not exist ".fixture-tmp\m01\whole-mask" mkdir ".fixture-tmp\m01\whole-mask"
cd ".fixture-tmp\m01\whole-mask" || exit /b 4
set "TEMP=%CD%"
set "TMP=%CD%"
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /wd4191 /I"%RENDER_GL_INCLUDE%" /Fe:whole_mask_test.exe "%~dp0whole_mask_test.cpp" user32.lib gdi32.lib opengl32.lib
if errorlevel 1 exit /b 5
whole_mask_test.exe
exit /b %errorlevel%
