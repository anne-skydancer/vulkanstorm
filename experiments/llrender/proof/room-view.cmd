@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal
cd /d "%~dp0..\..\.." || exit /b 1
set "TEMP=%CD%\.fixture-tmp\m01"
set "TMP=%TEMP%"
python -B experiments\llrender\proof\room_view.py %*
if errorlevel 1 (
  echo Replay stopped. The local recordings are unchanged.
  pause
  exit /b 1
)
exit /b 0
