@echo off
rem Peak+: copies your Brawl Online account from this PC onto the Wii's SD card (install_account.ps1).
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install_account.ps1" %*
echo.
pause
