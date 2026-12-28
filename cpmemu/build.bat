@echo off
setlocal enableextensions

rem ---------------------------------------------------------------
rem Build cpmemu.exe with MSVC. Locates VS automatically via vswhere.
rem ---------------------------------------------------------------

if defined VSCMD_ARG_TGT_ARCH goto :have_msvc

set "vsroot="

rem First try vswhere - it's the supported way to find a VS install.
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" set "vswhere=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
rem In a subroutine because cmd's parser misparses "(x86)" inside parenthesised
rem if-blocks; isolating the for/f keeps it robust if this code is ever moved.
if exist "%vswhere%" call :run_vswhere

rem Fallback: vswhere can lag a fresh VS release (we've seen this with VS 18 -
rem the installer-shipped vswhere returns empty even though VC tools are
rem present). Probe the canonical install layout directly.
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
    echo Tried vswhere and canonical install paths under
    echo "%ProgramFiles%\Microsoft Visual Studio\" and
    echo "%ProgramFiles(x86)%\Microsoft Visual Studio\".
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

rem /I src\cromemco_tuart and /I src\cromemco_fdc resolve <unistd.h>
rem and other POSIX includes referenced by the vendored Z80pack Cromemco
rem code to local shim headers. Each shim folder also contains
rem generically-named sim.h / log.h / etc.; those are reached via the
rem ""..."" same-directory search rule and DO NOT leak to other source
rem files. If you ever add a cpmemu file named the same as a shim
rem header (sim.h, simglb.h, log.h, ...), expect a name collision.
rem
rem Note: cromemco_tuart and cromemco_fdc each carry their OWN copies
rem of the shared shim names. Keep them separate - the FDC needs
rem stdbool in sim.h and an O_BINARY override in unistd.h that the
rem TUART doesn't, and trying to share would mean one set of shims
rem catering to the union of both cards' needs.
cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS /DFIF_LOCAL ^
   /I src\cromemco_fdc /I src\cromemco_tuart /I src\cromemco_wdi /I ..\fifc /I ..\common ^
   /Fe:build\cpmemu.exe /Fo:build\\ ^
   src\main.c src\cpu.c src\memory.c src\io.c src\tty_win.c src\hex.c src\fif.c src\trace.c src\monitor.c src\docs_open_win.c src\speed_meter.c src\config.c src\bp.c src\bpio.c src\disasm.c src\s100.c src\card_desc.c src\tooling.c src\companions.c src\autostart_win.c src\bglog.c src\dazzler.c src\panel.c src\diskview.c src\machine.c src\control.c src\serial_cmd.c src\serial_tcp.c src\serial_com_win.c src\serial_file.c src\serial_modem.c src\serial_midi_win.c src\midi_parse.c src\sio2.c src\sio88.c src\ptr300.c src\sound.c src\sound_midi.c src\rtc.c src\dcdd.c src\disk_activity.c src\disk_timing.c src\am9511_card.c src\snapshot.c src\am9511\am9511.c src\am9511\floatcnv.c src\am9511\ova.c src\cromemco_tuart_card.c src\cromemco_tuart\cromemco-tu-art.c src\cromemco_tuart\cromemco-hal.c src\cromemco_fdc_card.c src\cromemco_fdc\cromemco-fdc.c src\cromemco_fdc\cromemco-fdc-stubs.c src\cromemco_d7a_card.c src\cromemco_sdi.c src\imsai_vio.c src\proctec_vdm.c src\tarbell.c src\proctec_cuts.c src\cromemco_wdi_card.c src\cromemco_wdi\cromemco-wdi.c ^
   ..\fifc\fif_geom.c ..\fifc\fif_disk.c ..\fifc\fif_image.c ..\fifc\fif_directory.c ..\fifc\fif_dirfs.c ..\fifc\fif_diskmap.c ..\fifc\fif_local_glue.c ^
   /link kernel32.lib user32.lib ws2_32.lib winmm.lib shell32.lib shlwapi.lib

set RC=%ERRORLEVEL%

