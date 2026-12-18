@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VC=%%i"
if not defined VC exit /b 2
call "%VC%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 3
cd /d "%~dp0..\..\.."
if not exist ".fixture-tmp\m01" mkdir ".fixture-tmp\m01"
cd ".fixture-tmp\m01"
set "TEMP=%CD%"
set "TMP=%CD%"
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /Fe:extract_test.exe "%~dp0extract_test.cpp"
if errorlevel 1 exit /b 4
python -B "%~dp0extract_test.py" "%CD%\extract_test.exe"
if errorlevel 1 exit /b 5
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /Fe:capture.exe "%~dp0capture.cpp" user32.lib d3d11.lib dwmapi.lib windowsapp.lib
exit /b %errorlevel%
