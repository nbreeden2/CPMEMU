@echo off
setlocal enableextensions

rem ----------------------------------------------------------------------
rem Build dazzler-display.exe using SDL2.
rem
rem Requires SDL2_DIR to point at an SDL2 development package with the
rem standard Windows VC layout:
rem
rem   %SDL2_DIR%\include\SDL.h          (and the rest of the SDL2 headers)
rem   %SDL2_DIR%\lib\x64\SDL2.lib
rem   %SDL2_DIR%\lib\x64\SDL2main.lib
rem   %SDL2_DIR%\lib\x64\SDL2.dll
rem
rem Get the dev package from https://libsdl.org/ (SDL2-devel-X.X.X-VC.zip)
rem and set SDL2_DIR to where you extracted it. See README.md.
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

if not exist "%SDL2_DIR%\include\SDL.h" (
    echo ERROR: SDL.h not found at "%SDL2_DIR%\include\SDL.h".
    echo SDL2_DIR does not appear to point at an SDL2 dev package.
    exit /b 1
)

if defined VSCMD_ARG_TGT_ARCH goto :have_msvc

set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" set "vswhere=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" (
    echo ERROR: vswhere.exe not found. Install Visual Studio 2017+.
    exit /b 1
)

set "vsroot="
for /f "usebackq tokens=*" %%i in (`"%vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vsroot=%%i"
if not defined vsroot (
    echo ERROR: no VS installation with C++ tools found.
    exit /b 1
)
call "%vsroot%\VC\Auxiliary\Build\vcvarsall.bat" x64
if errorlevel 1 exit /b 1

:have_msvc
pushd "%~dp0"

if not exist build mkdir build

cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS ^
   /I "%SDL2_DIR%\include" ^
   /Fe:build\dazzler-display.exe /Fo:build\\ ^
   src\main.c ^
   /link /SUBSYSTEM:CONSOLE ^
   /LIBPATH:"%SDL2_DIR%\lib\x64" ^
   SDL2.lib SDL2main.lib ^
   ws2_32.lib user32.lib kernel32.lib shell32.lib

set RC=%ERRORLEVEL%

rem Copy SDL2.dll next to the exe so it can load without SDL2_DIR on PATH.
if %RC% equ 0 (
    if exist "%SDL2_DIR%\lib\x64\SDL2.dll" (
        copy /Y "%SDL2_DIR%\lib\x64\SDL2.dll" build\SDL2.dll >NUL
    )
)

popd
exit /b %RC%
