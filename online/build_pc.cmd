@echo off
rem Builds the PC test tools (mmprobe, onlineprobe, ppoprobe, roomprobe, mirrorprobe, httpsprobe) with MSVC. Output: ..\.build\pc\
setlocal
set ROOT=%~dp0
set OUT=%ROOT%..\.build\pc
if not exist "%OUT%" mkdir "%OUT%"
set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
for /f "usebackq delims=" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cl /nologo /W3 /O2 /DENET_PPW /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%enet\include" /I"%ROOT%." ^
  "%ROOT%tools\mmprobe.c" "%ROOT%mm.c" "%ROOT%p2p.c" "%ROOT%json.c" "%ROOT%ppw_net_pc.c" ^
  "%ROOT%enet\ppw.c" "%ROOT%enet\callbacks.c" "%ROOT%enet\host.c" "%ROOT%enet\list.c" ^
  "%ROOT%enet\packet.c" "%ROOT%enet\peer.c" "%ROOT%enet\protocol.c" ^
  /Fo"%OUT%\\" /Fe"%OUT%\mmprobe.exe" ws2_32.lib winmm.lib
rem onlineprobe: the online connection (online.c, phase R4) on the second socket, with a ticket search beside it
cl /nologo /W3 /O2 /DENET_PPW /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%enet\include" /I"%ROOT%." ^
  "%ROOT%tools\onlineprobe.c" "%ROOT%online.c" "%ROOT%mm.c" "%ROOT%json.c" "%ROOT%ppw_net_pc.c" ^
  "%ROOT%enet\ppw.c" "%ROOT%enet\callbacks.c" "%ROOT%enet\host.c" "%ROOT%enet\list.c" ^
  "%ROOT%enet\packet.c" "%ROOT%enet\peer.c" "%ROOT%enet\protocol.c" ^
  /Fo"%OUT%\\" /Fe"%OUT%\onlineprobe.exe" ws2_32.lib winmm.lib || exit /b 1
rem ppoprobe: PPOnline's backend (ppo_serve.c, Ranked's GameSetup, the online connection, the reports over https.c and BearSSL) and a bo_session, with a pretend game on the PPOM block
set B=%ROOT%third_party\bearssl
if not exist "%OUT%\ppo" mkdir "%OUT%\ppo"
cl /nologo /W3 /O2 /DENET_PPW /DRR_TEST_ANCHORS /D_CRT_SECURE_NO_WARNINGS /FI"%B%\ppw_config.h" /I"%B%\inc" /I"%B%\src" ^
  /I"%ROOT%enet\include" /I"%ROOT%." ^
  "%ROOT%tools\ppoprobe.c" "%ROOT%ppo_serve.c" "%ROOT%rooms.c" "%ROOT%mirror.c" "%ROOT%online.c" "%ROOT%mm.c" "%ROOT%p2p.c" "%ROOT%json.c" "%ROOT%ppw_net_pc.c" ^
  "%ROOT%ranked_report.c" "%ROOT%https.c" "%ROOT%tools\tcp_pc.c" ^
  "%ROOT%match\bo_control.c" "%ROOT%match\bo_frame.c" "%ROOT%match\bo_gekko.c" "%ROOT%match\bo_setup_hash.c" ^
  "%ROOT%match\bo_start.c" "%ROOT%match\bo_lockstep.c" "%ROOT%match\bo_session.c" "%ROOT%match\ranked_setup.c" ^
  "%ROOT%chat\chat_member.c" "%ROOT%chat\chat.c" "%ROOT%chat\chat_crypto.c" "%ROOT%chat\chat_text.c" "%ROOT%chat\chat_quick.c" ^
  "%ROOT%chat\monocypher\monocypher.c" "%ROOT%chat\monocypher\monocypher-ed25519.c" ^
  "%ROOT%enet\ppw.c" "%ROOT%enet\callbacks.c" "%ROOT%enet\host.c" "%ROOT%enet\list.c" ^
  "%ROOT%enet\packet.c" "%ROOT%enet\peer.c" "%ROOT%enet\protocol.c" ^
  "%B%\src\codec\*.c" "%B%\src\ec\*.c" "%B%\src\hash\*.c" "%B%\src\int\*.c" "%B%\src\mac\*.c" ^
  "%B%\src\rand\*.c" "%B%\src\ssl\*.c" "%B%\src\symcipher\*.c" "%B%\src\x509\*.c" ^
  /Fo"%OUT%\ppo\\" /Fe"%OUT%\ppoprobe.exe" ws2_32.lib winmm.lib || exit /b 1
