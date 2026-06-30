@echo off
rem ---------------------------------------------------------------------------
rem adcmon.bat - CMD launcher for the live ADC stream decoder.
rem
rem Connects to the converter's COM port, reads the A5 5A binary stream,
rem converts it to text, and prints all 10 channels live in the terminal.
rem
rem Usage:
rem   adcmon.bat COMx [baud]
rem
rem Examples:
rem   adcmon.bat COM8
rem   adcmon.bat COM8 115200
rem ---------------------------------------------------------------------------
setlocal

set "PORT=%~1"
if "%PORT%"=="" (
  echo Usage: adcmon.bat COMx [baud]
  echo   e.g. adcmon.bat COM8
  exit /b 1
)

set "BAUD=%~2"
if "%BAUD%"=="" set "BAUD=115200"

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0adcmon.ps1" -Port %PORT% -Baud %BAUD%
set "RC=%ERRORLEVEL%"

endlocal & exit /b %RC%
