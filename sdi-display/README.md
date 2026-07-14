# sdi-display

SDL3 renderer for the emulated **Cromemco SDI** (Standard Display
Interface) colour-graphics card in cpmemu. A separate native window
that connects to cpmemu over TCP and draws the SDI's output - the same
external-display pattern as `dazzler-display`, `tek-display`, and
`sound-player`.

See [`SDI_CARD.md`](../SDI_CARD.md) for the card design and the S1-S10
implementation plan.

## Status

**S2 skeleton.** Opens a window, accepts the emulator's connection,
parses the framed wire protocol, and tracks the SDI control registers
(shown in the window title). It paints black - palette and frame-buffer
rendering (the actual picture) land in **S3**.

## Build

Requires an SDL3 dev package. By default the build reuses the sibling
`dazzler-display\SDL3-3.4.4` copy so there's no second 58 MB SDL3 tree;
override `SDL2_DIR` to point elsewhere.

```
build.bat
```

Produces `build\sdi-display.exe` (+ `build\SDL3.dll` copied beside it).

## Run

Start it before (or alongside) cpmemu, then launch cpmemu with the SDI
card pointed at it:

```
sdi-display\build\sdi-display.exe            # listens on 127.0.0.1:13752
cpmemu --profile sditest-disp                # SDI = on + SDI_HOST = 127.0.0.1
```

An optional numeric argument overrides the TCP port (must match the
emulator's `SDI_PORT_TCP`). Pass `-v` (or `--verbose`) to log every
MODE/RESET message to the console; by default these are silent, since a
running program toggles the mode registers every frame - the window
title already shows the current mode, and a real resolution change is
logged once regardless. Press **Esc** or close the window to quit; it
also exits when the emulator disconnects, like the other companions.

## Wire protocol (card -> display)

Little-endian framed messages. Header = `u8 magic 'S'`, `u8 cmd`,
`u16 len` (payload length), followed by `len` payload bytes.

| cmd | name    | payload |
|-----|---------|---------|
| 01  | RESET   | (none) |
| 02  | MODE    | `u8 ctrl` (port 82h), `u8 ctrl2` (port 83h) |
| 03  | PALETTE | 48 bytes: 16 x `[r,g,b]` nybbles *(S3)* |
| 04  | FRAME   | `u16 offset`, then frame-buffer bytes *(S3)* |

Status (`VG/VS/HG/ODD`) is **not** a wire message - the card generates
scan timing locally for port 82h reads, so the display never replies.

The emitter is `cpmemu/src/cromemco_sdi.c`.
