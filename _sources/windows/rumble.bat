@echo off
title Bliss-Box API rumble tester
cd /d "%~dp0"
if not exist "rumbletest_api.exe" (
  echo rumbletest_api.exe is missing from "%~dp0"
  pause
  exit /b 1
)
rumbletest_api.exe %1
