# -*- mode: python ; coding: utf-8 -*-
#
# PyInstaller spec: build a standalone sound-player.exe with NO Python,
# NO venv, and NO per-user native setup.
#
# Bundles:
#   - FluidSynth runtime: libfluidsynth-3.dll + SDL3.dll + sndfile.dll,
#     placed under .fluidsynth/bin/ inside the bundle (audio.py adds that
#     dir to the DLL search path via resource_base()).
#   - A default GM SoundFont (.sf2) under .fluidsynth/ so MIDI plays with
#     no --soundfont flag.
#   - sidplayfp.exe under .sidplayfp/ for SID playback (shelled out).
#
# The .fluidsynth/ and .sidplayfp/ trees are gitignored per-developer
# setup; run install.bat (or drop them in per the README) before building.
#
# Build:  pyinstaller sound_player.spec        (or: build-exe.bat)
# Output: dist/sound-player.exe  (onefile)

import os
from PyInstaller.utils.hooks import collect_all

here = os.path.abspath(os.getcwd())
fs_bin = os.path.join(here, ".fluidsynth", "bin")


def _need(path):
    if not os.path.isfile(path):
        raise SystemExit(
            "sound_player.spec: required asset missing:\n    %s\n"
            "Run install.bat and populate .fluidsynth/ + .sidplayfp/ first "
            "(see README.md)." % path)
    return path


# Native FluidSynth DLLs -> .fluidsynth/bin/ inside the bundle.
binaries = [
    (_need(os.path.join(fs_bin, "libfluidsynth-3.dll")), ".fluidsynth/bin"),
    (_need(os.path.join(fs_bin, "SDL3.dll")),            ".fluidsynth/bin"),
    (_need(os.path.join(fs_bin, "sndfile.dll")),         ".fluidsynth/bin"),
]

# Default SoundFont (first .sf2 found under .fluidsynth/) -> .fluidsynth/.
_sf2 = sorted(
    f for f in os.listdir(os.path.join(here, ".fluidsynth"))
    if f.lower().endswith(".sf2")
) if os.path.isdir(os.path.join(here, ".fluidsynth")) else []
if not _sf2:
    raise SystemExit(
        "sound_player.spec: no .sf2 SoundFont under .fluidsynth/ — the "
        "standalone build ships one so MIDI works out of the box. Drop a "
        "GM SoundFont there (see README.md) and rebuild.")

datas = [
    (os.path.join(here, ".fluidsynth", _sf2[0]), ".fluidsynth"),
    (_need(os.path.join(here, ".sidplayfp", "sidplayfp.exe")), ".sidplayfp"),
]

# mido is pure-python but collect everything so no submodule is missed.
_md_datas, _md_binaries, _md_hidden = collect_all("mido")
datas += _md_datas
binaries += _md_binaries
hiddenimports = _md_hidden + ["fluidsynth"]

a = Analysis(
    ["sound_player.py"],
    pathex=[here],
    binaries=binaries,
    datas=datas,
    hiddenimports=hiddenimports,
    hookspath=[],
    runtime_hooks=[],
    excludes=[],
    noarchive=False,
)
pyz = PYZ(a.pure)

exe = EXE(
    pyz,
    a.scripts,
    a.binaries,
    a.datas,
    [],
    name="sound-player",
    debug=False,
    bootloader_ignore_signals=False,
    strip=False,
    upx=False,
    console=True,
    disable_windowed_traceback=False,
    target_arch=None,
    codesign_identity=None,
    entitlements_file=None,
)
