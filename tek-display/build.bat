@echo off
setlocal enableextensions

if not defined SDL2_DIR set "SDL2_DIR=%~dp0..\dazzler-display\SDL3-3.4.4"

rem ----------------------------------------------------------------------
rem Build tek-display.exe using SDL3.
rem
rem We share the SDL3 dev package that dazzler-display already has, since
rem keeping both display programs on the same SDL3 version is the path of
rem least surprise. If you'd rather have an independent copy, drop one
rem under tek-display/SDL3-X.Y.Z/ and change SDL2_DIR above.
rem
rem Layout SDL2_DIR must point at:
rem   %SDL2_DIR%\include\SDL3\SDL.h
rem   %SDL2_DIR%\lib\x64\SDL3.lib
rem   %SDL2_DIR%\lib\x64\SDL3.dll
rem
rem (legacy variable name SDL2_DIR is kept for continuity with
rem dazzler-display's build script - it points at SDL3 in both)
rem ----------------------------------------------------------------------

if not defined SDL2_DIR (
    echo ERROR: SDL2_DIR is not set.
    echo See README.md for setup.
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

rem /SUBSYSTEM:WINDOWS so `start tek-display.exe` from a .bat doesn't
rem pop a separate console window. main.c attaches to the parent
rem console (when one exists) so diagnostic output is still visible
rem when launched directly from a shell.
cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS ^
   /I "%SDL2_DIR%\include" /I ..\common ^
   /Fe:build\tek-display.exe /Fo:build\\ ^
   src\main.c src\tube.c src\tek4010.c src\font_8x16.c ^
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
