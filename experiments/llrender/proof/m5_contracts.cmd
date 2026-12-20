@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
if not defined VCToolsInstallDir (
  if not defined RENDER_VCVARS exit /b 2
  call "%RENDER_VCVARS%" x64 >nul
  if errorlevel 1 exit /b 3
)
for %%t in (live_world_test mesh_arena_test alpha_stream_test alpha_submission_test alpha_material_test alpha_owned_test alpha_indirect_test geometry_arena_test opaque_gbuffer_test first_mesh_test mesh_supply_test stall_test window_surface_test window_geometry_test texture_units_test input_diagnostics_test sun_depth_test proxy_visibility_test sun_ranges_test) do (
  cl.exe /nologo /std:c++20 /EHsc /O2 /W4 /WX /wd4191 /I"%RENDER_GL_INCLUDE%" /Fe:%%t.exe "%~dp0%%t.cpp" user32.lib gdi32.lib opengl32.lib
  if errorlevel 1 exit /b 4
  %%t.exe
  @rem Windows exception codes such as 0xc0000008 are signed negative.
  if not errorlevel 0 exit /b 5
  if errorlevel 1 exit /b 5
)
cl.exe /nologo /std:c++20 /EHsc /O2 /W4 /WX /wd4191 /I"%RENDER_GL_INCLUDE%" /Fe:alpha_measure_test.exe "%~dp0alpha_measure_test.cpp" user32.lib gdi32.lib opengl32.lib
if errorlevel 1 exit /b 6
alpha_measure_test.exe "%~dp0..\..\..\indra\newview\app_settings\shaders\class1\deferred\alphaStochasticCurrentF.glsl"
if not errorlevel 0 exit /b 7
if errorlevel 1 exit /b 7
exit /b 0