rem roomprobe: the room CSS against ppo_serve.c's rooms (rooms.c), a room's games against another roomprobe
if not exist "%OUT%\room" mkdir "%OUT%\room"
cl /nologo /W3 /O2 /DENET_PPW /DRR_TEST_ANCHORS /D_CRT_SECURE_NO_WARNINGS /FI"%B%\ppw_config.h" /I"%B%\inc" /I"%B%\src" ^
  /I"%ROOT%enet\include" /I"%ROOT%." ^
  "%ROOT%tools\roomprobe.c" "%ROOT%ppo_serve.c" "%ROOT%rooms.c" "%ROOT%mirror.c" "%ROOT%online.c" "%ROOT%mm.c" "%ROOT%p2p.c" "%ROOT%json.c" "%ROOT%ppw_net_pc.c" ^
  "%ROOT%ranked_report.c" "%ROOT%https.c" "%ROOT%tools\tcp_pc.c" ^
  "%ROOT%match\bo_control.c" "%ROOT%match\bo_frame.c" "%ROOT%match\bo_gekko.c" "%ROOT%match\bo_setup_hash.c" ^
  "%ROOT%match\bo_start.c" "%ROOT%match\bo_lockstep.c" "%ROOT%match\bo_session.c" "%ROOT%match\ranked_setup.c" ^
  "%ROOT%chat\chat_member.c" "%ROOT%chat\chat.c" "%ROOT%chat\chat_crypto.c" "%ROOT%chat\chat_text.c" "%ROOT%chat\chat_quick.c" ^
  "%ROOT%chat\monocypher\monocypher.c" "%ROOT%chat\monocypher\monocypher-ed25519.c" ^
  "%ROOT%enet\ppw.c" "%ROOT%enet\callbacks.c" "%ROOT%enet\host.c" "%ROOT%enet\list.c" ^
  "%ROOT%enet\packet.c" "%ROOT%enet\peer.c" "%ROOT%enet\protocol.c" ^
  "%B%\src\codec\*.c" "%B%\src\ec\*.c" "%B%\src\hash\*.c" "%B%\src\int\*.c" "%B%\src\mac\*.c" ^
  "%B%\src\rand\*.c" "%B%\src\ssl\*.c" "%B%\src\symcipher\*.c" "%B%\src\x509\*.c" ^
  /Fo"%OUT%\room\\" /Fe"%OUT%\roomprobe.exe" ws2_32.lib winmm.lib || exit /b 1
rem mirrorprobe: the live mirror (mirror.c) fed a recorded game, over TCP to tools\peakplus_mirror.py
if not exist "%OUT%\mirror" mkdir "%OUT%\mirror"
cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%." ^
  "%ROOT%tools\mirrorprobe.c" "%ROOT%mirror.c" "%ROOT%json.c" "%ROOT%ppw_net_pc.c" "%ROOT%tools\tcp_pc.c" ^
  "%ROOT%match\bo_control.c" "%ROOT%match\bo_frame.c" "%ROOT%match\bo_gekko.c" "%ROOT%match\bo_setup_hash.c" ^
  "%ROOT%match\bo_start.c" ^
  /Fo"%OUT%\mirror\\" /Fe"%OUT%\mirrorprobe.exe" ws2_32.lib winmm.lib bcrypt.lib || exit /b 1
rem httpsprobe: online/https.c (TLS 1.2 by the vendored BearSSL) over tcp_pc.c, against brawlonline.net
if not exist "%OUT%\bearssl" mkdir "%OUT%\bearssl"
cl /nologo /W3 /O2 /DPPW_HTTPS_MEASURE /D_CRT_SECURE_NO_WARNINGS /FI"%B%\ppw_config.h" /I"%B%\inc" /I"%B%\src" /I"%ROOT%." ^
  "%ROOT%tools\httpsprobe.c" "%ROOT%https.c" "%ROOT%tools\tcp_pc.c" ^
  "%B%\src\codec\*.c" "%B%\src\ec\*.c" "%B%\src\hash\*.c" "%B%\src\int\*.c" "%B%\src\mac\*.c" ^
  "%B%\src\rand\*.c" "%B%\src\ssl\*.c" "%B%\src\symcipher\*.c" "%B%\src\x509\*.c" ^
  /Fo"%OUT%\bearssl\\" /Fe"%OUT%\httpsprobe.exe" ws2_32.lib bcrypt.lib
