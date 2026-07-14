@echo off
setlocal
REM ===============================================================
REM SDIMAND.BAT - run the SDI Mandelbrot demo (self-contained).
REM
REM Opens the SDI display window (kept open after the render via
REM --keep), then the local headless emulator (tk\cpmemutk.exe) boots
REM CP/M, runs SDIMAND.COM and streams the 378x241 16-colour picture
REM to the window as it paints.
REM
REM   SDIMAND        banded colour (repeating 15-colour contours)
REM   SDIMAND /S     smooth colour (single ramp)
REM
REM Build SDIMAND.COM first with build.bat.  Press Esc in the window
REM (or close it) when done.
REM ===============================================================
set "HERE=%~dp0"
set "SDIDISP=%HERE%..\..\sdi-display\build\sdi-display.exe"

if not exist "%HERE%tk\src.unpacked\0\SDIMAND.COM" (
    echo SDIMAND.COM is not built yet - run build.bat first.
    exit /b 1
)
if not exist "%SDIDISP%" (
    echo sdi-display.exe not found at %SDIDISP%
    echo Build it with sdi-display\build.bat in the CPMEMU repo.
    exit /b 1
)

echo Starting SDI display window...
start "SDI Mandelbrot" "%SDIDISP%" --keep

echo Rendering (this takes a little while - watch it paint in)...
if /I "%~1"=="/S" (
    "%HERE%tk\cpmemutk.exe" --script "%HERE%tk\runs.tks"
) else (
    "%HERE%tk\cpmemutk.exe" --script "%HERE%tk\run.tks"
)

echo.
echo Done - the Mandelbrot is in the SDI window (Esc or close to exit).
