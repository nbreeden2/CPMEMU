@echo off
setlocal enableextensions

rem ----------------------------------------------------------------------
rem Build frontpanel-display.exe using SDL3 (+ OpenGL, stb_image).
rem
rem SDL2_DIR (legacy env var name kept for continuity across the display
rem companions) points at an SDL3 dev package with the standard Windows
rem VC layout:
rem
rem   %SDL2_DIR%\include\SDL3\SDL.h
rem   %SDL2_DIR%\lib\x64\SDL3.lib
rem   %SDL2_DIR%\lib\x64\SDL3.dll
rem
rem By default it reuses the sibling dazzler-display copy so we don't
rem carry a second 58 MB SDL3 tree. Override by setting SDL2_DIR before
rem running this script. Get SDL3 from https://libsdl.org/ if neither
rem exists.
rem ----------------------------------------------------------------------

if not defined SDL2_DIR set SDL2_DIR=D:\VisualStudio\CPMEMU\dazzler-display\SDL3-3.4.4

if not exist "%SDL2_DIR%\include\SDL3\SDL.h" (
    echo ERROR: SDL.h not found at "%SDL2_DIR%\include\SDL3\SDL.h".
    echo SDL2_DIR does not appear to point at an SDL3 dev package.
    echo Set SDL2_DIR to an extracted SDL3-devel-X.X.X-VC package.
    exit /b 1
)

if defined VSCMD_ARG_TGT_ARCH goto :have_msvc

set "vsroot="
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" set "vswhere=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
rem In a subroutine: cmd misparses "(x86)" inside parenthesised blocks.
if exist "%vswhere%" call :run_vswhere

rem vswhere can lag a new VS release (VS 18 / 2026 returns nothing), so
rem fall back to the canonical install folders.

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

call "%vsroot%\VC\Auxiliary\Build\vcvarsall.bat" x64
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

rem /SUBSYSTEM:WINDOWS so `start frontpanel-display.exe` from a .bat doesn't
rem pop a separate console window. main.c attaches to the parent console
rem (when one exists) so diagnostic output is still visible from a shell.
rem WANT_SDL selects the FrontPanel library's SDL code paths; src\compat
rem maps its SDL2-style includes (SDL.h, SDL_image.h, SDL_mixer.h) to SDL3.
cl /nologo /W3 /O2 /D_CRT_SECURE_NO_WARNINGS /DWANT_SDL /wd4244 /wd4305 /wd4267 /wd4334 ^
   /I "%SDL2_DIR%\include" /I src\compat /I src\fp /I ..\common ^
   /Fe:build\frontpanel-display.exe /Fo:build\ ^
   src\main.c src\fp_compat.c ^
   src\fp\lpanel.c src\fp\lp_font.c src\fp\lp_gfx.c src\fp\lp_main.c ^
   src\fp\lp_materials.c src\fp\lp_switch.c src\fp\lp_utils.c src\fp\lp_window.c ^
   /link /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup ^
   /LIBPATH:"%SDL2_DIR%\lib\x64" ^
   SDL3.lib opengl32.lib ^
   ws2_32.lib user32.lib kernel32.lib shell32.lib

set RC=%ERRORLEVEL%

if %RC% equ 0 (
    if exist "%SDL2_DIR%\lib\x64\SDL3.dll" (
        copy /Y "%SDL2_DIR%\lib\x64\SDL3.dll" build\SDL3.dll >NUL
    )
    rem The exe loads panels\<model>\<2d|3d>\ from beside itself.
    xcopy /E /I /Y /Q panels build\panels >NUL
)

popd
exit /b %RC%
