@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
cd /d "%~dp0..\..\.." || exit /b 1
set "TEMP=%CD%\.fixture-tmp\m01"
set "TMP=%TEMP%"
if /i "%~1"=="--check-only" goto preflight
echo Sign in manually. Keep the whole avatar in view from behind.
echo Let the room load. Walk past the bar twice, pausing at each end.
echo Close the viewer normally. Capture is automatic. No Enter key or video required.
python -B experiments\llrender\proof\avatar.py --launch
if errorlevel 1 (
  echo No complete comparison. The raw local observations are retained.
  pause
  exit /b 1
)
exit /b 0
:preflight
python -B experiments\llrender\proof\avatar.py --check-only
exit /b %errorlevel%
