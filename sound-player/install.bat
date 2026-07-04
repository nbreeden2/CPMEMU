@echo off
setlocal enableextensions enabledelayedexpansion

rem ----------------------------------------------------------------------
rem sound-player one-shot installer.
rem
rem Sets up the Python venv, installs pip requirements (mido), and checks
rem for the one optional native bit the user drops in by hand: sidplayfp.exe
rem for SID cart playback. MIDI plays on the host synth via winmm - no
rem SoundFont or FluidSynth needed.
rem
rem Idempotent - re-run any time. Pure status checks for steps that
rem are already complete.
rem
rem Run from anywhere: paths resolve relative to this script's folder.
rem ----------------------------------------------------------------------

cd /d "%~dp0"

echo === sound-player installer ===
echo.

rem ---- 1. Python check -------------------------------------------------
where python >nul 2>&1
if errorlevel 1 (
    echo ERROR: Python is not installed, or python.exe is not on PATH.
    echo.
    echo Install Python 3.10 or newer from:
    echo     https://www.python.org/downloads/
    echo.
    echo Be sure to tick "Add python.exe to PATH" in the installer.
    exit /b 1
)
for /f "tokens=2" %%v in ('python --version 2^>^&1') do set PYVER=%%v
echo [ OK ] Python !PYVER! found on PATH.

rem ---- 2. venv ---------------------------------------------------------
rem A venv pins the absolute path of the base interpreter that created it.
rem If that interpreter is gone (e.g. Python 3.13 -> 3.14 upgrade), the venv
rem looks valid on disk but its python.exe redirector fails. Probe it.
if exist ".venv\Scripts\python.exe" (
    .venv\Scripts\python.exe --version >nul 2>&1
    if !errorlevel! neq 0 (
        echo [....] Existing .venv\ is broken ^(base interpreter missing^); recreating ...
        rmdir /s /q ".venv"
    ) else (
        echo [ OK ] venv already exists at .venv\
        goto :venv_ready
    )
)
echo [....] Creating venv at .venv\ ...
python -m venv .venv
if errorlevel 1 (
    echo ERROR: venv creation failed.
    exit /b 1
)
echo [ OK ] venv created.
:venv_ready

rem ---- 3. pip install requirements ------------------------------------
echo [....] Installing Python packages from requirements.txt ...
.venv\Scripts\python -m pip install --upgrade pip >nul
.venv\Scripts\python -m pip install -r requirements.txt
if errorlevel 1 (
    echo ERROR: pip install failed.
    exit /b 1
)
echo [ OK ] Python packages installed.

rem ---- 4. sidplayfp.exe (SID cart playback; optional) -----------------
rem MIDI needs nothing here - it plays on the host synth via winmm.
if exist ".sidplayfp\sidplayfp.exe" (
    echo [ OK ] sidplayfp.exe present at .sidplayfp\
) else (
    echo [WARN] sidplayfp.exe missing - .sid cart slots will be silent
    echo        ^(MIDI and WAV are unaffected^). Download the mingw64 build:
    echo            https://github.com/libsidplayfp/sidplayfp/releases
    echo        Extract so this exists:
    echo            %CD%\.sidplayfp\sidplayfp.exe
)

echo.
echo === Done ===
echo.
echo MIDI cart slots play on the host's default MIDI synth via winmm -
echo no SoundFont or FluidSynth needed. Launch with:
echo     .venv\Scripts\python sound_player.py --cart carts\tetris
exit /b 0
