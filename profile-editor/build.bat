@echo off
setlocal enableextensions

rem ----------------------------------------------------------------------
rem Build profile-editor.exe (PROFILE_EDITOR.md section 10).
rem
rem   1. tools\embed.exe turns ui\* into build\ui_files.c, so the exe
rem      carries its own UI (no loose files to ship).
rem   2. profile-editor.exe: plain Win32 + Winsock, no other libraries.
rem
rem Then the line-model self-test: load and re-save every profile in
rem ..\cpmemu\profiles and require byte-identical output.
rem ----------------------------------------------------------------------

if defined VSCMD_ARG_TGT_ARCH goto :have_msvc

set "vsroot="
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" set "vswhere=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%vswhere%" call :run_vswhere

if not defined vsroot (
    for %%V in (18 17 16 15) do (
        for %%E in (Community Professional Enterprise BuildTools Preview) do (
            call :try_vsroot "%ProgramFiles%\Microsoft Visual Studio\%%V\%%E"
            call :try_vsroot "%ProgramFiles(x86)%\Microsoft Visual Studio\%%V\%%E"
        )
    )
)

if not defined vsroot (
    echo ERROR: no Visual Studio with C++ tools found.
    exit /b 1
)

call "%vsroot%\VC\Auxiliary\Build\vcvarsall.bat" x64 >NUL
if errorlevel 1 exit /b 1

goto :have_msvc

:run_vswhere
for /f "usebackq tokens=*" %%i in (`"%vswhere%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do set "vsroot=%%i"
exit /b 0

:try_vsroot
if defined vsroot exit /b 0
if exist "%~1\VC\Auxiliary\Build\vcvarsall.bat" set "vsroot=%~1"
exit /b 0

:have_msvc
pushd "%~dp0"
if not exist build mkdir build

cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS /Fe:build\embed.exe /Fo:build\\ tools\embed.c
if errorlevel 1 goto :fail
build\embed.exe build\ui_files.c ui\index.html ui\app.css ui\app.js
if errorlevel 1 goto :fail

cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS /I src /I ..\common ^
   /Fe:build\profile-editor.exe /Fo:build\\ ^
   src\main.c src\http.c src\api.c src\cnf.c src\json.c build\ui_files.c ^
   ..\cpmemu\src\docs_open_win.c ^
   /link ws2_32.lib shell32.lib shlwapi.lib winmm.lib advapi32.lib
if errorlevel 1 goto :fail

rem Line-model self-test (section 13, phase 5): every shipped profile must
rem load and serialize back byte-identical.
build\profile-editor.exe --roundtrip ..\cpmemu\profiles
if errorlevel 1 goto :fail

popd
exit /b 0

:fail
popd
exit /b 1
