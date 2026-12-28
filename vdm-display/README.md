# vdm-display

The screen of cpmemu's emulated **Processor Technology VDM-1** video
board: a separate SDL3 window that cpmemu's VDM card connects to over
TCP (default 13759). It draws 16 lines of 64 characters from the board's
1K of screen memory, with the scrolling and "window shade" set by the
board's port, the inverse-video cursor, and the six switches (video,
cursor, control characters and CR/VT blanking). The character ROM can be
the MCM6574, MCM6575 or MCM6576.

See [`VDM1_CARD.md`](../VDM1_CARD.md) for the card, the wire protocol and
the plan.

## Use

```
vdm-display [PORT] [-v] [-k|--keep] [--dump FILE] [--type KEYS]
```

In a profile: `VDM = on`, `VDM_HOST = 127.0.0.1`, and
`VDM_AUTOSTART = on` to have cpmemu start it. The switches and the ROM
are the card's keys (`VDM_VIDEO`, `VDM_CURSOR`, `VDM_CONTROL`,
`VDM_CHARSET`), not window settings.

The window is also the keyboard on the VDM card (`VDM_KBD`, ports
04/05). Text goes as typed; Enter sends 0D, Backspace 08, Tab 09, Esc
1B, Delete 7F, Ctrl+letter the control code. The cursor keys send
CUTER's codes: Up ^W, Down ^Z, Left ^A, Right ^S, Home ^N.

The F-keys belong to the window: **F1** shows them, **F2** changes the
colour (white, green, amber), **F3** switches the scanline effect. They
are remembered in `vdm-display.settings` beside the program.

For tests, `--dump FILE` writes the picture as a 576 x 208 BMP when
cpmemu goes, and `--type KEYS` types KEYS once cpmemu connects
(`{enter}`, `{up}`, `{ctrl-c}` and so on name keys).

## Build

`build.bat` (MSVC + SDL3; reuses `dazzler-display\SDL3-3.4.4` unless
`SDL2_DIR` points elsewhere). Linux: the top-level CMake build.

The character patterns are read from Motorola's data sheet for the
MCM6570-series ROMs; `tools/gen_charset.py` turns `tools/mcm657x.json`
into `src/vdm_charset.h`. See `packaging/licenses/VDM.txt`.
