@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
cd /d "%~dp0..\..\.." || exit /b 1
set "TEMP=%CD%\.fixture-tmp\m01"
set "TMP=%TEMP%"
if /i "%~1"=="--check-only" goto preflight
if not "%~1"=="" exit /b 2
python -B experiments\llrender\proof\schedule_capture.py --quality --launch
if errorlevel 1 (
  echo Capture or analysis stopped. Any raw packets remain local.
  pause
  exit /b 1
)
exit /b 0
:preflight
python -B experiments\llrender\proof\schedule_capture.py --quality --check-only
exit /b %errorlevel%
