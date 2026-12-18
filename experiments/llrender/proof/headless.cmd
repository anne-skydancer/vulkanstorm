@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
if not defined VCToolsInstallDir (
  if not defined RENDER_VCVARS exit /b 2
  call "%RENDER_VCVARS%" x64 >nul
  if errorlevel 1 exit /b 3
)
cl.exe /nologo /std:c++20 /EHsc /O2 /W4 /WX /I"%VULKAN_SDK%\Include" /Fe:headless.exe "%~dp0headless.cpp" /link /LIBPATH:"%VULKAN_SDK%\Lib" vulkan-1.lib
if errorlevel 1 exit /b 4
