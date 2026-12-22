@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Builds chatprobe.exe: the chat member (online\chat) on the online connection (online\online.c), for
rem the local mm with BO's mmclient as the other member (CHAT_PLAN C1's open gate). Output: %%CHATOUT%%.
setlocal
set T=%~dp0
set C=%T%..
set O=%T%..\..
if "%CHATOUT%"=="" set CHATOUT=C:\t\chat
if not exist "%CHATOUT%\probe" mkdir "%CHATOUT%\probe"
set "PF86=%ProgramFiles(x86)%"
set "PATH=%PF86%\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq delims=" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cl /nologo /O2 /MT /W3 /DENET_PPW /D_CRT_SECURE_NO_WARNINGS /I"%O%\enet\include" /I"%O%" /I"%C%\monocypher" "%T%chatprobe.c" "%C%\chat.c" "%C%\chat_crypto.c" "%C%\chat_text.c" "%C%\chat_quick.c" "%C%\monocypher\monocypher.c" "%C%\monocypher\monocypher-ed25519.c" "%O%\online.c" "%O%\mm.c" "%O%\json.c" "%O%\ppw_net_pc.c" "%O%\enet\ppw.c" "%O%\enet\callbacks.c" "%O%\enet\host.c" "%O%\enet\list.c" "%O%\enet\packet.c" "%O%\enet\peer.c" "%O%\enet\protocol.c" /Fo"%CHATOUT%\probe\\" /Fe"%CHATOUT%\chatprobe.exe" ws2_32.lib winmm.lib shell32.lib
