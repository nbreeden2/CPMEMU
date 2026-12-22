@echo off
rem Christmas: the Christmas cards on the SDI, with Christmas music on the
rem sound card. cpmemu starts the companion windows itself (the profile's
rem _AUTOSTART keys).
"%~dp0cpmemu.exe" --profile Christmas %*
