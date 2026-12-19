@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
if not defined VCToolsInstallDir (
  if not defined RENDER_VCVARS exit /b 2
  call "%RENDER_VCVARS%" x64 >nul
  if errorlevel 1 exit /b 3
)
for %%t in (view_family_test scene_lists_test device_test scene_replay) do (
  cl.exe /nologo /std:c++20 /EHsc /O2 /W4 /WX /wd4191 /I"%RENDER_GL_INCLUDE%" /Fe:%%t.exe "%~dp0%%t.cpp" user32.lib gdi32.lib opengl32.lib
  if errorlevel 1 exit /b 4
)
for %%t in (view_family_test scene_lists_test device_test) do (
  %%t.exe
  if errorlevel 1 exit /b 5
)
exit /b 0
