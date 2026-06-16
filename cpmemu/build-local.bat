@echo off
setlocal enableextensions

rem ---------------------------------------------------------------
rem build-local.bat - LOCAL-USE-ONLY build of cpmemu with the in-process
rem FIF disk core (FIF=local, Path A). Produces build-local\cpmemutk.exe.
rem
rem This links the local-use-only `fifc` module (a C port of David
rem McNaughton's fifDirSrv, NOT for redistribution). The default build.bat
rem build is unaffected and never links fifc.
rem ---------------------------------------------------------------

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
if not exist build-local mkdir build-local

cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS /DFIF_LOCAL ^
   /I src\cromemco_fdc /I src\cromemco_tuart /I ..\fifc ^
   /Fe:build-local\cpmemutk.exe /Fo:build-local\\ ^
   src\main.c src\cpu.c src\memory.c src\io.c src\tty.c src\hex.c src\fif.c src\trace.c src\monitor.c src\config.c src\bp.c src\bpio.c src\disasm.c src\s100.c src\dazzler.c src\control.c src\serial_cmd.c src\serial_tcp.c src\serial_com.c src\serial_file.c src\serial_modem.c src\sio2.c src\sio88.c src\ptr300.c src\sound.c src\rtc.c src\dcdd.c src\am9511_card.c src\snapshot.c src\am9511\am9511.c src\am9511\floatcnv.c src\am9511\ova.c src\cromemco_tuart_card.c src\cromemco_tuart\cromemco-tu-art.c src\cromemco_tuart\cromemco-hal.c src\cromemco_fdc_card.c src\cromemco_fdc\cromemco-fdc.c src\cromemco_fdc\cromemco-fdc-stubs.c src\cromemco_d7a_card.c ^
   ..\fifc\fif_geom.c ..\fifc\fif_disk.c ..\fifc\fif_image.c ..\fifc\fif_directory.c ..\fifc\fif_dirfs.c ..\fifc\fif_diskmap.c ..\fifc\fif_local_glue.c ^
   /link kernel32.lib user32.lib ws2_32.lib winmm.lib

set RC=%ERRORLEVEL%

rem Install the turnkey CNF next to the exe (never overwrite an existing one).
if %RC% equ 0 (
    if exist tk.cnf (
        if not exist build-local\CPMEMU.CNF copy /Y tk.cnf build-local\CPMEMU.CNF >NUL
    )
)

popd
exit /b %RC%
