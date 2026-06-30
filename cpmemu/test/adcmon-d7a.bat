@echo off
rem ---------------------------------------------------------------------------
rem adcmon-d7a.bat - CMD launcher for the D+7A-scaled ADC stream decoder.
rem
rem Connects to the converter's COM port, reads the A5 5A binary stream, and
rem shows each channel as the emulated Cromemco D+7A would report it on an IN:
rem a signed 8-bit two's-complement value, 20 mV per step, -2.56 .. +2.54 V,
rem with the 0-3.3V ADC midpoint (~1.65V) mapped to 0V (centered).
rem
rem Usage:
rem   adcmon-d7a.bat COMx [baud]
rem
rem Examples:
rem   adcmon-d7a.bat COM8
rem   adcmon-d7a.bat COM8 115200
rem ---------------------------------------------------------------------------
setlocal

set "PORT=%~1"
if "%PORT%"=="" (
  echo Usage: adcmon-d7a.bat COMx [baud]
  echo   e.g. adcmon-d7a.bat COM8
  exit /b 1
)

set "BAUD=%~2"
if "%BAUD%"=="" set "BAUD=115200"

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0adcmon-d7a.ps1" -Port %PORT% -Baud %BAUD%
set "RC=%ERRORLEVEL%"

endlocal & exit /b %RC%
