@echo off
setlocal
REM ---------------------------------------------------------------
REM BUILD.BAT - Headless build of CDOSX.COM and PIXLOAD.COM via CPMEMUTK.
REM Formats CDOSX.MAC for CP/M, makes CDOSXR.MAC (the same source with
REM RBASE = 100H), stages both onto tk\src.unpacked\0 (drive B:),
REM assembles + links both inside emulated CP/M, then mkrel.py makes
REM CDOSX.COM (the RBASE = 0 build + a relocation bitmap). PIXLOAD.MAC
REM is assembled + linked the same way and copied back here.
REM Requires: tk\cpmemutk.exe (local-use-only) + Python.
REM ---------------------------------------------------------------
set "HERE=%~dp0"
set "WORK=%HERE%tk\src.unpacked\0"
pushd "%HERE%"

echo === SDI-CDOS Build (CDOSX, PIXLOAD) ===

echo [build] formatting source (CRLF + Ctrl-Z)
python CPMFMT.PY CDOSX.MAC PIXLOAD.MAC
if errorlevel 1 goto fail

echo [build] staging CDOSX.MAC, CDOSXR.MAC and PIXLOAD.MAC onto B:
copy /Y "%HERE%PIXLOAD.MAC" "%WORK%\" >NUL || goto stage_fail
copy /Y "%HERE%CDOSX.MAC" "%WORK%\" >NUL || goto stage_fail
python -c "import sys;d=open(sys.argv[1],'rb').read();n=d.replace(b'RBASE   EQU     0 ',b'RBASE   EQU     100H');sys.exit('RBASE line not found') if n==d else open(sys.argv[2],'wb').write(n)" "%HERE%CDOSX.MAC" "%WORK%\CDOSXR.MAC"
if errorlevel 1 goto stage_fail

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

echo [build] relocation bitmap
python mkrel.py "%WORK%\CDOSX0.COM" "%WORK%\CDOSX1.COM" "%HERE%CDOSX.COM"
if errorlevel 1 goto fail

echo [build] extracting PIXLOAD.COM
copy /Y "%WORK%\PIXLOAD.COM" "%HERE%PIXLOAD.COM" >NUL || goto fail

REM PIXLOAD's decode tables start at 1000h: the program (loaded at 0100h)
REM must end below them, so at most 0F00h = 3840 bytes.
for %%A in ("%HERE%PIXLOAD.COM") do if %%~zA GTR 3840 (
    echo === BUILD FAILED: PIXLOAD.COM is %%~zA bytes, over 3840 - it would overlap its tables at 1000h ===
    popd
    exit /b 1
)

echo === Build successful: CDOSX.COM, PIXLOAD.COM ===
popd
exit /b 0

:fail
echo === BUILD FAILED ===
popd
exit /b 1

:stage_fail
echo === BUILD FAILED: could not stage the sources onto B: ===
popd
exit /b 1