rem Card descriptors must list exactly the keys config.c parses
rem (PROFILE_EDITOR.md section 5). Skipped if Python isn't installed.
if %RC% equ 0 (
    where python >NUL 2>&1
    if errorlevel 1 (
        echo keys: python not found - descriptor key check skipped
    ) else (
        python tests\config\keys.py
        if errorlevel 1 set RC=1
        rem profiles\default.cnf is generated from the descriptors (section 9).
        python tests\config\default_cnf.py
        if errorlevel 1 set RC=1
        rem So is GUIDE.md Appendix A (section 8.4).
        python ..\packaging\gen-cnf-ref.py --check
        if errorlevel 1 set RC=1
        rem Each profile's companion programs (COMPANIONS.md section 5).
        python tests\config\companions_check.py
        if errorlevel 1 set RC=1
        python tests\build\sources_check.py
        if errorlevel 1 set RC=1
    )
)

rem Install the sample CPMEMU.CNF, modem-phonebook.txt, and profiles\*.cnf
rem next to the exe on first build. We never overwrite anything that already
rem exists - those are the user's config files.
if %RC% equ 0 (
    if exist CPMEMU.CNF (
        if not exist build\CPMEMU.CNF copy /Y CPMEMU.CNF build\CPMEMU.CNF >NUL
    )
    if exist modem-phonebook.txt (
        if not exist build\modem-phonebook.txt copy /Y modem-phonebook.txt build\modem-phonebook.txt >NUL
    )
    if exist profiles (
        if not exist build\profiles mkdir build\profiles
        for %%P in (profiles\*.cnf) do (
            if not exist build\%%P copy /Y %%P build\%%P >NUL
        )
    )
    rem Copy the boot ROMs into build\rom\ so the CNFs' ROM = rom\*.hex
    rem paths are build-local: the build\ folder stays self-contained and
    rem portable (copy it elsewhere and the ROMs travel with it).
    if exist ..\rom (
        if not exist build\rom mkdir build\rom
        for %%R in (..\rom\*.hex) do (
            if not exist build\rom\%%~nxR copy /Y %%R build\rom\%%~nxR >NUL
        )
    )
    rem Seed the IMSAI FIF, Cromemco 16FDC/WDI, Altair 88-DCDD and Tarbell disk sets
    rem from the curated corpus the packager ships (dist\Disks\, local-only),
    rem so the profiles find ..\disks\FIF\diskmap.json (quiet, panel, dazzler
    rem ...), ..\disks\CFDC (cromemco/cdos/cromix/z1) and ..\disks\DCDD
    rem (altair), ..\disks\TARBELL (altair-vdm). First build only: an existing folder is never touched (the
    rem images are writable and hold the user's work).
    for %%D in (FIF CFDC DCDD TARBELL) do (
        if exist ..\dist\Disks\%%D if not exist build\disks\%%D (
            xcopy /E /I /Q /Y ..\dist\Disks\%%D build\disks\%%D >NUL
            echo Seeded build\disks\%%D from dist\Disks\%%D
        )
    )
    rem The CUTS tapes folder (TAPE n NEW at the monitor makes tapes there).
    if not exist build\tapes\README.txt (
        if not exist build\tapes mkdir build\tapes
        copy /Y ..\packaging\tapes\README.txt build\tapes\README.txt >NUL
    )
    rem Sound cartridges (SOUND_CART = ..\carts\NAME in the profiles) and
    rem the GameNight and Christmas launchers, as the package lays them out. A cartridge
    rem already in build\carts is never touched.
    if exist ..\sound-player\carts (
        if not exist build\carts mkdir build\carts
        for /D %%C in (..\sound-player\carts\*) do (
            if not exist build\carts\%%~nxC (
                xcopy /E /I /Q /Y "%%C" build\carts\%%~nxC >NUL
                echo Seeded build\carts\%%~nxC
            )
        )
    )
    if not exist build\GameNight.bat copy /Y GameNight.bat build\GameNight.bat >NUL
    if not exist build\Christmas.bat copy /Y Christmas.bat build\Christmas.bat >NUL
)

popd
exit /b %RC%
