@echo off
setlocal enableextensions

rem ----------------------------------------------------------------------
rem Build d7a-player.exe (Phase C7.3 skeleton: TCP listener + hex dump).
rem
rem Audio (SDL3) is added in Phase C7.5; for now no third-party deps -
rem just MSVC and the Windows SDK. SDL3 wiring will mirror what
rem dazzler-display/ already does.
rem ----------------------------------------------------------------------

if defined VSCMD_ARG_TGT_ARCH goto :have_msvc

set "vsroot="
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" set "vswhere=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%vswhere%" call :run_vswhere

rem Fallback: vswhere lags fresh VS releases; probe canonical install paths.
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

cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS ^
   /Fe:build\d7a-player.exe /Fo:build\\ ^
   src\main.c ^
   /link ws2_32.lib user32.lib kernel32.lib

set RC=%ERRORLEVEL%
popd
exit /b %RC%
