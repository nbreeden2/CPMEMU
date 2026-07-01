@echo off
setlocal enableextensions

rem ----------------------------------------------------------------------
rem Build a standalone sound-player.exe (PyInstaller onefile).
rem
rem Produces dist\sound-player.exe with NO Python, NO venv, and NO
rem per-user native setup - FluidSynth, a default SoundFont, and
rem sidplayfp.exe are all bundled inside. See sound_player.spec.
rem
rem Prereq: run install.bat first so the .venv exists and .fluidsynth\ +
rem .sidplayfp\ are populated (the spec fails clearly if an asset is
rem missing).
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
echo        Smoke test:  dist\sound-player.exe --list-drivers
exit /b 0
