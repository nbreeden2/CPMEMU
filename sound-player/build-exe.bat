@echo off
setlocal enableextensions

rem ----------------------------------------------------------------------
rem Build a standalone sound-player.exe (PyInstaller onefile).
rem
rem Produces dist\sound-player.exe with NO Python and NO venv. MIDI plays on
rem the host synth via winmm (no software synth, no SoundFont); only
rem sidplayfp.exe (for .sid cart playback) is bundled inside. See
rem sound_player.spec.
rem
rem Prereq: run install.bat first so the .venv exists and .sidplayfp\ is
rem populated (the spec fails clearly if the asset is missing).
rem ----------------------------------------------------------------------

cd /d "%~dp0"

if not exist ".venv\Scripts\python.exe" (
    echo ERROR: .venv not found. Run install.bat first.
    exit /b 1
)

echo [....] Ensuring PyInstaller is installed ...
.venv\Scripts\python -m pip install --quiet pyinstaller
if errorlevel 1 (
    echo ERROR: could not install PyInstaller.
    exit /b 1
)

echo [....] Building sound-player.exe ...
.venv\Scripts\python -m PyInstaller --noconfirm --clean sound_player.spec
if errorlevel 1 (
    echo ERROR: PyInstaller build failed.
    exit /b 1
)

echo.
echo [ OK ] Built: %CD%\dist\sound-player.exe
echo        Smoke test:  dist\sound-player.exe --cart carts\tetris
exit /b 0
