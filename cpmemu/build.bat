@echo off
setlocal enableextensions

rem ---------------------------------------------------------------
rem Build cpmemu.exe with MSVC. Locates VS automatically via vswhere.
rem ---------------------------------------------------------------

if defined VSCMD_ARG_TGT_ARCH goto :have_msvc

set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" set "vswhere=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" (
    echo ERROR: vswhere.exe not found.
    echo Run this script from an "x64 Native Tools Command Prompt for VS",
    echo or install Visual Studio 2017 or later.
    exit /b 1
)

set "vsroot="
for /f "usebackq tokens=*" %%i in (`"%vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vsroot=%%i"

if not defined vsroot (
    echo ERROR: no VS installation with C++ tools found.
    exit /b 1
)

if not exist "%vsroot%\VC\Auxiliary\Build\vcvarsall.bat" (
    echo ERROR: vcvarsall.bat not found under "%vsroot%".
    exit /b 1
)

call "%vsroot%\VC\Auxiliary\Build\vcvarsall.bat" x64
if errorlevel 1 exit /b 1

:have_msvc
pushd "%~dp0"

if not exist build mkdir build

cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS ^
   /Fe:build\cpmemu.exe /Fo:build\\ ^
   src\main.c src\cpu.c src\memory.c src\io.c src\tty.c src\hex.c src\fif.c src\trace.c src\monitor.c src\config.c src\bp.c src\disasm.c src\s100.c src\dazzler.c src\control.c src\serial_cmd.c src\serial_tcp.c src\serial_com.c src\serial_file.c src\sio2.c src\sio88.c src\ptr300.c src\sound.c ^
   /link kernel32.lib user32.lib ws2_32.lib winmm.lib

set RC=%ERRORLEVEL%

rem Install the sample CPMEMU.CNF next to the exe on first build. We never
rem overwrite a CNF the user has already customized - that's their config.
if %RC% equ 0 (
    if exist CPMEMU.CNF (
        if not exist build\CPMEMU.CNF copy /Y CPMEMU.CNF build\CPMEMU.CNF >NUL
    )
)

popd
exit /b %RC%
