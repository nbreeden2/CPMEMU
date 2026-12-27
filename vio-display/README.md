# vio-display

The screen of cpmemu's emulated **IMSAI VIO** video board: a separate SDL3
window that cpmemu's VIO card connects to over TCP (default 13758). It
draws 80 or 40 characters by 24 or 12 lines from the VIO character ROM,
in the board's four character modes, with whole-screen reverse.

See [`VIO_CARD.md`](../VIO_CARD.md) for the card, the wire protocol and
the plan.

## Use

```
vio-display [PORT] [-v] [-k|--keep] [--dump FILE]
```

In a profile: `VIO = on`, `VIO_HOST = 127.0.0.1`, and `VIO_AUTOSTART = on`
to have cpmemu start it.

In the window: **F1** shows the keys, **F2** changes the colour (white,
green, amber), **F3** switches the scanline effect. They are remembered
in `vio-display.settings` beside the program. Other keys are for the VIO
keyboard (not wired yet).

## Build

`build.bat` (MSVC + SDL3; reuses `dazzler-display\SDL3-3.4.4` unless
`SDL2_DIR` points elsewhere). Linux: the top-level CMake build.

The character patterns come from z80pack (MIT); see
`packaging/licenses/VIO.txt`.
