@echo off
rem Launch cpmemu. With the default FIF=internal backend the disks are served
rem in-process, so no disk server is started. Only when the config selects
rem FIF=fdcserver do we launch fdcServer in the background first; it then
rem persists across emulator restarts (kill it with taskkill /F /IM
rem fdcServer.exe when you're done).

pushd "%~dp0"

rem Show a splash window while the rest of the toolchain starts up.
rem Backgrounded so fdcServer + cpmemu don't wait on it; the splash
rem closes itself after a few seconds (or on click / keypress).
if exist "..\splash\build\splash.exe" if exist emu.bmp (
    start "" /B "..\splash\build\splash.exe" emu.bmp 3
)

rem Read the active FIF= backend from build\CPMEMU.CNF. Comment lines start
rem with # and are skipped by findstr's "^FIF" anchor; the token1==FIF test
rem then ignores FIF_DISKMAP / FIF_HOST / FIF_PORT (whose first token differs).
set "FIFMODE=internal"
if exist build\CPMEMU.CNF (
    for /f "tokens=1,2 delims== " %%A in ('findstr /R /I "^FIF" build\CPMEMU.CNF') do (
        if /I "%%A"=="FIF" set "FIFMODE=%%B"
    )
)
set "NEEDFDC="
if /I "%FIFMODE%"=="fdcserver" set "NEEDFDC=1"
if /I "%FIFMODE%"=="tcp"       set "NEEDFDC=1"
if /I "%FIFMODE%"=="external"  set "NEEDFDC=1"

if defined NEEDFDC (
    rem Start fdcServer if it isn't already running, serving from build\disks
    rem where diskmap.json lives. Web UI: http://localhost:8000
    tasklist /FI "IMAGENAME eq fdcServer.exe" 2>NUL | find /I "fdcServer.exe" >NUL
    if errorlevel 1 (
        echo Starting fdcServer in background ^(FIF=%FIFMODE%^)...
        start "fdcServer" /D "%~dp0build\disks" /B fdcServer --socket
        rem small delay so the socket listener is up before we try to connect
        ping -n 2 127.0.0.1 >NUL
    )
) else (
    echo FIF backend: %FIFMODE% ^(in-process^) - no disk server needed.
)

echo Starting cpmemu...
build\cpmemu.exe %*

popd
