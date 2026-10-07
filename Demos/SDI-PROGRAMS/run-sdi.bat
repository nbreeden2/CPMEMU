@echo off
setlocal
REM ---------------------------------------------------------------
REM RUN-SDI.BAT - view an SDI port interactively in cpmemu + sdi-display.
REM   run-sdi.bat SDILIFE LIFE
REM     arg1 = SDI program name (SDIxxxxx), arg2 = its folder.
REM Stages FOLDER\arg1.COM onto drive B: and launches tk\cpmemu.exe
REM (SDI on, 48KTP=1).  Start sdi-display FIRST (separate window):
REM     ..\..\sdi-display\build\sdi-display.exe
REM At the Memon/80 ">" prompt type  BO  to boot CP/M, then:  B:  then  arg1
REM ---------------------------------------------------------------
set "HERE=%~dp0"
set "PROG=%~1"
set "FOLDER=%~2"
if "%PROG%"=="" set "PROG=SDILIFE"
if "%FOLDER%"=="" set "FOLDER=LIFE"
set "WORK=%HERE%tk\src.unpacked\0"

if not exist "%HERE%%FOLDER%\%PROG%.COM" (
    echo === %FOLDER%\%PROG%.COM not found - run build-sdi.bat %PROG% %FOLDER% first ===
    exit /b 1
)
copy /Y "%HERE%%FOLDER%\%PROG%.COM" "%WORK%\" >NUL || (echo staging failed & exit /b 1)

tasklist /FI "IMAGENAME eq sdi-display.exe" 2>NUL | find /I "sdi-display.exe" >NUL
if errorlevel 1 (
    echo.
    echo *** sdi-display is not running - start it in another window: ***
    echo     ..\..\sdi-display\build\sdi-display.exe
    echo.
)

REM always run the current build: copy it fresh from cpmemu\build
if not exist "%HERE%..\..\cpmemu\build\cpmemu.exe" (
    echo cpmemu.exe not found - build it with cpmemu\build.bat, then re-run.
    exit /b 2
)
copy /Y "%HERE%..\..\cpmemu\build\cpmemu.exe" "%HERE%tk\" >NUL

echo === Launching cpmemu (SDI + 48KTP).  BO to boot, then  B:  then  %PROG% ===
pushd "%HERE%tk"
cpmemu.exe
popd
endlocal
