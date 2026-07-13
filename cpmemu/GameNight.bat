REM
REM Setup for Game Night, sound + dazzler + sdi (with 48KTP) + tek4010
REM The GameNight profile enables the SDI 48KTP dual-port RAM (SDI_48KTP=2)
REM so the SDI's 48K colour modes run under CP/M.
REM Folder with disk image and .unpacked images
cls
start splash splash.bmp 5
cd disks
start /min fdcserver
cd ..
REM pause
start /min .venv\Scripts\python sound_player.py --cart carts\tetris --soundfont .fluidsynth\TimGM6mb.sf2
REM pause
start tek-display.exe --connect
REM pause
start dazzler-display.exe
REM pause
start sdi-display.exe
REM PAUSE
start cpmemu --profile GameNight
REM
REM
REM Behavior now for dazzler-display.exe and tek-display.exe:
REM 
REM start <pgm>.exe from a .bat — no console window pops up. Diagnostic prints go to the .bat's parent terminal.
REM 
REM Direct <pgm>.exe from cmd — same: output appears in cmd (caveat: cmd doesn't wait, so the prompt comes back immediately).
REM 
REM Double-click from Explorer — no console, output silently dropped.
REM
REM start /B <pgm>.exe — inherits parent console, AttachConsole no-ops, output works as before.
REM
REM
cls
