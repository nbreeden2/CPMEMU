# tek-display

SDL3 display program for the Tektronix 4010/4014 storage-tube terminal,
driven by `cpmemu` over TCP. Port of
[rricharz/Tek4010](https://github.com/rricharz/Tek4010) (GTK3 + Cairo,
GPL-3) to native Windows + SDL3.

```
   cpmemu                          tek-display
                                   (this program)
   ┌─────────────────┐             ┌──────────────────────┐
   │  SIO channel    │             │  Tek decoder (lifted │
   │  (placeholder   │ ──TCP────▶  │  verbatim from       │
   │   SIO or SIO-2) │   socket    │  rricharz/tek4010.c) │
   │  tcp-listen:N   │ ◀──key──    └──────────┬───────────┘
   └─────────────────┘  echo                  │
                                              ▼
                                   ┌──────────────────────┐
                                   │  storage-tube engine │
                                   │  (two streaming      │
                                   │   textures, fade,    │
                                   │   erase recipe)      │
                                   └──────────┬───────────┘
                                              ▼
                                          SDL3 window
                                          (vectors + chars +
                                           drawing-spot fade)
```

cpmemu listens (its `tcp-listen:PORT` SIO backend); tek-display
connects out. Bytes from CP/M's serial channel arrive as Tek
escape-stream input, the decoder parses them, and the storage-tube
renderer paints the SDL3 window. Keystrokes typed into the Tek
window are sent back over the same socket — CP/M sees them as
serial input.

See [TEK_DISPLAY.md](../TEK_DISPLAY.md) for the full design.

## Status

| Step | Adds | Done |
|---|---|---|
| 0 | Design doc + upstream read | ✅ |
| 1 | SDL3 window scaffold + build | ✅ |
| 2 | Decoder lifted verbatim from rricharz; log-only stubs | ✅ |
| 3 | Storage-tube rendering on SDL3 (two-texture model + fade + erase) | ✅ |
| 3.5 | 8×16 ASCII bitmap font for character rendering | ✅ |
| 4 | TCP client → cpmemu's `tcp-listen` SIO backend | ✅ |
| 5 | Keystroke echo back over the socket; end-to-end demo works | ✅ |
| 6 | Polish (CLI flags, dedicated-channel demo, README) | partial |

## Build

Reuses the SDL3 install `dazzler-display` already has. From this
directory:

```
build.bat
```

