@echo off
setlocal enableextensions

rem ----------------------------------------------------------------------
rem Build d7a-player.exe using SDL3 (audio output).
rem
rem Mirrors dazzler-display/build.bat. Requires SDL2_DIR env var (legacy
rem name kept for continuity) pointing at an SDL3 dev package with the
rem standard Windows VC layout:
rem
rem   %SDL2_DIR%\include\SDL3\SDL.h     (and the rest of the SDL3 headers)
rem   %SDL2_DIR%\lib\x64\SDL3.lib
rem   %SDL2_DIR%\lib\x64\SDL3.dll
rem
rem If SDL2_DIR is unset, fall back to the bundled SDL3 dev pack inside
rem dazzler-display/ so a fresh checkout builds without manual setup.
rem ----------------------------------------------------------------------

if not defined SDL2_DIR set "SDL2_DIR=%~dp0..\dazzler-display\SDL3-3.4.4"

if not exist "%SDL2_DIR%\include\SDL3\SDL.h" (
    echo ERROR: SDL.h not found at "%SDL2_DIR%\include\SDL3\SDL.h".
    echo SDL2_DIR does not appear to point at an SDL3 dev package.
    exit /b 1
)

if defined VSCMD_ARG_TGT_ARCH goto :have_msvc

set "vsroot="
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" set "vswhere=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%vswhere%" call :run_vswhere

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

if not exist "%vsroot%\VC\Auxiliary\Build\vcvarsall.bat" (
    echo ERROR: vcvarsall.bat not found under "%vsroot%".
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

rem Console subsystem (NOT /SUBSYSTEM:WINDOWS): we want stdout
rem visible since C7.4-7.5 still log every frame to the console.
rem A GUI front-end can come later.
cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS ^
   /I "%SDL2_DIR%\include" /I ..\common ^
   /Fe:build\d7a-player.exe /Fo:build\\ ^
   src\main.c ^
   /link ^
   /LIBPATH:"%SDL2_DIR%\lib\x64" ^
   SDL3.lib ws2_32.lib user32.lib kernel32.lib shell32.lib

set RC=%ERRORLEVEL%

if %RC% equ 0 (
    if exist "%SDL2_DIR%\lib\x64\SDL3.dll" (
        copy /Y "%SDL2_DIR%\lib\x64\SDL3.dll" build\SDL3.dll >NUL
    )
)

popd
exit /b %RC%
