@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
if not defined VCToolsInstallDir (
  if not defined RENDER_VCVARS exit /b 2
  call "%RENDER_VCVARS%" x64 >nul
  if errorlevel 1 exit /b 3
)
cl.exe /nologo /std:c++20 /EHsc /O2 /Zi /W4 /WX /Fo:plan_test.obj /Fe:plan_test.exe "%~dp0plan_test.cpp"
if errorlevel 1 exit /b 6
cl.exe /nologo /std:c++20 /EHsc /O2 /Zi /W4 /WX /wd4191 /I"%RENDER_GL_INCLUDE%" /Fo:probe.obj /Fe:probe.exe "%~dp0probe.cpp" user32.lib gdi32.lib opengl32.lib
if errorlevel 1 exit /b 4
cl.exe /nologo /std:c++20 /EHsc /O2 /fp:precise /Zi /W4 /WX /wd4191 /I"%RENDER_GL_INCLUDE%" /Fo:floor.obj /Fe:floor.exe "%~dp0floor.cpp" user32.lib gdi32.lib opengl32.lib
if errorlevel 1 exit /b 7
cl.exe /nologo /std:c++20 /EHsc /O2 /Zi /W4 /WX /I"%VULKAN_SDK%\Include" /Fo:compute_vk.obj /Fe:compute_vk.exe "%~dp0compute_vk.cpp" "%VULKAN_SDK%\Lib\vulkan-1.lib"
if errorlevel 1 exit /b 5
