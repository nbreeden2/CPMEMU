@echo off
setlocal enableextensions

rem ----------------------------------------------------------------------
rem Build pxsconv.exe (PXS_TOOLS.md step 2): pictures to and from
rem Cromemco SDI .PXS files. Plain C, no libraries; stb_image and
rem stb_image_write (public domain) are compiled in from src\.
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

cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS /I src ^
   /Fe:build\pxsconv.exe /Fo:build\\ ^
   src\main.c src\pxs.c src\image.c src\stb.c
if errorlevel 1 goto :fail

popd
exit /b 0

:fail
popd
exit /b 1
