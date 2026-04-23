# dazzler-display

SDL2 display program for the Cromemco DAZZLER card emulated by `cpmemu`.

Opens a window, listens on a TCP port for `cpmemu` to connect, and
renders each 2K framebuffer it receives as a 64×64 16-color image
scaled up to a more visible size.

---

## Install SDL2

Download the SDL2 Windows development package from
[libsdl.org](https://libsdl.org/) — the file named something like
`SDL2-devel-2.30.0-VC.zip` — and extract it anywhere.

Set `SDL2_DIR` to the extracted folder. The build expects this
layout:

```
%SDL2_DIR%\
  include\
    SDL.h
    ... (SDL2 headers)
  lib\
    x64\
      SDL2.lib
      SDL2main.lib
      SDL2.dll
```

Set the environment variable permanently (System → Environment
Variables → New) or per-session:

```
> set SDL2_DIR=C:\libs\SDL2-2.30.0
```

---

## Build

From a cmd prompt in this directory:

```
> build.bat
```

`build.bat` auto-locates your Visual Studio install via `vswhere`, so
no "x64 Native Tools" prompt is needed. The output lands in
`build\dazzler-display.exe` alongside a copy of `SDL2.dll`.

---

## Run

```
> build\dazzler-display.exe
dazzler-display listening on 127.0.0.1:13750
```

The window title reflects connection state:
- *DAZZLER - waiting for emulator*
- *DAZZLER - connected (on)*   ← DAZZLER enabled in the CPU program
- *DAZZLER - connected (off)*  ← display disabled (blank)
- *DAZZLER - emulator closed*  ← connection dropped

Close the window or press Escape to exit.

To pick a non-default port:

```
> build\dazzler-display.exe 13900
```

---

## Connect `cpmemu` to it

Add a line to `CPMEMU.CNF` (next to `cpmemu.exe`):

```
DAZZLER_DISPLAY = 127.0.0.1:13750
```

Start `cpmemu.exe`. On startup it tries to connect to the display
and retries every second if the display isn't up yet. You should see:

```
dazzler: connected to display at 127.0.0.1:13750
```

Once connected, every ~33 ms `cpmemu` sends a state+framebuffer
packet. The display program paints whatever's in RAM at the DAZZLER's
current FBBASE.

---

## Protocol (reference)

Fixed-size 2054-byte messages, emulator → display:

```
offset  size  field
------  ----  -----
  0      1    magic 'D' (0x44)
  1      1    version (1)
  2      1    enable flag (0 = disabled, 1 = enabled)
  3      1    mode byte (as last written to port 0F)
  4      2    FBBASE (little-endian, informational)
  6    2048   framebuffer (raw bytes from CPU memory)
```

The framebuffer is in the DAZZLER's native quadrant-packed 64×64
16-color layout when `mode & 0x3F` is 0x3F. Other modes aren't
rendered yet — the display decodes every frame as if it were 64×64
16-color regardless of the mode byte.

---

## Limitations (today)

- **One display mode.** Only 64×64 16-color (mode `0x3F`) is decoded.
  Other modes (128×128 B/W, 32×32, etc.) pass through the protocol
  but render as garbage.
- **One client at a time.** The listener accepts one connection;
  subsequent ones wait until the current one drops.
- **IPv4 localhost.** The emulator side currently requires a
  dotted-quad IPv4 in `DAZZLER_DISPLAY`; hostname/DNS support isn't
  implemented yet.
- **No CRT-effect rendering.** Flat nearest-neighbor pixels. A
  shader-based scanline/phosphor effect would be a future project.

---

## License

Same as the surrounding CPMEMU project.
