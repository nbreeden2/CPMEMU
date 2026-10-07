@echo off
setlocal
REM ---------------------------------------------------------------
REM BUILD-SHIM.BAT - build a self-contained SDI mirror-shim .COM.
REM   build-shim.bat SDI4TTT 4DTICTAC
REM     arg1 = shim program name (SDIxxxxx, 8.3), arg2 = its folder.
REM Assembles + links arg1 ALONE (the shim embeds everything it needs;
REM it does NOT link SDILIB).  Requires tk\cpmemutk.exe + Python.
REM ---------------------------------------------------------------
set "HERE=%~dp0"
set "PROG=%~1"
set "FOLDER=%~2"
if "%PROG%"=="" set "PROG=SDI4TTT"
if "%FOLDER%"=="" set "FOLDER=4DTICTAC"
set "WORK=%HERE%tk\src.unpacked\0"
pushd "%HERE%"

echo === Build %PROG% (SDI shim) ===
python CPMFMT.PY "%FOLDER%\%PROG%.MAC"
if errorlevel 1 goto fail
copy /Y "%HERE%%FOLDER%\%PROG%.MAC" "%WORK%\" >NUL || goto fail

> "%HERE%tk\build.tks" echo .PRINT === %PROG% (shim) ===
>> "%HERE%tk\build.tks" echo B:
>> "%HERE%tk\build.tks" echo .EXIST B:%PROG%.MAC : %PROG%.MAC not staged
>> "%HERE%tk\build.tks" echo ERA %PROG%.REL
>> "%HERE%tk\build.tks" echo ERA %PROG%.COM
>> "%HERE%tk\build.tks" echo M80 =%PROG%
>> "%HERE%tk\build.tks" echo .CHECKNOT "*"
>> "%HERE%tk\build.tks" echo .CHECK    "No Fatal error"
>> "%HERE%tk\build.tks" echo L80 %PROG%,%PROG%/N/E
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
