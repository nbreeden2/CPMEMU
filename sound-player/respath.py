"""Resolve bundled-resource paths for both source runs and PyInstaller
frozen builds.

When frozen (a standalone .exe built by PyInstaller), the native bits we
ship alongside the code — the FluidSynth DLLs under `.fluidsynth/bin/`, a
default `.sf2` SoundFont, and `.sidplayfp/sidplayfp.exe` — are unpacked
under `sys._MEIPASS` (the onefile temp-extract dir, or the onedir
`_internal` folder). In a normal source checkout they sit next to the
Python files. `resource_base()` returns the right root for either case so
the rest of the code can just do `resource_base() / ".fluidsynth" / ...`.
"""

from __future__ import annotations

import sys
from pathlib import Path


def resource_base() -> Path:
    """Root directory that bundled resources are found under."""
    if getattr(sys, "frozen", False):
        meipass = getattr(sys, "_MEIPASS", None)
        if meipass:
            return Path(meipass)
        return Path(sys.executable).resolve().parent
    return Path(__file__).resolve().parent
