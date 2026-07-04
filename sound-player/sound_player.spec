# -*- mode: python ; coding: utf-8 -*-
#
# PyInstaller spec: build a standalone sound-player.exe with NO Python,
# NO venv, and NO per-user native setup.
#
# MIDI cart slots render on the host MIDI synth via winmm (a Windows
# system DLL - nothing to bundle). The only thing bundled is:
#   - sidplayfp.exe under .sidplayfp/ for SID playback (shelled out).
#   - mido (pure-Python MIDI parser).
#
# The .sidplayfp/ tree is gitignored per-developer setup; run install.bat
# (or drop it in per the README) before building.
#
# Build:  pyinstaller sound_player.spec        (or: build-exe.bat)
# Output: dist/sound-player.exe  (onefile)

import os
from PyInstaller.utils.hooks import collect_all

here = os.path.abspath(os.getcwd())


def _need(path):
    if not os.path.isfile(path):
        raise SystemExit(
            "sound_player.spec: required asset missing:\n    %s\n"
            "Run install.bat and populate .sidplayfp/ first (see README.md)."
            % path)
    return path


datas = [
    (_need(os.path.join(here, ".sidplayfp", "sidplayfp.exe")), ".sidplayfp"),
]
binaries = []

# mido is pure-python but collect everything so no submodule is missed.
_md_datas, _md_binaries, _md_hidden = collect_all("mido")
datas += _md_datas
binaries += _md_binaries
hiddenimports = _md_hidden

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
