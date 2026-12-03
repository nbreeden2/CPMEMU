@echo off
rem Game Night: Dazzler, SDI, sound, Tek 4010 and D+7A. cpmemu starts the
rem companion windows itself (the profile's _AUTOSTART keys).
"%~dp0cpmemu.exe" --profile GameNight %*
