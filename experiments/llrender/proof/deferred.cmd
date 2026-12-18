@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
if not defined VCToolsInstallDir (
  if not defined RENDER_VCVARS exit /b 2
  call "%RENDER_VCVARS%" x64 >nul
  if errorlevel 1 exit /b 3
)
cl.exe /nologo /std:c++20 /EHsc /O2 /W4 /WX /wd4191 /I"%RENDER_GL_INCLUDE%" /Fe:deferred.exe "%~dp0deferred.cpp" user32.lib gdi32.lib opengl32.lib
if errorlevel 1 exit /b 4
if "%1"=="fast" exit /b 0
cl.exe /nologo /std:c++20 /EHsc /O2 /W4 /WX /wd4191 /I"%RENDER_GL_INCLUDE%" /Fe:device_test.exe "%~dp0device_test.cpp" user32.lib gdi32.lib opengl32.lib
if errorlevel 1 exit /b 7
device_test.exe
if errorlevel 1 exit /b 8
for %%t in (resource_plan_test upload_ring_test) do (
  cl.exe /nologo /std:c++20 /EHsc /O2 /W4 /WX /Fe:%%t.exe "%~dp0%%t.cpp"
  if errorlevel 1 exit /b 5
  %%t.exe
  if errorlevel 1 exit /b 6
)
cl.exe /nologo /std:c++20 /EHsc /O2 /W4 /WX /I"%VULKAN_SDK%\Include" /Fe:vk_sync_test.exe "%~dp0vk_sync_test.cpp" /link /LIBPATH:"%VULKAN_SDK%\Lib" vulkan-1.lib
if errorlevel 1 exit /b 9
vk_sync_test.exe
if errorlevel 1 exit /b 10
cl.exe /nologo /std:c++20 /EHsc /O2 /W4 /WX /wd4191 /I"%RENDER_GL_INCLUDE%" /Fe:ring_bench.exe "%~dp0ring_bench.cpp" user32.lib gdi32.lib opengl32.lib
if errorlevel 1 exit /b 11
