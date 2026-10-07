@echo off
setlocal
REM ---------------------------------------------------------------
REM BUILD-SDI.BAT - build an SDI port (SDIxxxxx.COM) via CPMEMUTK.
REM   build-sdi.bat SDIDOODL DOODLE
REM     arg1 = SDI program name (SDIxxxxx, 8.3), arg2 = its folder.
REM Assembles arg1.MAC + the shared SDILIB.MAC and links them.
REM Requires tk\cpmemutk.exe (local-use-only) + Python (CPMFMT.PY).
REM ---------------------------------------------------------------
set "HERE=%~dp0"
set "PROG=%~1"
set "FOLDER=%~2"
if "%PROG%"=="" set "PROG=SDIDOODL"
if "%FOLDER%"=="" set "FOLDER=DOODLE"
set "WORK=%HERE%tk\src.unpacked\0"
pushd "%HERE%"

echo === Build %PROG% (SDI port) ===
echo [build] formatting + staging source
python CPMFMT.PY SDILIB.MAC "%FOLDER%\%PROG%.MAC"
if errorlevel 1 goto fail
copy /Y "%HERE%SDILIB.MAC" "%WORK%\" >NUL || goto fail
copy /Y "%HERE%%FOLDER%\%PROG%.MAC" "%WORK%\" >NUL || goto fail

echo [build] generating build script
> "%HERE%tk\build.tks" echo .PRINT === %PROG% + SDILIB ===
>> "%HERE%tk\build.tks" echo B:
>> "%HERE%tk\build.tks" echo .EXIST B:%PROG%.MAC : %PROG%.MAC not staged
>> "%HERE%tk\build.tks" echo .EXIST B:SDILIB.MAC : SDILIB.MAC not staged
>> "%HERE%tk\build.tks" echo ERA %PROG%.REL
>> "%HERE%tk\build.tks" echo ERA SDILIB.REL
>> "%HERE%tk\build.tks" echo ERA %PROG%.COM
>> "%HERE%tk\build.tks" echo M80 =%PROG%
>> "%HERE%tk\build.tks" echo .CHECKNOT "*"
>> "%HERE%tk\build.tks" echo .CHECK    "No Fatal error"
>> "%HERE%tk\build.tks" echo M80 =SDILIB
>> "%HERE%tk\build.tks" echo .CHECKNOT "*"
>> "%HERE%tk\build.tks" echo .CHECK    "No Fatal error"
>> "%HERE%tk\build.tks" echo L80 %PROG%,SDILIB,%PROG%/N/E
>> "%HERE%tk\build.tks" echo .CHECKNOT "*"
>> "%HERE%tk\build.tks" echo .CHECKNOT "?"
>> "%HERE%tk\build.tks" echo .EXIST    B:%PROG%.COM : L80 produced no %PROG%.COM
>> "%HERE%tk\build.tks" echo .PRINT === BUILD OK ===
>> "%HERE%tk\build.tks" echo .EXIT 0

REM always run the current build: copy it fresh from cpmemu\build-tk
if not exist "%HERE%..\..\cpmemu\build-tk\cpmemutk.exe" (
    echo cpmemutk.exe not found - build it with cpmemu\build-tk.bat, then re-run.
    popd & exit /b 2
)
copy /Y "%HERE%..\..\cpmemu\build-tk\cpmemutk.exe" "%HERE%tk\" >NUL
echo [build] running cpmemutk
"%HERE%tk\cpmemutk.exe" --script "%HERE%tk\build.tks" --log "%HERE%tk\build.log"
if not "%ERRORLEVEL%"=="0" (
    echo === BUILD FAILED - see tk\build.log ===
    popd & exit /b 1
)
copy /Y "%WORK%\%PROG%.COM" "%HERE%%FOLDER%\%PROG%.COM" >NUL || goto fail
echo === Build successful: %FOLDER%\%PROG%.COM ===
popd & exit /b 0

:fail
echo === BUILD FAILED ===
popd & exit /b 1
