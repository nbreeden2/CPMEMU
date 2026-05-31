# CPMEMU Tek 4010/4014 Display — Design Specification

*Status: draft for discussion. Nothing is built from this yet.*

The Phase 6 Tek terminal is a port of [rricharz/Tek4010](https://github.com/rricharz/Tek4010)
(GTK3 + Cairo, GPL-3) to SDL3 + native Windows, parallel in shape to
[dazzler-display](dazzler-display/). The upstream emulator is the
canonical hobbyist Tek 4010/4014 — it explicitly models the storage-
tube phosphor with a fading drawing spot, which is precisely the
visual character we want to keep. The port preserves every
algorithmic detail of the rendering and decoder; only the rendering
*sink* and the I/O *transport* change.

The wire side is the existing `tcp-listen` serial backend in cpmemu:
the user routes any SIO channel to a TCP listener, the Tek display
program connects in, every byte the 8080 sends to that channel comes
out as drawing commands on the storage tube.

This doc settles **format**, **rendering port strategy**, **wire
topology**, and **scope** before any code lands — same discipline as
`SOUND_CARD.md`.

---

## Contents

1. [Goals](#1-goals)
2. [Non-goals](#2-non-goals)
3. [Architecture](#3-architecture)
4. [What survives from upstream](#4-what-survives-from-upstream)
5. [What gets rewritten](#5-what-gets-rewritten)
6. [Storage-tube rendering model](#6-storage-tube-rendering-model)
7. [SDL3 specifics](#7-sdl3-specifics)
8. [Wire side — cpmemu's serial channel](#8-wire-side)
9. [The demo program](#9-the-demo-program)
10. [Open questions](#10-open-questions)
11. [Implementation order](#11-implementation-order)
12. [References](#12-references)

---

## 1. Goals

- **Native Windows**, no WSL, no GTK runtime. Same install ergonomics
  as `dazzler-display.exe` and `sound-player`: drop the binary in
  `tek-display/build/`, launch it, point cpmemu at it.
- **Rendering fidelity preserved.** The port's *visible* behaviour is
  indistinguishable from the upstream: same green-on-black, same
  bright drawing spot fading over ~150ms after a vector lands, same
  full-screen erase that washes the tube green for a frame before
  fading to background. Pixel-perfect against rricharz isn't
  required, but the *character* is.
- **Decoder kept verbatim.** `tek4010.c` is renderer-agnostic — it
  only calls into `tube.h`. Lift it, leave it. Bug-for-bug compatible
  with upstream's escape-sequence handling.
- **TCP-client transport.** No fork+exec, no pipes. Connect to a
  cpmemu-side TCP listener; bytes flow in as decoder input.
- **Day-one demo:** drive 4014 graphics from CP/M with a `.plt` file
  on the `plotv1` disk that's already mounted as B:.

## 2. Non-goals

- **Not GTK.** All Cairo + GTK3 + Pango calls are replaced; the
  upstream's reliance on `popen("scrot")` for screenshots, on
  `gtk_main_quit`, on Cairo's compositing operators — all gone.
- **Not pixel-perfect with upstream.** Anti-aliasing differences
  between Cairo and SDL3 line drawing will produce slightly
  different vector edges; that's acceptable as long as the
  *appearance* is recognisably a Tek 4010.
- **Not full feature parity for v1.** Specifically, deferring:
  - **APL mode** (alternative character set + key remapping) — ~75
    lines of upstream code, not used by our `.plt` corpus. Add later
    if a real demand surfaces.
  - **ARDS terminal mode** — separate decoder for a related but
    distinct terminal; entirely unused.
  - **GIN mode** (graphics input — the crosshair cursor with mouse
    capture) — `.plt` playback doesn't use it. Worth adding eventually
    for interactive PLOT10 software.
  - **`-full` / fullscreen-undecorated** — windowed-only is fine for
    v1.
- **Not a session multiplexer.** One Tek display, one cpmemu
  connection. Single-client, localhost-only — same posture as
  `dazzler-display` and `sound-player`.

---

## 3. Architecture

```
 8080 firmware /          cpmemu                    tek-display
 CP/M program        (S-100 emulation)         (this program, native
                                                Win + SDL3)
   ┌─────────┐         ┌──────────────┐         ┌─────────────────┐
   │  OUT 02 │ ──port──▶│  SIO-2 chA   │ ──TCP──▶│  Tek decoder    │
   │  OUT 03 │  bus    │  (tcp-listen)│  socket │  (lifted from   │
   └─────────┘ ◀────── │              │ ◀────── │   tek4010.c)    │
        ▲              └──────────────┘  bytes  └────────┬────────┘
        │  CP/M reads                                    │
        │  status/data                                   ▼
                                                 ┌─────────────────┐
                                                 │ storage-tube    │
                                                 │ rendering       │
                                                 │ (ported tube.c) │
                                                 └────────┬────────┘
                                                          ▼
                                                     SDL3 window
                                                  (vectors + fade)
```

Three independent processes:

1. **CP/M program**, running in the 8080. Writes bytes to a chosen
   SIO channel — could be the placeholder SIO, SIO-2, or 88-2SIO,
   user's pick at config time. The application doesn't know it's
   driving a Tek terminal; it just emits the right escape sequences.
2. **cpmemu's serial layer** routes that channel through a
   `tcp-listen:PORT` backend. cpmemu owns the listener, accepts one
   client connection, and pumps bytes both ways.
3. **tek-display.exe** opens a TCP connection to the cpmemu listener,
   feeds incoming bytes to the Tek 4010 decoder, drives the storage-
   tube renderer, presents an SDL3 window.

Disconnects on either side close the link cleanly. cpmemu's listener
re-accepts; tek-display can be relaunched at any time. Same
posture as the rest of the project's "separate display program"
pattern.

---

## 4. What survives from upstream

Verbatim or near-verbatim, modulo include cleanup:

| File | Lines | Action |
|---|---|---|
| `tek4010.c` (decoder) | ~710 | **Verbatim.** Calls only into `tube.h`; renderer-agnostic. |
| `tube.h` (interface) | 64 | Adapted: `cairo_t *` parameters become opaque renderer handles. |
| Dash patterns array (`dashset[] = {2,6,2,2,6,3,3,3,6,6}`) | 1 | Verbatim. Indexed by `LineType` enum. |
| `intensity` / `defocus` tables for special-point-plot | ~6 | Verbatim. Cryptic 96-entry lookup. |
| Coordinate scaling for 4014 mode (4-bit sub-pixel `xy4014 & 3`) | ~10 | Verbatim. Easy to lose precision; don't risk a rewrite. |
| Baud-rate throttling logic (`characterInterval = 100000 / baud`) | ~10 | Verbatim. Preserves period feel for slow `.plt` playback. |
| HSL→RGB color formula | 1 | Verbatim: `(intensity*sat, intensity, intensity*sat)`. |
| `BRIGHT_SPOT_INTENSITY=1.0`, `NORMAL_INTENSITY=0.7`, `FADE=0.3`, etc. | ~10 | Verbatim. The visible "look" is encoded in these numbers. |

The decoder is the project's largest verbatim lift — about 30 KB of
code we never touch. That's the whole reason we picked rricharz.

---

## 5. What gets rewritten

| File / concern | Why |
|---|---|
| `main.c` (GTK setup, drawing-area, key handler, timer) | Replaced by an SDL3 event loop with `SDL_PollEvent`, `SDL_GetTicks`, `SDL_RenderPresent`. ~150 lines, clean rewrite. |
| `tube.c` rendering bodies | All `cairo_*` calls become SDL3 equivalents — see [§6](#6-storage-tube-rendering-model) and [§7](#7-sdl3-specifics). The function *signatures* in `tube.h` keep the decoder happy; only the bodies change. |
| `tube_init` I/O glue (pipe, fork, exec, FIONREAD, termios) | Replaced by a single TCP-client setup in our own `transport.c`. Cross-platform-clean (no Unix-isms). |
| `tube_isInput` / `tube_getInputChar` | New body that pulls from a non-blocking TCP recv buffer. |
| `tube_mSeconds` / `tube_u100ResetSeconds` (gettimeofday) | Replaced by `SDL_GetTicks` (millisecond) and `SDL_GetTicksNS / 100000` (100 µs units). |
| `tube_emulateDeflectionTime` (`usleep`) | Replaced by `SDL_DelayNS`. Same algorithm. |
| Font rendering (Cairo's `cairo_show_text` / Pango) | See [§7](#7-sdl3-specifics) — likely a bundled bitmap font. |
| The "ARDS" mode (`ards.c`) | Dropped for v1. |
| The APL key remap table loader (reads `~/.tek4010conf/aplkeys`) | Dropped for v1. |
| `system("scrot")` screenshot command on Ctrl-W | Either dropped, or replaced with `SDL_RenderReadPixels` + a `.bmp` writer if we feel like it. |

Net result: the decoder is intact, the rendering is on SDL3, and
the I/O layer is brand-new but small.

---

## 6. Storage-tube rendering model

The visual heart of the upstream emulator. Worth getting right.

### 6.1 Two surfaces, persistent + temporary

Upstream creates two Cairo surfaces:

- **`permanent_surface`** (opaque, no alpha): The storage tube
  itself. Vectors drawn here stay forever until `tube_clearPersistent`
  paints it black. New vectors *add* to this surface — they don't
  fade.
- **`temporary_surface`** (with alpha): The bright drawing spot
  overlay. Every vector + character + point is *also* drawn here in
  a brighter green. Each frame, the temporary surface is multiplied
  by `(1 - FADE) = 0.7` (`MULTIPLY` compositing operator with black
  + alpha 0.3), so the spot fades exponentially over ~150 ms. New
  drawing on top stays bright; old fades to invisible.

The composite to screen each frame:

```
display_pixel = max(permanent_pixel, temporary_pixel)    // CAIRO_OPERATOR_LIGHTEN
```

The `LIGHTEN` operator means a bright temporary pixel never *darkens*
the permanent one; it's purely additive in luminance.

In SDL3 we mirror this with two streaming textures:

| Upstream | SDL3 port |
|---|---|
| `permanent_surface` (Cairo COLOR) | `permanent_tex` (SDL3 streaming, `SDL_PIXELFORMAT_RGBA8888`) |
| `temporary_surface` (Cairo COLOR_ALPHA) | `temporary_tex` (SDL3 streaming, `SDL_PIXELFORMAT_RGBA8888`) |
| `cairo_set_operator(LIGHTEN)` | `SDL_SetTextureBlendMode(temporary_tex, SDL_BLENDMODE_ADD)` |
| `cairo_paint(MULTIPLY, alpha 0.3)` for fade | software loop: each pixel `*= 0.7` per frame, written via `SDL_LockTexture` |

### 6.2 The bright drawing spot fade

Algorithmically: at the start of each frame, before any new
drawing, multiply every pixel on `temporary_tex` by 0.7. Then
draw new vectors/characters/points (in normal mode they go on
both surfaces; in fast mode the spot is skipped).

The SDL3 implementation is a small CPU loop over the locked
texture buffer — simple `*= 0.7` per channel, ~1.5M pixels at
1024×780, runs in well under a millisecond on any modern CPU.

`argFast` mode in upstream skips the fade entirely (just clears
the temporary surface). We keep that as a `--fast` flag.

### 6.3 The screen erase ("flash")

`tube_clearPersistent` does **three** things, in this order:

1. Paint the permanent surface with the *background* colour (a very
   dim green: `intensity=0.08, saturation=0.2`). Not pure black —
   the upstream simulates the flood-gun glow. This is the actual
   "everything is wiped" step.
2. Paint the temporary surface with a *bright* colour
   (`BRIGHT_SPOT_INTENSITY/2`, semi-transparent green). This is the
   visible flash.
3. Set `isBrightSpot = 1` so the redraw loop runs continuously
   until the temporary surface fades back to invisible.

The "flash" the user sees is the temporary surface starting bright
and fading over ~150 ms. There's no animation primitive needed —
the existing fade machinery handles it. Important: if we shortcut
and just paint persistent black on erase, we lose the flash. Keep
the three-step recipe.

### 6.4 Vector primitives

| upstream Cairo | SDL3 port |
|---|---|
| `cairo_move_to + cairo_line_to + cairo_stroke` for a line | `SDL_RenderLine` to a render target, OR direct framebuffer writes via Bresenham — see [§7](#7-sdl3-specifics) |
| `cairo_arc + cairo_fill` for the bright-spot circle on `tube_drawPoint` | `SDL_RenderFillRect` of a small box, or a hand-drawn filled circle |
| `cairo_show_text` for characters | bitmap font blit, see [§7](#7-sdl3-specifics) |
| Dashed lines (`cairo_set_dash` from `dashset[]`) | Hand-rolled dash patterning in our line routine |

Most upstream draws happen *to both surfaces* — we keep that
exactly: each tube primitive takes both texture handles and hits
both. The only special case is write-through mode (vectors that
don't persist), which only writes to `temporary_tex`.

---

## 7. SDL3 specifics

### 7.1 Window and texture setup

- Create a window at the default `1024 × 780` (period-correct 4014
  4:3 CRT). The `--TEK1024` / `--square` flag instead uses a full
  `1024 × 1024` 1:1 square canvas — revealing the normally-off-tube
  top band — for compute-art like the APU Mandelbrot; `--TEK780`
  forces the default. The canvas height is a single runtime value
  (`g_tek_h` in `main.c`, `#define`d as `TEK_H`); the window
  geometry, HUD layout, texture sizes, alpha-text home, and hardcopy
  all derive from it, so `tube.c` needs **no change** — it sizes
  itself from the textures it's handed and clips out-of-range plots.
  Resizable; SDL3 logical presentation scales to the window
  (letterbox, aspect-locked).
- Two `SDL_Texture` instances, both `SDL_TEXTUREACCESS_STREAMING`,
  `SDL_PIXELFORMAT_ARGB8888`. Stream-access lets us lock and write
  pixels directly, which is what the fade loop needs.
- An `SDL_Renderer` with vsync enabled (`SDL_SetRenderVSync(ren, 1)`)
  to get a smooth 60Hz redraw — upstream targets 28.5Hz (35ms timer)
  but vsync is fine; the fade math just multiplies by a different
  factor per frame. Keep upstream's *visible* fade duration constant
  (~150 ms) and adjust the per-frame multiplier accordingly.

### 7.2 Line drawing

Two reasonable approaches:

- **(a) `SDL_RenderLine`** drawing into the texture as a render
  target. Antialiased lines aren't built in (SDL3 leaves AA to
  whatever GPU backend is active). For Tek vectors which are
  typically 1px-thin, `SDL_RenderLine` is fine.
- **(b) Hand-coded Bresenham** writing directly to the locked
  texture pixels. More control over dash patterns and colour
  ramps, faster than locking/unlocking per primitive, and works
  uniformly with the fade loop (which already locks the texture).

I lean **(b)**. The texture is locked once per frame for the fade
multiply anyway; doing all vector drawing in the same locked
window is simpler than juggling render targets.

### 7.3 Fonts

Upstream's `cairo_show_text` calls into Pango/FreeType, drawing
arbitrary OpenType glyphs at any size. We have three options for
the SDL3 port, in increasing order of fidelity:

1. **Bundled bitmap font** — ship a fixed-pitch monospace bitmap
   covering ASCII + box-drawing. Easiest. Produces solid characters
   that look right at the upstream's default size, but doesn't
   scale (upstream supports four font sizes via `cairo_set_font_size`).
2. **`SDL3_ttf`** — full TTF rendering. One more DLL to vendor
   (parallel to FluidSynth's drop-in). Scaling works.
3. **Hand-stroke the Tek vector character set** — the original
   4010/4014 had its own ROM character generator; characters are
   short stroke-paths, not pixel glyphs. Most authentic, most work,
   needs a stroke-table.

For v1 I'd go **(1)** — bundle a ~6KB monospace bitmap (e.g., the
classic 8×16 VGA font), expose a single fixed size first. Add the
multi-size support as a later refinement when a `.plt` file
demands it.

### 7.4 Event handling

- `SDL_EVENT_QUIT` → graceful shutdown
- `SDL_EVENT_KEY_DOWN` → translate to a byte and `send()` over the
  TCP socket back to cpmemu. Upstream's key map (control characters,
  arrow keys, Home/PgUp/PgDown for clear) lifts cleanly to SDL3
  scancodes.
- `SDL_EVENT_MOUSE_BUTTON_DOWN` → for v1, ignored. Add when GIN
  mode lands.
- Window resize → recreate textures, recompute scaling.

### 7.5 Build setup

Mirrors `dazzler-display/`:

- `tek-display/build.bat` auto-locates VS via `vswhere`, links
  against `SDL3.lib` from a parallel `SDL3-x.y.z` source extract.
- We can share the same SDL3 install dazzler-display already uses;
  pointing both `build.bat` files at the same `SDL2_DIR` (the
  variable name kept from dazzler-display for continuity).
- `tek-display/build/tek-display.exe` + a copy of `SDL3.dll`
  (which is already there from dazzler-display).

---

## 8. Wire side

### 8.1 cpmemu listens, tek-display connects

Re-using cpmemu's existing `tcp-listen:PORT` SIO_BACKEND. From
[CPMEMU.CNF](cpmemu/CPMEMU.CNF):

```
SIO_BACKEND       = tcp-listen:13770       # for the placeholder SIO
   — or —
SIO2_CHA          = tcp-listen:13770       # for SIO-2 channel A
   — or —
SIO88_CHA         = tcp-listen:13770       # for 88-2SIO channel A
```

Whichever channel the application is wired to writes its bytes
into the listener; tek-display dials in, reads, decodes. We pick
`13770` as the day-one default (well clear of dazzler-display
13750 and sound-player 13751); user can override at config time.

### 8.2 Keyboard echo back

Upstream sends keystrokes to the child process via the same pipe.
For us, the same TCP socket carries keystrokes back to cpmemu —
which means the same SIO channel sees them as input. CP/M sees them
as if they came from a serial terminal; perfect for interactive
sessions. (For pure `.plt` playback, the user never types into the
Tek window, so this path is exercised only when we add interactive
demos.)

### 8.3 Endpoint defaults and config

| Setting | Default | Where set |
|---|---|---|
| TCP port | `13770` | tek-display CLI flag, cpmemu CNF |
| Bind host | `127.0.0.1` | localhost-only by design |
| Reconnect | yes, on tek-display side | matches dazzler-display posture |

cpmemu's `tcp-listen` backend already handles the listen / accept /
reconnect cycle; we don't add anything new there.

---

## 9. The demo program

Drive B: (`plotv1.unpacked`) contains:

- A C program (BDS C, source on disk) that reads a `.plt` file from
  disk and pumps it to the VT100's *aux serial port* via an
  ESC-sequence redirect. The aux port is a feature of real VT100
  terminals: an escape sequence enables a passthrough so subsequent
  bytes go to a printer/auxiliary device rather than the screen.
- Several `.plt` files (Tek 4010 plot files — sequences of escape
  codes + vector commands).

For our setup, we have two paths:

**Path A — modify the C program.** The cleanest: change it to write
directly to whichever serial channel cpmemu has wired to the Tek.
For example, if `SIO2_CHA = tcp-listen:13770` is the Tek wire, the
program writes to ports `02/03` and skips the VT100-aux escape
gymnastics entirely. Tiny change to the program — probably a
single `#define OUT_PORT` swap.

**Path B — passthrough emulation.** Honour the VT100 aux escape in
cpmemu's serial layer: when the application emits the magic
sequence, subsequent bytes get routed to a *different* configured
channel (the Tek wire). More work, more configuration surface, but
no application change.

I lean **A** unless you've got the program targeting multiple
real-hardware terminals where the redirect was the whole point.
We'll read the source once we get to Step 5 and decide concretely.

---

## 10. Open questions

1. **Font handling — bundled bitmap vs `SDL3_ttf`?** I default to
   bundled-bitmap for v1 (simpler, smaller); if a `.plt` file in
   the corpus exercises `cairo_set_font_size` at non-default sizes
   and looks wrong, we add `SDL3_ttf` later. Worth eyeballing one
   of the corpus files before committing.
2. **Vector drawing — `SDL_RenderLine` or hand-coded Bresenham?**
   Slight lean toward Bresenham (everything happens inside one
   locked-texture window), but `SDL_RenderLine` is less code. Could
   prototype both.
3. **`.plt` file format details.** Standard Tek 4014 escape stream,
   but corpus files may include custom extensions. Decoder is
   pulled from rricharz verbatim, so anything rricharz handles, we
   handle. Anything it *doesn't* handle, we discover at Step 5.
4. **Window size / aspect.** Upstream offers four window-size
   modes (default 1024×780, `-fullv` max-vertical, `-full`
   undecorated, ARDS-only 1080×1414). For v1 we ship the default
   and accept resize (with rescaling). Fullscreen later.
   *Update (2026-05-31):* added `--TEK1024` / `--square` — a full
   1024×1024 1:1 square canvas (vs the 4:3 default) that reveals the
   normally-off-tube top band, for compute-art like the APU
   Mandelbrot. `--TEK780` forces the 4:3 default.
5. **APL mode.** ~75 lines of upstream code, drives a fancy
   character-remap table. Defer; revisit only if a real APL demo
   surfaces.
6. **GIN mode.** ~100 lines. Adds mouse handling. Defer; revisit
   when interactive PLOT10 software is in scope.

---

## 11. Implementation order

1. **Step 0 — Read upstream + this design doc.** *Done in this
   commit.*
2. **Step 1 — Scaffold.** Create `tek-display/`, copy SDL3 setup
   pattern from `dazzler-display/`, get an empty SDL3 window
   opening with a black background and a clean event loop. No
   decoder, no networking. Verify build.
3. **Step 2 — Lift the decoder.** Drop `tek4010.c` in verbatim;
   stub `tube.h` with empty / log-only renderer functions; feed
   bytes from a `.plt` file via stdin (temporary harness) so we
   can confirm the decoder's escape parsing works against our
   corpus. No graphics yet, just trace logging.
4. **Step 3 — Storage-tube rendering.** Port `tube.c`'s body
   functions to SDL3 — vector lines, points, characters, the two
   textures, the fade loop, the erase recipe. Drive it from the
   stdin harness; verify visual fidelity against rricharz screen
   captures.
5. **Step 4 — TCP transport.** Replace stdin harness with a TCP
   client. cpmemu side: confirm `tcp-listen` SIO backend works
   with the Tek. Demo: cpmemu runs a minimal CP/M program that
   does `OUT 02, GS-byte` etc., Tek window draws a single line.
6. **Step 5 — Demo.** Mount `plotv1` as B:, look at the C
   program's source, decide A or B for the redirect, run a `.plt`
   file end-to-end. Iterate until a non-trivial plot draws cleanly.
7. **Step 6 — Polish.** README, build script niceties, command-line
   flags (`--port`, `--fast`, `--baud`), gitignore for SDL3 drop-in.

Each step ends at a checkpoint where the user verifies before
moving on, same cadence as the sound-card phase.

---

## 12. References

- Upstream emulator: <https://github.com/rricharz/Tek4010>
  (commit at time of port to be recorded in the first commit)
- TekWiki — 4010, 4014 reference: <https://w140.com/tekwiki/wiki/4010>
- SDL3 docs: <https://wiki.libsdl.org/SDL3/FrontPage>
- Project precedents:
  - `SOUND_CARD.md` — design-doc format.
  - `dazzler-display/` — separate-program SDL3 + TCP-client pattern.
  - cpmemu's `tcp-listen:PORT` SIO_BACKEND — wire layer we re-use.
- Roadmap entry: `PLAN.md` § Phase 6.
- Memory: `roadmap.md`, `arch_principles.md`.

---

*Open for review. Once §4–§8 are settled, implementation order in
§11 is the staged plan. Each step ends at a checkpoint.*
