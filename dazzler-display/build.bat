@echo off
setlocal enableextensions

if not defined SDL2_DIR set "SDL2_DIR=%~dp0..\dazzler-display\SDL3-3.4.4"

rem ----------------------------------------------------------------------
rem Build dazzler-display.exe using SDL3.
rem
rem Requires SDL2_DIR (legacy env var name kept for continuity) to point
rem at an SDL3 development package with the standard Windows VC layout:
rem
rem   %SDL2_DIR%\include\SDL3\SDL.h     (and the rest of the SDL3 headers)
rem   %SDL2_DIR%\lib\x64\SDL3.lib
rem   %SDL2_DIR%\lib\x64\SDL3.dll
rem
rem Get SDL3 from https://libsdl.org/ (SDL3-X.X.X-win32-x64.zip dev
rem package or SDL3-devel-X.X.X-VC.zip) and point SDL2_DIR at the
rem extracted folder. See README.md.
rem ----------------------------------------------------------------------

if not defined SDL2_DIR (
    echo ERROR: SDL2_DIR is not set.
    echo.
    echo Download SDL2-devel-X.X.X-VC.zip from https://libsdl.org/,
    echo extract it, and set SDL2_DIR to the extracted folder, e.g.:
    echo.
    echo     set SDL2_DIR=C:\libs\SDL2-2.30.0
    echo.
    echo See README.md for details.
    exit /b 1
)

if not exist "%SDL2_DIR%\include\SDL3\SDL.h" (
    echo ERROR: SDL.h not found at "%SDL2_DIR%\include\SDL3\SDL.h".
    echo SDL2_DIR does not appear to point at an SDL3 dev package.
    exit /b 1
)

if defined VSCMD_ARG_TGT_ARCH goto :have_msvc

set "vsroot="
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" set "vswhere=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
rem In a subroutine: cmd misparses "(x86)" inside parenthesised blocks.
if exist "%vswhere%" call :run_vswhere

rem vswhere can lag a new VS release (VS 18 / 2026 returns nothing), so
rem fall back to the canonical install folders.

if not defined vsroot (
    for %%V in (18 17 16 15) do (
        for %%E in (Community Professional Enterprise BuildTools Preview) do (
            call :try_vsroot "%ProgramFiles%\Microsoft Visual Studio\%%V\%%E"
            call :try_vsroot "%ProgramFiles(x86)%\Microsoft Visual Studio\%%V\%%E"
        )
    )
)

if not defined vsroot (
    echo ERROR: no Visual Studio with C++ tools found.
    exit /b 1
)

call "%vsroot%\VC\Auxiliary\Build\vcvarsall.bat" x64
if errorlevel 1 exit /b 1

goto :have_msvc

:run_vswhere
for /f "usebackq tokens=*" %%i in (`"%vswhere%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do set "vsroot=%%i"
exit /b 0

:try_vsroot
if defined vsroot exit /b 0
if exist "%~1\VC\Auxiliary\Build\vcvarsall.bat" set "vsroot=%~1"
exit /b 0

:have_msvc
pushd "%~dp0"

if not exist build mkdir build

rem /SUBSYSTEM:WINDOWS so `start dazzler-display.exe` from a .bat
rem doesn't pop a separate console window. main.c attaches to the
rem parent console (when one exists) so diagnostic output is still
rem visible when launched directly from a shell.
cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS ^
   /I "%SDL2_DIR%\include" /I ..\common ^
   /Fe:build\dazzler-display.exe /Fo:build\\ ^
   src\main.c ^
   /link /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup ^
   /LIBPATH:"%SDL2_DIR%\lib\x64" ^
   SDL3.lib ^
   ws2_32.lib user32.lib kernel32.lib shell32.lib

set RC=%ERRORLEVEL%

rem Copy SDL3.dll next to the exe so it can load without SDL2_DIR on PATH.
if %RC% equ 0 (
    if exist "%SDL2_DIR%\lib\x64\SDL3.dll" (
        copy /Y "%SDL2_DIR%\lib\x64\SDL3.dll" build\SDL3.dll >NUL
    )
)

popd
exit /b %RC%
