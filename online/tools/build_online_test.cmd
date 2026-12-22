@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Builds and runs test_online.cpp (phase R4): online.c against upstream's RoomMessages.cpp and
rem GameAlive.cpp, compiled unedited from upstream\brawlonline.net with its picojson. Output and objects
rem go to %%ONLINEOUT%% (default C:\t\online-test). ONLINEUP overrides where upstream is.
setlocal
set T=%~dp0
set O=%T%..
if "%ONLINEUP%"=="" set ONLINEUP=%T%..\..\upstream\brawlonline.net
if "%ONLINEOUT%"=="" set ONLINEOUT=C:\t\online-test
if not exist "%ONLINEOUT%\obj" mkdir "%ONLINEOUT%\obj"
set "PF86=%ProgramFiles(x86)%"
set "PATH=%PF86%\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq delims=" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cl /nologo /c /TC /O2 /MT /W3 /DENET_PPW /D_CRT_SECURE_NO_WARNINGS /I"%O%\enet\include" /I"%O%" "%O%\online.c" "%O%\json.c" "%O%\ppw_net_pc.c" "%O%\enet\ppw.c" "%O%\enet\callbacks.c" "%O%\enet\host.c" "%O%\enet\list.c" "%O%\enet\packet.c" "%O%\enet\peer.c" "%O%\enet\protocol.c" /Fo"%ONLINEOUT%\obj\\" >nul || exit /b 1
cl /nologo /c /std:c++20 /utf-8 /EHsc /O2 /MT /W3 /wd4244 /wd4267 /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /I"%O%\chat\test\shim" /I"%ONLINEUP%\core\include" /I"%ONLINEUP%\dolphin\Externals\picojson" /I"%O%\match\test\shim" /I"%O%" "%ONLINEUP%\core\src\Online\RoomMessages.cpp" "%ONLINEUP%\core\src\Online\GameAlive.cpp" "%ONLINEUP%\core\src\Online\MatchRules.cpp" "%T%test_online.cpp" /Fo"%ONLINEOUT%\obj\\" || exit /b 1
link /nologo /OUT:"%ONLINEOUT%\test_online.exe" "%ONLINEOUT%\obj\*.obj" ws2_32.lib winmm.lib || exit /b 1
"%ONLINEOUT%\test_online.exe"
