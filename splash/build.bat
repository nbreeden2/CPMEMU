@echo off
setlocal enableextensions

set SDL2_DIR=D:\VisualStudio\CPMEMU\dazzler-display\SDL3-3.4.4

rem ----------------------------------------------------------------------
rem Build splash.exe using SDL3.
rem
rem Shares the SDL3 dev package that dazzler-display already has, same as
rem tek-display does. If you'd rather have an independent copy, drop one
rem under splash/SDL3-X.Y.Z/ and change SDL2_DIR above.
rem
rem (legacy variable name SDL2_DIR is kept for continuity with
rem dazzler-display's and tek-display's build scripts - it points at SDL3)
rem ----------------------------------------------------------------------

if not defined SDL2_DIR (
    echo ERROR: SDL2_DIR is not set.
    exit /b 1
)

if not exist "%SDL2_DIR%\include\SDL3\SDL.h" (
    echo ERROR: SDL.h not found at "%SDL2_DIR%\include\SDL3\SDL.h".
    echo SDL2_DIR does not appear to point at an SDL3 dev package.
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
    rem vswhere lags VS 18 - probe canonical paths.
    if exist "%ProgramFiles%\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" (
        set "vsroot=%ProgramFiles%\Microsoft Visual Studio\18\Community"
    ) else if exist "%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat" (
        set "vsroot=%ProgramFiles%\Microsoft Visual Studio\2022\Community"
    )
)
if not defined vsroot (
    echo ERROR: no VS installation with C++ tools found.
    exit /b 1
)
call "%vsroot%\VC\Auxiliary\Build\vcvarsall.bat" x64
if errorlevel 1 exit /b 1

:have_msvc
pushd "%~dp0"

if not exist build mkdir build

rem /SUBSYSTEM:WINDOWS so no stray console pops up when the splash runs.
rem /ENTRY:mainCRTStartup keeps the standard int main() entry point.
cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS ^
   /I "%SDL2_DIR%\include" ^
   /Fe:build\splash.exe /Fo:build\\ ^
   src\main.c ^
   /link /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup ^
   /LIBPATH:"%SDL2_DIR%\lib\x64" ^
   SDL3.lib ^
   user32.lib kernel32.lib shell32.lib

set RC=%ERRORLEVEL%

rem Copy SDL3.dll next to the exe so it can load without SDL2_DIR on PATH.
if %RC% equ 0 (
    if exist "%SDL2_DIR%\lib\x64\SDL3.dll" (
        copy /Y "%SDL2_DIR%\lib\x64\SDL3.dll" build\SDL3.dll >NUL
    )
)

popd
exit /b %RC%
