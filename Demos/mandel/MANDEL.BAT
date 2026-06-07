REM Mandelbrot on a Tektronix 4010, computed on the Am9511 APU.
REM   fdcserver (disk I/O) + tek-display --TEK1024 + cpmemu --profile mandel
REM At the CP/M console:   B:   then   MANDEL
REM
REM   Default = VT132 AUX port (rides the console):  MANDEL
REM     tek-display --connect 13771   (this BAT). Render-only for now; the
REM     GIN/zoom return path is the next step.
REM   Dedicated chB wire + click-to-zoom:            MANDEL /SIO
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
