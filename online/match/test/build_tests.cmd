@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Builds and runs the S2 and S3 tests with MSVC: our C (online\match, online\json.c) against Brawl
rem Online's own code from upstream\brawlonline.net (GekkoNet + zpp_bits, PeerData.cpp, and the
rem session functions extract_upstream.py copies out of GameplaySession.cpp). Nothing upstream is
rem edited. Output and objects go to %S2OUT% (default C:\t\s2; the S3 session used C:\t\s3).
rem   build_tests.cmd          build, then run
rem   build_tests.cmd nobuild  run only
setlocal
rem (variable names carry S2: vcvars' winsdk.bat uses MATCH for itself)
set S2TEST=%~dp0
set S2MATCH=%S2TEST%..
set S2ONLINE=%S2TEST%..\..
set S2UP=%S2TEST%..\..\..\upstream\brawlonline.net
set S2GK=%S2UP%\dolphin\Source\Core\Core\Brawlback\include\gekkonet\GekkoLib
if "%S2OUT%"=="" set S2OUT=C:\t\s2
if exist "%S2OUT%\obj\upstream_fns.obj" del "%S2OUT%\obj\upstream_fns.obj"
if exist "%S2OUT%\obj\upstream_start_fns.obj" del "%S2OUT%\obj\upstream_start_fns.obj"
if not exist "%S2OUT%\obj" mkdir "%S2OUT%\obj"
if not exist "%S2OUT%\gen" mkdir "%S2OUT%\gen"
if /i "%1"=="nobuild" goto run

rem vswhere goes on the PATH: vcvars runs it by name, and so do we (the ")" of "(x86)" inside the
rem for would end it; a shell that started this one may not pass ProgramFiles(x86) on)
set "PF86=%ProgramFiles(x86)%"
if "%PF86%"=="" set "PF86=C:\Program Files (x86)"
set "PATH=%PF86%\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq delims=" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

python -I "%S2TEST%extract_upstream.py" "%S2UP%" "%S2OUT%\gen\upstream_fns.cpp" "%S2OUT%\gen\upstream_start_fns.cpp" || exit /b 1

set CXX=cl /nologo /c /std:c++20 /EHsc /O2 /MT /W3 /wd4244 /wd4267 /wd4018 /wd4146 /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX
set INC=/I"%S2TEST%shim" /I"%S2TEST%." /I"%S2MATCH%" /I"%S2ONLINE%" /I"%S2UP%\core\include" /I"%S2UP%\dolphin\Externals\picojson" /I"%S2GK%\include" /I"%S2GK%\include\private" /I"%S2GK%\thirdparty"

rem Brawl Online's GekkoNet (static, without its asio adapter)
%CXX% /DGEKKONET_STATIC /DGEKKONET_NO_ASIO %INC% "%S2GK%\src\*.cpp" /Fo"%S2OUT%\obj\\" || exit /b 1
rem Brawl Online's PeerData.cpp (the extracted session functions are compiled inside test_upstream.cpp)
%CXX% %INC% "%S2UP%\core\src\Rollback\PeerData.cpp" /Fo"%S2OUT%\obj\\" || exit /b 1
rem Ours, as C
cl /nologo /c /std:c11 /O2 /MT /W4 /wd4127 /D_CRT_SECURE_NO_WARNINGS "%S2MATCH%\bo_gekko.c" "%S2MATCH%\bo_frame.c" "%S2MATCH%\bo_control.c" "%S2MATCH%\bo_setup_hash.c" "%S2MATCH%\bo_start.c" "%S2MATCH%\bo_lockstep.c" "%S2MATCH%\bo_session.c" "%S2ONLINE%\json.c" "%S2ONLINE%\update.c" "%S2ONLINE%\update_slots.c" "%S2ONLINE%\crypto\sha256.c" "%S2ONLINE%\crypto\monocypher.c" /Fo"%S2OUT%\obj\\" || exit /b 1
rem The tests
%CXX% /DGEKKONET_STATIC /DGEKKONET_NO_ASIO %INC% /I"%S2OUT%\gen" "%S2TEST%test_main.cpp" "%S2TEST%test_gekko.cpp" "%S2TEST%test_session.cpp" "%S2TEST%test_frame.cpp" "%S2TEST%test_upstream.cpp" "%S2TEST%test_start.cpp" "%S2TEST%test_bo_session.cpp" "%S2TEST%test_lockstep.cpp" "%S2TEST%test_update.cpp" /Fo"%S2OUT%\obj\\" || exit /b 1
link /nologo /OUT:"%S2OUT%\s2_tests.exe" "%S2OUT%\obj\*.obj" || exit /b 1

:run
"%S2OUT%\s2_tests.exe"
