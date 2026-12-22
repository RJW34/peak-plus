@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Builds and runs the chat core's tests with MSVC: online\chat's C
rem against Brawl Online's own ChatCrypto.cpp and ChatText.cpp from upstream\brawlonline.net
rem (unedited; test\shim stands in for the two Dolphin headers they include), with picojson from the
rem same tree. Nothing upstream is edited. Output and objects go to %CHATOUT% (default C:\t\chat).
rem   build_chat_tests.cmd          build, then run
rem   build_chat_tests.cmd nobuild  run only
rem CHATUP overrides where upstream is (default: the repository's upstream\brawlonline.net).
setlocal
set CTEST=%~dp0
set CCHAT=%CTEST%..
set CONLINE=%CTEST%..\..
if "%CHATUP%"=="" set CHATUP=%CTEST%..\..\..\upstream\brawlonline.net
if "%CHATOUT%"=="" set CHATOUT=C:\t\chat
if not exist "%CHATUP%\core\src\Online\ChatCrypto.cpp" (
  echo upstream not found at %CHATUP%: set CHATUP
  exit /b 1
)
if not exist "%CHATOUT%\obj" mkdir "%CHATOUT%\obj"
if /i "%1"=="nobuild" goto run

set "PF86=%ProgramFiles(x86)%"
if "%PF86%"=="" set "PF86=C:\Program Files (x86)"
set "PATH=%PF86%\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq delims=" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

rem Ours, as C (with the vendored Monocypher, which upstream's ChatCrypto.cpp links against too)
cl /nologo /c /TC /std:c11 /O2 /MT /W4 /wd4127 /D_CRT_SECURE_NO_WARNINGS "%CCHAT%\chat.c" "%CCHAT%\chat_crypto.c" "%CCHAT%\chat_text.c" "%CCHAT%\chat_quick.c" "%CONLINE%\json.c" /Fo"%CHATOUT%\obj\\" || exit /b 1
cl /nologo /c /TC /O2 /MT /W0 "%CCHAT%\monocypher\monocypher.c" "%CCHAT%\monocypher\monocypher-ed25519.c" /Fo"%CHATOUT%\obj\\" || exit /b 1
rem Upstream's chat crypto and text cleaner, and the tests
set CXX=cl /nologo /c /std:c++20 /utf-8 /EHsc /O2 /MT /W3 /wd4244 /wd4267 /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX
set INC=/I"%CTEST%shim" /I"%CHATUP%\core\include" /I"%CHATUP%\dolphin\Externals\picojson" /I"%CCHAT%\monocypher"
%CXX% %INC% "%CHATUP%\core\src\Online\ChatCrypto.cpp" "%CHATUP%\core\src\Online\ChatText.cpp" "%CTEST%test_chat.cpp" /Fo"%CHATOUT%\obj\\" || exit /b 1
link /nologo /OUT:"%CHATOUT%\chat_tests.exe" "%CHATOUT%\obj\*.obj" || exit /b 1

:run
"%CHATOUT%\chat_tests.exe" "%CHATUP%"
