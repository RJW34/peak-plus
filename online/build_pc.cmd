@echo off
rem Builds the PC test tools (mmprobe, ppoprobe) with MSVC. Output: ..\.build\pc\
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
rem ppoprobe: PPOnline's backend (ppo_serve.c) and a bo_session, with a pretend game on the PPOM block
cl /nologo /W3 /O2 /DENET_PPW /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%enet\include" /I"%ROOT%." ^
  "%ROOT%tools\ppoprobe.c" "%ROOT%ppo_serve.c" "%ROOT%mm.c" "%ROOT%p2p.c" "%ROOT%json.c" "%ROOT%ppw_net_pc.c" ^
  "%ROOT%match\bo_control.c" "%ROOT%match\bo_frame.c" "%ROOT%match\bo_gekko.c" "%ROOT%match\bo_setup_hash.c" ^
  "%ROOT%match\bo_start.c" "%ROOT%match\bo_lockstep.c" "%ROOT%match\bo_session.c" ^
  "%ROOT%enet\ppw.c" "%ROOT%enet\callbacks.c" "%ROOT%enet\host.c" "%ROOT%enet\list.c" ^
  "%ROOT%enet\packet.c" "%ROOT%enet\peer.c" "%ROOT%enet\protocol.c" ^
  /Fo"%OUT%\\" /Fe"%OUT%\ppoprobe.exe" ws2_32.lib winmm.lib
