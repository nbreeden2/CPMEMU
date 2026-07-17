@echo off
setlocal
REM ---------------------------------------------------------------
REM BUILD.BAT - Headless build of SDIKSC.COM via CPMEMUTK.
REM Formats SDIKSC.MAC for CP/M, stages it onto tk\src.unpacked\0
REM (drive B:), assembles+links inside emulated CP/M, then extracts
REM the .COM back to the project root.
REM Requires: tk\cpmemutk.exe (local-use-only) + Python (CPMFMT.PY).
REM ---------------------------------------------------------------
set "HERE=%~dp0"
set "WORK=%HERE%tk\src.unpacked\0"
pushd "%HERE%"

echo === SDI-KSCOPE Build ===

echo [build] formatting source (CRLF + Ctrl-Z)
python CPMFMT.PY SDIKSC.MAC
if errorlevel 1 goto fail

echo [build] staging source onto B:
copy /Y "%HERE%SDIKSC.MAC" "%WORK%\" >NUL || goto stage_fail

echo [build] running cpmemutk
"%HERE%tk\cpmemutk.exe" --script "%HERE%tk\build.tks" --log "%HERE%tk\build.log" --report "%HERE%tk\build.xml"
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" (
    echo === BUILD FAILED exit %RC% - see tk\build.log ===
    popd
    exit /b %RC%
)

echo [build] extracting SDIKSC.COM
copy /Y "%WORK%\SDIKSC.COM" "%HERE%SDIKSC.COM" >NUL || goto out_fail

echo === Build successful: SDIKSC.COM ===
popd
exit /b 0

:fail
echo === BUILD FAILED: CPMFMT step ===
popd
exit /b 1

:stage_fail
echo === BUILD FAILED: could not stage SDIKSC.MAC onto B: ===
popd
exit /b 1

:out_fail
echo === BUILD FAILED: could not copy SDIKSC.COM out of work disk ===
popd
exit /b 1
