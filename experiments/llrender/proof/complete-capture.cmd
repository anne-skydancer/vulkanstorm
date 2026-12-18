@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
cd /d "%~dp0..\..\.." || exit /b 1
set "TEMP=%CD%\.fixture-tmp\m01"
set "TMP=%TEMP%"
if /i "%~1"=="--check-only" goto preflight
python -B experiments\llrender\proof\schedule_capture.py --complete --launch
if errorlevel 1 (
  echo Capture or analysis stopped. Any raw packets remain local.
  pause
  exit /b 1
)
exit /b 0
:preflight
python -B experiments\llrender\proof\schedule_capture.py --complete --check-only
exit /b %errorlevel%
