@echo off
rem Peak+ mirror: shows your Wii's online games live in Brawl Online's replay player (peakplus_mirror.py).
where python >nul 2>nul || (echo Peak+ mirror needs Python 3: https://www.python.org/downloads/ & pause & exit /b 1)
python "%~dp0peakplus_mirror.py" %*
echo.
pause
