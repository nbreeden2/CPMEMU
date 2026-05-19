REM
REM Minimal setup with no network listeners - just CP/M
REM Folder with disk image and .unpacked images
cd disks
start fdcserver
cd ..
pause
PAUSE
start cpmemu --profile quiet

