# dazzler-display

SDL3 display program for the Cromemco DAZZLER card emulated by `cpmemu`.

Opens a window, listens on a TCP port for `cpmemu` to connect, and
renders each 2K framebuffer it receives as a 64×64 16-color image
scaled up to a more visible size.

---

## Install SDL3

Download the SDL3 Windows development package from
[libsdl.org](https://libsdl.org/) — typically named
`SDL3-devel-X.X.X-VC.zip` or `SDL3-X.X.X-win32-x64.zip` — and extract
it anywhere.

Point the `SDL2_DIR` environment variable (name kept from the
original SDL2 plan for continuity — yes, it points at SDL3) at the
extracted folder. The build expects this layout:

```
%SDL2_DIR%\
  include\
    SDL.h                  (forwarding shim)
    SDL3\
      SDL.h
      ... (all SDL3 headers)
  lib\
    x64\
      SDL3.lib
      SDL3.dll
```

Set the environment variable permanently (System → Environment
Variables → New) or edit `build.bat` to hard-code it:

```
set SDL2_DIR=D:\VisualStudio\CPMEMU\dazzler-display\SDL3-3.4.4
```

---

## Build

From a cmd prompt in this directory:

```
> build.bat
```

`build.bat` auto-locates your Visual Studio install via `vswhere`, so
no "x64 Native Tools" prompt is needed. The output lands in
`build\dazzler-display.exe` alongside a copy of `SDL3.dll`.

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

Once connected, `cpmemu` sends a state+framebuffer packet at up to
~30 Hz. The display program paints whatever's in RAM at the DAZZLER's
current FBBASE.

A tick that would rebuild a byte-identical packet sends nothing, so a
motionless screen costs no traffic at all (it used to push all 2054
bytes every 33 ms regardless). This is all-or-nothing - the wire format
has no partial-update message, so one changed pixel still costs a whole
packet, and only a genuinely static screen saves anything.

Because an idle link now carries no data, the emulator can no longer
learn that the display died from a failing `send()`. It instead polls
the socket for a close: the display is receive-only, so anything
readable there can only be a shutdown or an error. Killing the display
while the picture is frozen is still noticed within a tick, and
restarting it gets a full repaint.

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
- **No CRT-effect rendering.** `SDL_LOGICAL_PRESENTATION_INTEGER_SCALE`
  with nearest-neighbor gives pixel-perfect chunky pixels. A shader
  pass for phosphor/scanline effects could be a future project.

---

## License

Same as the surrounding CPMEMU project.