Output lands at `build\tek-display.exe` plus a copy of `SDL3.dll`.
If you want an independent SDL3 install, drop one under
`tek-display\SDL3-X.Y.Z\` and edit `SDL2_DIR` at the top of
`build.bat`. (Variable kept named `SDL2_DIR` for continuity with
`dazzler-display`'s build script — points at SDL3 in both.)

## Run

Three modes:

### Live, connected to cpmemu (TCP)

```
build\tek-display.exe --connect
```

Default target is `127.0.0.1:13770`. Use `--connect HOST:PORT`
or `--connect PORT` to override.

The window title reflects connection state — *waiting* /
*connecting* / *connected*. Reconnect retries every 1 s after a
disconnect, so you can launch the two programs in either order.

### Live, over a host serial port (real hardware)

```
build\tek-display.exe --serial COM3          # 9600 8N1 (default)
build\tek-display.exe --serial COM3:19200    # pick the baud
```

Talks to a **physical machine** over an RS-232 host serial port —
e.g. a real IMSAI 8080 / Z80 running `MANDEL` and emitting the Tek
escape stream out its serial card. The port is **8N1, no flow
control**; the baud must match the machine's serial port. Keystrokes
and GIN crosshair reports go back out the same port, so click-to-zoom
works against real silicon exactly as it does against cpmemu.

The port is (re)opened every second until it appears, so start
tek-display and the machine in either order. The title shows
`opening COMx...` then `COMx @ BAUD 8N1`. For wires faster than
~19200, add `--baud 0` so the decoder isn't the bottleneck.

> On the machine, point your Tek program at whatever serial port is
> cabled to the host (a null-modem cable / USB-RS-232 adapter). For
> `MANDEL` that's the SIO-2 channel-B ports it already plots to
> (data `04` / status `05`); wire that card to the host port.

### Offline, replaying a `.plt` file

```
build\tek-display.exe --input ..\cpmemu\build\disks\plotv1.unpacked\0\01.PLT
```

Loads the file into the decoder's input ring at startup. Useful
for testing the renderer without standing up cpmemu, and what we
used during port development.

`--connect`, `--serial` and `--input` are mutually exclusive.

### Canvas size

By default the canvas is the period-correct **1024×780** 4:3 Tek CRT.
Pass **`--TEK1024`** (or `--square`) for a full **1024×1024** 1:1
square canvas — it reveals the band above the old CRT top edge and
gives square pixels, handy for compute-art like a Mandelbrot. The
HUD, alpha-text home, and hardcopy all follow the active size;
`--TEK780` forces the default. tek-display stays pure-CLI — wrap the
full launch line in a scenario `.bat` rather than a config file.

## cpmemu-side configuration

cpmemu's existing `tcp-listen` SIO backend is the wire. Two
reasonable layouts in `cpmemu/build/CPMEMU.CNF`:

### Option A — share the console with the Tek

```
SIO_BACKEND = tcp-listen:13770
```

The placeholder SIO console routes through tek-display. CP/M's
prompt appears in the Tek window as alpha-mode text; you type at
that window and CP/M responds. PLOT.C runs unmodified — its VT100
aux-port escape sequences (`<ESC>[?38h` / `<ESC>ETX`) are ANSI
passthrough that the Tek decoder safely ignores.

This is the simplest way to demo the stack and what the
"end-to-end working" Step 5 verified.

### Option B — dedicated Tek channel

```
SIO2_CHA = cmd                       # console stays in cmd
SIO2_CHB = tcp-listen:13770          # SIO-2 channel B = Tek wire
```

Console stays in your cmd window; the Tek receives only graphics.
Setting any `SIO2_*` key suppresses the placeholder SIO, so we
explicitly route channel A back to `cmd` to preserve the console.

`PLOT2.COM` (compiled from [examples/PLOT2.C](examples/PLOT2.C) —
copy onto the `plotv1` disk to compile) drives this layout. It uses BDS C's native `inp()`/`outp()` to spin on
the 8251 TxRDY status bit at port `0x05` and write data bytes to
port `0x04` — the SIO-2 channel B endpoints — bypassing BDOS
console entirely. Compile from CP/M:

```
B>cc plot2
B>clink plot2 wildex20
B>plot2 01.plt          # plot one
B>plot2 *.plt -C -L     # loop over all, clear between
```

Status messages (with `-M`) still go to the console (cmd window);
only the Tek byte stream goes through SIO-2 chB.

## Storage-tube model

The visual character of a real Tek 4010 is the storage-tube
phosphor: vectors *land* with a bright "drawing spot" that **fades
over ~150 ms** to a softer permanent green; the green stays burnt
into the tube indefinitely until an explicit erase wipes it (which
itself flashes the whole screen briefly green before fading back to
the dim "flood gun" background).

The implementation mirrors upstream rricharz directly, just on
SDL3:

- **Two textures.** `tex_perm` is the storage tube — vectors stay
  forever until erase. `tex_temp` is the bright drawing spot —
  faded each frame.
- **Fade.** Each frame, before the decoder runs, every pixel on
  `tex_temp` is multiplied by `(1 - FADE)`, with `FADE = 0.15` for
  60 Hz vsync. Result is a ~100–150 ms half-life — drawing-spot
  trails decay smoothly.
- **Erase recipe.** `tube_clearPersistent` paints the permanent
  surface with the BG flood, paints the temporary surface with a
  semi-bright flash, sets `isBrightSpot=1`. The fade machinery then
  decays the flash over the next several frames — that's the
  visible "screen wipe" effect. Press **Home / PgUp / PgDown** to
  trigger one.
- **Colour.** All shades are derived from upstream's HSL→RGB
  formula `(intensity*sat, intensity, intensity*sat)` with the
  exact same constants — `BLACK_INTENSITY=0.08`, `NORMAL=0.7`,
  `BRIGHT_SPOT=1.0`, etc. The visible green is identical in
  character to upstream.
- **Composite.** Permanent renders with `BLENDMODE_NONE`
  (overwrite), temporary with `BLENDMODE_ADD` over the top —
  closest stock SDL3 equivalent of upstream's
  `CAIRO_OPERATOR_LIGHTEN`.

## Decoder

`tek4010.c` is lifted verbatim from rricharz with three-line edits
only: dropping unused Unix headers, dropping `main.h` (transitively
pulled in `cairo.h`), and a 2-line `usleep` shim for Windows. The
state machine, coordinate parsing, escape-sequence handling, baud-
rate throttling, sub-pixel scaling, intensity/defocus tables —
all upstream's logic, byte-for-byte.

The decoder calls only into `tube.h`. We rewrote `tube.c`'s
function bodies to use SDL3 streaming-texture pixel buffers
instead of Cairo, but every name and signature is upstream's.

## CLI

```
--connect TARGET   Connect to cpmemu's tcp-listen serial backend.
                   TARGET is HOST:PORT or just PORT (default host
                   127.0.0.1, default port 13770).
--serial COMx[:BAUD]  Talk to a physical machine (real IMSAI/Z80) over
                   a host serial port. 8N1, no flow control; BAUD
                   default 9600. Re-opened until present (either start
                   order). For >19200 add --baud 0. Bidirectional, so
                   GIN click-to-zoom works against real hardware.
--input FILE       Offline mode: feed FILE (a .plt or raw escape
                   stream) to the decoder. Mutually exclusive with
                   --connect / --serial.
--baud N           Throttle decoder consumption to N baud (default
                   19200, matches upstream rricharz). 0 disables
                   throttling. Above 19200 the fade is auto-skipped.
--fast             Skip the bright-spot fade and just clear the
                   temporary surface each frame. Recommended on
                   slower hosts; auto-enabled at high baud rates.
--keepsize         Don't reset the font size on screen erase. Some
                   historic plot files don't re-issue the size
                   escape after a clear and look wrong without this.
--TEK1024,         Use a full 1024x1024 1:1 square canvas instead of
  --square         the default 4:3 storage-tube CRT (1024x780).
                   Reveals the normally-off-tube top band; square
                   pixels. For compute-art like the APU Mandelbrot.
--TEK780           Force the default 4:3 canvas (1024x780).
-h, --help         This help.
```

## Keyboard

| Key | Effect |
|---|---|
| Esc, Ctrl-Q | Quit tek-display (never goes on the wire) |
| Home, PgUp, PgDown | Trigger Tek screen erase |
| Enter | Send CR (0x0D) to CP/M |
| Backspace | Send BS (0x08) |
| Tab | Send 0x09 |
| Ctrl-A..Ctrl-Z | Send 0x01..0x1A (so Ctrl-C, Ctrl-Z work) |
| Printable chars | Sent as ASCII via `SDL_EVENT_TEXT_INPUT` (Shift / CapsLock applied by the OS) |

## Demo with the `plotv1` corpus

`cpmemu/build/disks/plotv1.unpacked/0/` ships with `PLOT.COM` (a
BDS C program) and 13 `.plt` files (`01.PLT` through `13.PLT`).

With Option A above and the disk mounted as B::

```
cpmemu MON> G F800        ← (or AUTOSTART = F800 in CNF)
A>B:
B>PLOT 01.PLT             ← single plot
B>PLOT *.PLT -L -C -D 40  ← all plots, looping, clear between, 4 s delay (at 2 MHz)
```

`PLOT.COM`'s help (`PLOT` with no args) lists all the flags.

## License

- This program: GPL-3 — same as upstream rricharz/Tek4010 (the
  `tek4010.c` decoder + `tube.c` rendering algorithm carry that
  copyleft).
- Bundled font (`font_8x16.c`): MIT — derived from
  [susam/pcface](https://github.com/susam/pcface)'s oldschool-vga-8x16
  glyph data, which itself comes from the IBM PC VGA ROM 8×16
  font (public-domain factual content).

## Screenshot capture

Two ways to grab the storage tube (plot only, no HUD), both at the
active canvas size:

- **HUD button** — click `[HARDCOPY]`; writes a timestamped
  `tek-cap-YYYYMMDD-HHMMSS.bmp` next to the exe.
- **External trigger** — used by the `tek_screenshot` MCP bridge tool so
  an agent can capture the Tek without a human clicking the HUD. Drop an
  empty `tek-shot.req` next to the exe; the main loop polls for it
  (`poll_capture_request`), saves the tube to `tek-shot.bmp`, and touches
  `tek-shot.ok` when the BMP is complete. A requester deletes any stale
  `tek-shot.{ok,bmp}`, writes `tek-shot.req`, waits for `tek-shot.ok`,
  then reads `tek-shot.bmp` (a 32-bpp bottom-up BGRA BMP).

## GIN mode (graphic input)

Implemented. On `ESC SUB` (0x1B 0x1A) the decoder enters crosshair mode
(`isGinMode`); main.c draws a live crosshair overlay that follows the
mouse, and a **click or key** sends a Tek GIN report
`[key, Xhi, Xlo, Yhi, Ylo, CR]` back over the socket (left-click → `' '`,
right-click → `'R'`, a typed key → that char — like striking a key on a
real 4010). The host reads it off the same SIO channel it plots to. See
`gin_report()` in `main.c`; `Demos\mandel`'s click-to-zoom is the demo.

## Future work

- **APL mode**, **ARDS decoder** — non-goals for v1, present in
  upstream and could be ported when there's a use case.
