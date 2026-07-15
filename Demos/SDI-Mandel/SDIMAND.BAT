@echo off
setlocal
REM ===============================================================
REM SDIMAND.BAT - run the SDI Mandelbrot demo (interactive).
REM
REM Opens the SDI display window, then an INTERACTIVE cpmemu console
REM (the zoom is keyboard-driven, so it needs a live console - the
REM headless build tool cpmemutk can't feed keystrokes).
REM
REM At the ">" prompt:   BO      (boot CP/M)
REM                      B:      (switch to the work drive)
REM                      SDIMAND        banded colour
REM                      SDIMAND /S     smooth colour
REM In the picture:  Z = zoom;  A/W/S/D move;  +/- size;
REM                  ENTER/SPACE = go;  ESC = exit.
REM ===============================================================
set "HERE=%~dp0"
set "SDIDISP=%HERE%..\..\sdi-display\build\sdi-display.exe"

if not exist "%HERE%tk\src.unpacked\0\SDIMAND.COM" (
    echo SDIMAND.COM is not built yet - run build.bat first.
    exit /b 1
)
REM interactive emulator: bring in the current repo build if absent
if not exist "%HERE%tk\cpmemu.exe" copy /Y "%HERE%..\..\cpmemu\build\cpmemu.exe" "%HERE%tk\" >NUL
if not exist "%HERE%tk\cpmemu.exe" (
    echo cpmemu.exe not found - build it with cpmemu\build.bat, then re-run.
    exit /b 1
)
if not exist "%SDIDISP%" (
    echo sdi-display.exe not found - build it with sdi-display\build.bat.
    exit /b 1
)

echo Starting SDI display window...
start "SDI Mandelbrot" "%SDIDISP%" --keep

echo.
echo   At the ">" prompt:  BO   then   B:   then   SDIMAND   (or SDIMAND /S)
echo   In the picture:     Z=zoom   A/W/S/D=move   +/-=size   ENTER=go   ESC=exit
echo.
cd /d "%HERE%tk"
cpmemu.exe
