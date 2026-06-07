REM Mandelbrot on a Tektronix 4010, computed on the Am9511 APU.
REM   fdcserver (disk I/O) + tek-display --TEK1024 + cpmemu --profile mandel
REM At the CP/M console:   B:   then   MANDEL
REM
REM   Default = VT132 AUX port (rides the console):  MANDEL
REM     tek-display --connect 13771   (this BAT). Full click-to-zoom: the
REM     CON_AUX relay returns the Tek's GIN report to console input.
REM   Dedicated chB wire instead:                    MANDEL /SIO
REM     needs tek-display --connect   (port 13770) instead of 13771.
cls
pushd "%~dp0"
start /d "%~dp0disks" /min fdcserver
timeout /t 2 /nobreak >nul
start tek-display.exe --connect 13771 --TEK1024
start cpmemu --profile mandel
popd
cls
ECHO Mandel scenario launched.  At the CP/M console:   B:   then   MANDEL
