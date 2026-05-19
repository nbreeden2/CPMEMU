@echo off
setlocal enableextensions enabledelayedexpansion

rem ----------------------------------------------------------------------
rem sound-player one-shot installer.
rem
rem Sets up the Python venv, installs pip requirements, and reports on
rem the native bits the user has to drop into place by hand
rem (libfluidsynth-3.dll, a .sf2 SoundFont, sidplayfp.exe).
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
    echo        Common cause: a stale 'fluidsynth' package squatting the
    echo        import name. requirements.txt pins pyfluidsynth, which
    echo        is the one we actually want.
    exit /b 1
)
echo [ OK ] Python packages installed.

rem ---- 4. libfluidsynth-3.dll -----------------------------------------
if exist ".fluidsynth\bin\libfluidsynth-3.dll" (
    echo [ OK ] libfluidsynth-3.dll present at .fluidsynth\bin\
) else (
    echo [WARN] libfluidsynth-3.dll missing - MIDI playback will not work.
    echo        Download the Windows release from:
    echo            https://github.com/FluidSynth/fluidsynth/releases
    echo        Extract so this layout exists:
    echo            %CD%\.fluidsynth\bin\libfluidsynth-3.dll
    echo            %CD%\.fluidsynth\bin\SDL3.dll       ^(and friends^)
)

rem ---- 5. SoundFont ----------------------------------------------------
set FOUNDFONT=
if exist ".fluidsynth\" (
    for /f "delims=" %%f in ('dir /b /s ".fluidsynth\*.sf2" 2^>nul') do (
        if not defined FOUNDFONT set FOUNDFONT=%%f
    )
)
if defined FOUNDFONT (
    echo [ OK ] SoundFont found: !FOUNDFONT!
) else (
    echo [WARN] No .sf2 SoundFont found under .fluidsynth\
    echo        MIDI playback needs one. Recommended:
    echo            GeneralUser GS:  https://schristiancollins.com/generaluser.php
    echo            TimGM6mb ^(GPL^):  bundled with MuseScore distributions
    echo        Drop the .sf2 anywhere under .fluidsynth\ and pass it
    echo        with --soundfont at runtime.
)

rem ---- 6. sidplayfp.exe ------------------------------------------------
if exist ".sidplayfp\sidplayfp.exe" (
    echo [ OK ] sidplayfp.exe present at .sidplayfp\
) else (
    echo [WARN] sidplayfp.exe missing - SID playback will not work.
    echo        Download the mingw64 build from:
    echo            https://github.com/libsidplayfp/sidplayfp/releases
    echo        Extract so this exists:
    echo            %CD%\.sidplayfp\sidplayfp.exe
)

echo.
echo === Done ===
echo.
if defined FOUNDFONT (
    echo Launch with:
    echo     .venv\Scripts\python sound_player.py --cart carts\tetris --soundfont "!FOUNDFONT!"
) else (
    echo Launch ^(once you have a SoundFont^):
    echo     .venv\Scripts\python sound_player.py --cart carts\tetris --soundfont .fluidsynth\yourfont.sf2
)
exit /b 0
