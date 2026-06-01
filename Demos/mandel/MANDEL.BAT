REM Mandelbrot on a Tektronix 4010, computed on the Am9511 APU.
REM   fdcserver (disk I/O) + tek-display --TEK1024 + cpmemu --profile mandel
REM At the CP/M console:   B:   then   MANDEL
cls
pushd "%~dp0"
start /d "%~dp0disks" /min fdcserver
timeout /t 2 /nobreak >nul
start tek-display.exe --connect --TEK1024
start cpmemu --profile mandel
popd
cls
ECHO Mandel scenario launched.  At the CP/M console:   B:   then   MANDEL
