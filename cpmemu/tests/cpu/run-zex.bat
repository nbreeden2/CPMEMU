@echo off
setlocal
rem ---------------------------------------------------------------------------
rem run-zex.bat - Z80 CPU regression test: ZEXDOC / ZEXALL under CPMEMUTK.
rem
rem   run-zex.bat          ZEXDOC + ZEXALL (default, a few minutes)
rem   run-zex.bat doc      ZEXDOC only (about a minute)
rem
rem Needs build-tk\cpmemutk.exe (run build-tk.bat first). Copies it next to
rem this folder's CPMEMU.CNF, runs the script, writes zex.log + zex.xml
rem (JUnit). Exit 0 = every group OK; non-zero = a CRC error or a timeout.
rem LOCAL USE ONLY (cpmemutk links the local-use-only fifc disk core).
rem ---------------------------------------------------------------------------

set "HERE=%~dp0"
set "TK=%HERE%..\..\build-tk\cpmemutk.exe"
set "SCRIPT=zexall.tks"
if /i "%~1"=="doc" set "SCRIPT=zexdoc.tks"

if not exist "%TK%" (
    echo [zex] ERROR: %TK% not found - run build-tk.bat first
    exit /b 2
)
copy /Y "%TK%" "%HERE%cpmemutk.exe" >NUL || exit /b 2

echo [zex] running %SCRIPT% ...
"%HERE%cpmemutk.exe" --script "%HERE%%SCRIPT%" --log "%HERE%zex.log" --report "%HERE%zex.xml"
set "RC=%ERRORLEVEL%"
if "%RC%"=="0" (
    echo [zex] PASS
) else (
    echo [zex] FAIL ^(exit %RC%^) - see zex.log
)
exit /b %RC%
