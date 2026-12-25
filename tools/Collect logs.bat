@echo off
rem Peak+: checks your SD card install and zips safe diagnostic logs to your Desktop (collect_logs.ps1).
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0collect_logs.ps1" %*
echo.
pause
