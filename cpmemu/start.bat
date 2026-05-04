@echo off
rem Launch fdcServer in the background, then cpmemu in the foreground.
rem fdcServer persists across emulator restarts. Kill it manually (task manager
rem or taskkill /F /IM fdcServer.exe) when you're done.

pushd "%~dp0"

rem Show a splash window while the rest of the toolchain starts up.
rem Backgrounded so fdcServer + cpmemu don't wait on it; the splash
rem closes itself after a few seconds (or on click / keypress).
if exist "..\splash\build\splash.exe" if exist emu.bmp (
    start "" /B "..\splash\build\splash.exe" emu.bmp 3
)

rem Start fdcServer if it isn't already running. Web UI: http://localhost:8000
tasklist /FI "IMAGENAME eq fdcServer.exe" 2>NUL | find /I "fdcServer.exe" >NUL
if errorlevel 1 (
    echo Starting fdcServer in background...
    start "fdcServer" /B fdcServer --socket
    rem small delay so the socket listener is up before we try to connect
    ping -n 2 127.0.0.1 >NUL
)

echo Starting cpmemu...
build\cpmemu.exe %*

popd
