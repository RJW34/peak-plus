@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Interop of our chat member with Brawl Online's Rust side (interop\src\main.rs): builds
rem chat_peer.exe (MSVC) and the interop program (cargo, offline, upstream's Cargo.lock) in
rem %CHATOUT%\interop (default C:\t\chat\interop), then runs it. Upstream is not edited.
rem CHATUP overrides where upstream is (default: the repository's upstream\brawlonline.net).
setlocal
set CTEST=%~dp0
if "%CHATUP%"=="" set CHATUP=%CTEST%..\..\..\upstream\brawlonline.net
if "%CHATOUT%"=="" set CHATOUT=C:\t\chat
set IOUT=%CHATOUT%\interop
if not exist "%IOUT%\src" mkdir "%IOUT%\src"
if not exist "%IOUT%\obj" mkdir "%IOUT%\obj"

set "PF86=%ProgramFiles(x86)%"
if "%PF86%"=="" set "PF86=C:\Program Files (x86)"
set "PATH=%PF86%\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq delims=" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cl /nologo /c /TC /std:c11 /O2 /MT /W4 "%CTEST%..\chat.c" "%CTEST%..\chat_crypto.c" "%CTEST%..\chat_text.c" "%CTEST%..\..\json.c" /Fo"%IOUT%\obj\\" || exit /b 1
cl /nologo /c /TC /O2 /MT /W0 "%CTEST%..\monocypher\monocypher.c" "%CTEST%..\monocypher\monocypher-ed25519.c" /Fo"%IOUT%\obj\\" || exit /b 1
cl /nologo /c /std:c++20 /EHsc /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS "%CTEST%chat_peer.cpp" /Fo"%IOUT%\obj\\" || exit /b 1
link /nologo /OUT:"%IOUT%\chat_peer.exe" "%IOUT%\obj\*.obj" || exit /b 1

for %%i in ("%CHATUP%\server") do set UPS=%%~fi
set UPS=%UPS:\=/%
powershell -NoProfile -Command "(Get-Content -Raw '%CTEST%interop\Cargo.toml.in') -replace '@UP@','%UPS%' | Set-Content -NoNewline '%IOUT%\Cargo.toml'" || exit /b 1
copy /y "%CTEST%interop\src\main.rs" "%IOUT%\src\main.rs" >nul
if not exist "%IOUT%\Cargo.lock" copy /y "%CHATUP%\server\Cargo.lock" "%IOUT%\Cargo.lock" >nul
cargo build --offline --release --manifest-path "%IOUT%\Cargo.toml" || exit /b 1
"%IOUT%\target\release\chat-interop.exe" "%IOUT%\chat_peer.exe"
