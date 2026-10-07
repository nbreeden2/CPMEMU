@echo off
setlocal
REM ---------------------------------------------------------------
REM BUILD.BAT - Headless build of SDIMAND.COM via CPMEMUTK.
REM Formats SDIMAND.MAC for CP/M, stages it onto tk\src.unpacked\0
REM (drive B:), assembles+links inside emulated CP/M, then extracts
REM the .COM back to the project root.
REM Requires: tk\cpmemutk.exe (local-use-only) + Python (CPMFMT.PY).
REM ---------------------------------------------------------------
set "HERE=%~dp0"
set "WORK=%HERE%tk\src.unpacked\0"
pushd "%HERE%"

echo === SDI-MANDEL Build ===

echo [build] formatting source + doc (CRLF + Ctrl-Z)
python CPMFMT.PY SDIMAND.MAC SDIMAND.DOC
if errorlevel 1 goto fail

echo [build] staging source + doc onto B:
copy /Y "%HERE%SDIMAND.MAC" "%WORK%\" >NUL || goto stage_fail
copy /Y "%HERE%SDIMAND.DOC" "%WORK%\" >NUL || goto stage_fail

REM always run the current build: copy it fresh from cpmemu\build-tk
if not exist "%HERE%..\..\cpmemu\build-tk\cpmemutk.exe" (
    echo cpmemutk.exe not found - build it with cpmemu\build-tk.bat, then re-run.
    popd & exit /b 2
)
copy /Y "%HERE%..\..\cpmemu\build-tk\cpmemutk.exe" "%HERE%tk\" >NUL
echo [build] running cpmemutk
"%HERE%tk\cpmemutk.exe" --script "%HERE%tk\build.tks" --log "%HERE%tk\build.log" --report "%HERE%tk\build.xml"
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" (
    echo === BUILD FAILED exit %RC% - see tk\build.log ===
    popd
    exit /b %RC%
)

echo [build] extracting SDIMAND.COM
copy /Y "%WORK%\SDIMAND.COM" "%HERE%SDIMAND.COM" >NUL || goto out_fail

echo === Build successful: SDIMAND.COM ===
popd
exit /b 0

:fail
echo === BUILD FAILED: CPMFMT step ===
popd
exit /b 1

:stage_fail
echo === BUILD FAILED: could not stage SDIMAND.MAC onto B: ===
popd
exit /b 1

:out_fail
echo === BUILD FAILED: could not copy SDIMAND.COM out of work disk ===
popd
exit /b 1
