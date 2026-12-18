@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
cd /d "%~dp0..\..\.." || exit /b 1
set "TEMP=%CD%\.fixture-tmp\m01"
set "TMP=%TEMP%"
if /i "%~1"=="--check-only" goto preflight
echo Sign in manually and frame the floor at a shallow angle.
echo When ready, return here and press Enter. Switch back to the viewer.
echo Over 40 seconds, hold, tilt slowly to steep, hold and return.
echo Keep the viewer visible. Close normally afterwards to save the trace.
python -B experiments\llrender\proof\qualify.py --wait 0 --floor-sweep
if errorlevel 1 (
  echo The session did not finish. The viewer stays under your control.
  pause
  exit /b 1
)
exit /b 0
:preflight
python -B experiments\llrender\proof\qualify.py --check-only --floor-sweep
exit /b %errorlevel%
