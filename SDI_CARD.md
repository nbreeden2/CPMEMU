# CPMEMU Cromemco SDI — Design Notes

*Status: COMPLETE - S1-S10 all shipped (card port surface + wall-clock
status; sdi-display SDL3 window; palette + nybble-48K picture;
dirty-region streaming; all four modes - nybble/bit x 12K/48K, up to
754x482; auto-fill "copy left"; dual-resolution; window mode / page
interleaving; snapshot save/restore; packaged into the distribution
with the sdi-demo + cromemco-sdi profiles). The optional **48KTP
dual-port RAM board** (T1-T5, `SDI_48KTP = 0|1|2`) is also shipped -
the 48K frame buffer lives on the board instead of main memory, so 48K
modes coexist with CP/M; see section 6a. Drafted from the
"Cromemco SDI Graphics Interface" manual at
`D:\VisualStudio\CPMEMU\Cromemco\manual\Cromemco SDI Graphics Interface Manual.pdf`
(re-extract the OCR text with `pdftotext` if rebuilding context).*

The Cromemco **SDI (Standard Display Interface)** is a two-board
S-100 video card that produces an RGB color picture from a
DMA-accessed frame buffer in main memory. It's the colour-graphics
sibling to the Dazzler at a much higher tier — proper resolution,
configurable 16-colour palette, two-page windowing, dual-resolution
regions, and an auto-fill mode that hardware-accelerates rectangular
fills.

Adding SDI gets cpmemu running the Cromemco colour graphics corpus
(early Cromemco demos, scientific visualisation, period games that
used SDI rather than the simpler Dazzler).

---

## Contents

1. [Goals](#1-goals)
2. [Non-goals](#2-non-goals)
3. [Hardware overview](#3-hardware-overview)
4. [Resolution / mode matrix](#4-resolution--mode-matrix)
5. [Port map](#5-port-map)
6. [Frame buffer layout](#6-frame-buffer-layout)
6a. [48KTP dual-port RAM board](#6a-48ktp-dual-port-ram-board-implemented)
7. [Colour mapping RAM](#7-colour-mapping-ram)
8. [Implementation strategy](#8-implementation-strategy)
9. [Integration with cpmemu](#9-integration-with-cpmemu)
10. [Display process design](#10-display-process-design)
11. [Open questions](#11-open-questions)
12. [Implementation order](#12-implementation-order)
13. [References](#13-references)

---

## 1. Goals

- **Behavior-compatible with the real SDI at the port level.** Any
  CP/M/CDOS software that talks to ports 80h-83h should drive an
  on-screen image identical to what the physical card would
  produce, modulo NTSC analog quirks (we draw to a host window,
  not an RGB monitor).
- **No clean-room reverse engineering needed.** The 1981 Cromemco
  manual is permissively redistributable (sold for $20 by
  Cromemco; widely scanned in the retro community). Implementation
  works from the documented port surface and frame buffer layout.
- **Drop-in CNF.** `SDI = on` + an optional `SDI_HOST` /
  `SDI_PORT_TCP` for the display process; the bus-side card
  registers and starts DMA-watching memory.
- **External display process, native Windows.** Mirror the
  established `dazzler-display` / `tek-display` /
  `sound-player` pattern: a separate SDL3 binary in
  `sdi-display/build/` that connects over TCP and renders. No
  in-process display window.

## 2. Non-goals

- **Not bit-exact NTSC.** Real SDI synthesizes an NTSC broadcast
  signal with documented sync timing (15.734 kHz horizontal,
  59.94 Hz vertical). We don't model the analog encoder; the
  picture is rendered to the host window directly. Software that
  polls the SDI status port for `VG`/`VS`/`HG` scan timing still
  gets sensible values (see Section 5).
- **Not cycle-accurate DMA contention.** Real SDI shares the
  S-100 bus with the CPU and steals cycles. The manual's
  Section 2.4 explicitly discusses CPU-efficiency knobs (`D` and
  `R` control bits) to reduce contention. Our DMA is free; the
  control bits are honoured for behaviour (`D` reduces effective
  vertical resolution, `R` reduces vertical range), but the CPU
  side never stalls.
- **No light-pen / external sync.** The connector pinout includes
  TTL outputs (3-Bit Composite Sync, etc.) for downstream gear.
  These are physical-layer features with no software-visible
  behaviour; nothing to emulate.

---

## 3. Hardware overview

The SDI is two S-100 boards:

- **DMA board** — generates the DMA address sequence to walk the
  frame buffer, decodes the mode-control bits from port 82h/83h,
  and produces the sync-pulse train.
- **Video board** — receives the DMA data stream, looks up
  pixel values through the 16-entry Colour Mapping RAM, and
  drives the analog RGB outputs through a DAC.

The two boards are wired together via a ribbon cable (connectors
J-2 on the DMA board and J-4 on the video board). For our
purposes the partition doesn't matter — both boards together
present a single s100 card with four I/O ports and a memory
range it reads (no memory writes from the card side).

Optional companion: one or two **48KTP** ("48K Two-Port") memory
boards. These give the SDI a dedicated bus to read the frame
buffer from without contending with the CPU. **Implemented** -
see section 6a. `SDI_48KTP = 0` (default) keeps the original
behaviour (SDI DMAs the frame buffer from main memory); `1` or `2`
gives the SDI its own 48K dual-port page(s), banked into
`4000-FFFF` on the one-hot port 40h, so a 48K picture no longer
occupies the CPU's own RAM.

---

## 4. Resolution / mode matrix

Four modes, picked by the size bit (`S` on port 82h: 12K vs 48K
buffer) and the mapping bit (`F` on port 82h: bit-mapped vs
nybble-mapped):

| Mode             | Buffer | Image-area bytes | Resolution (HxV) | Colours per pixel        |
|------------------|--------|------------------|------------------|--------------------------|
| Nybble 12K       | 12 KB  | 12 288 - 256     | 189 x 121        | 16 (4 bpp)               |
| Nybble 48K       | 48 KB  | 49 152 - 768     | 378 x 241        | 16 (4 bpp)               |
| Bit 12K          | 12 KB  | 12 288 - 256     | 378 x 241        | 2 (1 bpp, key code opt.) |
| Bit 48K          | 48 KB  | 49 152 - 768     | 754 x 482        | 2 (1 bpp, key code opt.) |

The "minus 256/768" accounts for the control-area overhead at
the top of the buffer (used by window mode and dual-resolution
mode; see manual Section 2.6/2.7 for the exact byte layout — a
fixed strip at the start of the buffer).

Base addresses:
- **12K modes:** base = `0000`, `4000`, `8000`, or `C000` (selected
  by `B` and `A` on port 82h - bits A15 and A14 of the start address).
- **48K modes:** base = `4000` mandatory. The buffer fills
  `4000-FFFF` and overlaps the high 48K of memory.

Programs requiring a 48K image therefore *cannot* coexist with
anything in 4000-FFFF that isn't also the picture - **unless a
48KTP board is fitted** (section 6a), which moves the picture out
of main memory and frees `4000-FFFF` for CP/M + the program.

---

## 5. Port map

| Port | Direction | Function                                 |
|------|-----------|------------------------------------------|
| 80h  | OUT       | Colour Map data byte 1 (red + code)      |
| 81h  | OUT       | Colour Map data byte 2 (blue + green)    |
| 82h  | OUT       | Control register (E, S, D, R, C, F, B, A)|
| 82h  | IN        | Status: scan timing (VG, VS, HG, ODD)    |
| 83h  | OUT       | TP, PI, IN, AF (bank/page/window/fill)   |

### Port 82h OUT — control register

Bit layout (MSB first per the manual's diagram):

```
 D7 D6 D5 D4 D3 D2 D1 D0
  E  S  D  R  C  F  B  A
```

- **`E`** (D7) — DMA enable. `0` = display off (monitor blank).
  Effective on/off switch for the card.
- **`S`** (D6) — Size. `0` = 12K mode, `1` = 48K mode. **Must
  match the connected RAM type** (a 48K image can't be stored in
  a 64KZ board, and a 12K image can't be stored in a 48KTP board).
  For emulation we just read whatever is at the right address.
- **`D`** (D5) — `1` halves the effective vertical resolution by
  duplicating each scanline pair (CPU-efficiency feature in 48K
  mode). Visible in image quality, not in addressing.
- **`R`** (D4) — `1` reduces vertical picture range to 75% of
  normal (the bottom 25% goes black). Another CPU-efficiency
  knob.
- **`C`** (D3) — Key-code enable. Bit-mapped mode only. `0` = a `0`
  pixel maps to Colour Map slot 0. `1` = a `0` pixel maps to
  Colour Map slot 1 (lets two consecutive entries serve as
  the on/off colours).
- **`F`** (D2) — Format. `0` = nybble-mapped (4 bpp), `1` =
  bit-mapped (1 bpp). When `1`, the control-area bits in the
  buffer also select per-region bit-vs-nybble (dual resolution).
- **`B`** (D1) — Address bit A15 of the 12K base address.
  Ignored in 48K mode.
- **`A`** (D0) — Address bit A14 of the 12K base address.
  Ignored in 48K mode.

### Port 82h IN — status register

```
 D7 D6 D5 D4 D3 D2 D1 D0
  ?  ?  ?  ? ODD HG VS VG
```

- **`VG`** — Vertical scan gate. `1` during the visible vertical
  extent. 59.94 Hz toggle.
- **`VS`** — Vertical blank indicator. Brief `1` pulse at the
  start of the vertical blanking interval. Used to time
  colour-map updates without tearing.
- **`HG`** — Horizontal scan gate. `1` during visible horizontal
  extent. 15.734 kHz toggle.
- **`ODD`** — `1` during the first field of each interlaced
  frame.
- Upper four bits are documented as "FUTURE USE" — read as 0.

For emulation: drive these from a wall-clock timer in the card's
tick hook. Software that polls VS to time palette updates should
see VS go true ~60 times per second.

### Port 83h OUT — secondary control

```
 D7 D6 D5 D4 D3 D2 D1 D0
  ?  ?  ?  ?  AF IN PI TP
```

- **`TP`** (D0) — Two-Port enable. `1` = DMA from a Two-Port RAM
  board, `0` = DMA from main memory. We initially honour this
  by always reading from main memory regardless.
- **`PI`** (D1) — Page select within Two-Port. Ignored when TP=0.
- **`IN`** (D2) — Interleave / window mode. `1` enables two-page
  windowing using the control area to pick per-region which
  48K buffer to draw from.
- **`AF`** (D3) — Auto-fill mode. Hardware acceleration for
  rectangular fills (manual Section 2.8). Probably implementable
  as a memory-write hook in our card that mirrors writes to the
  target rectangle in the frame buffer.
- Upper four bits: documented as unused/reserved.

### Ports 80h / 81h OUT — Colour Map load

Each Mapping RAM slot holds a 12-bit colour (4 bits each for R,
G, B). Loading a slot is a two-byte sequence — **always 80h then
81h**:

```
80h:  RRRR CCCC      (red intensity, slot code)
81h:  BBBB GGGG      (blue, green intensity)
```

The slot code in the low nybble of the 80h byte selects which
of the 16 Mapping RAM slots gets updated. Internally there's a
2-byte FIFO; the second byte's write commits the colour to that
slot.

Per the manual:
1. Only change the Colour Map during vertical blank (poll VS on
   port 82h IN). Updating mid-frame causes visible tearing.
2. Always write 80h before 81h. The card pairs the two writes
   by order, not by re-reading the slot code.

In bit-mapped mode only slots 0 and `F` (15) are used (or, with
the `C` bit on port 82h, slots 1 and `F`). Loading the other
slots is harmless.

---

## 6. Frame buffer layout

The buffer is split into two regions:

- **Control area** — fixed-size strip at the top of the buffer.
  Bits don't drive pixels directly; they pick per-region
  bit-vs-nybble and per-region page (in windowing mode). Used by
  the `C`/`F` (dual resolution) and `IN`/`PI` (windowing)
  features.
  - 12K modes: 256 bytes (`0000-00FF` relative to base)
  - 48K modes: 768 bytes (`0000-02FF` relative to base)
- **Image area** — rest of the buffer. One bit (bit-mapped) or one
  nybble (nybble-mapped) per pixel.

In nybble-mapped 48K mode, the picture is 378 wide x 241 tall =
~91 098 pixels. At 4 bpp that's ~45 549 bytes. Allowing for the
768-byte control area and stride padding, the buffer fills the
48 KB from `4000-FFFF`.

In bit-mapped 48K ("high resolution"), the same buffer carries
754 x 482 ≈ 363 428 pixels at 1 bpp ≈ 45 429 bytes — same
arithmetic, finer pixels.

For emulation, the per-pixel address arithmetic is the part most
worth porting cleanly from the manual's diagrams. The Image Area
diagrams in Section 2.1 (manual pages 16-17) show the exact byte
order; if those don't survive OCR cleanly, re-extract from the
PDF or hand-translate from the original.

---

## 6a. 48KTP dual-port RAM board (implemented)

On real hardware the SDI DMAs its frame buffer straight out of main
memory, stealing bus cycles - up to ~92% of them in a 48K mode, which
would crawl the CPU to a halt. Worse for CP/M, a 48K picture *is* the
memory at `4000-FFFF`, leaving no room for the OS + a program. Cromemco
sold the **48KTP** ("48K Two-Port") board to fix both: 48K of dual-port
DRAM with two independent ports - the S-100 side (CPU access) and a
50-pin cable straight to the SDI (video read). The SDI scans the picture
over the cable, off the S-100 bus, so the CPU runs full speed and its
own `4000-FFFF` is free for CP/M.

**Config.** `SDI_48KTP = 0 | 1 | 2` (default 0). `0` = no board, the SDI
DMAs main memory (original behaviour). `1`/`2` = that many 48K pages:
page 0 = bank 5, page 1 = bank 6.

**Banking.** The board is banked into `4000-FFFF` by the one-hot bank
port **40h** (same port the CP/M-3 MMU and Cromemco banking use, so the
48KTP is only claimed when neither of those is enabled - the CP/M 2.2 +
SDI case):

| OUT 40h | Bank | Effect on `4000-FFFF` |
|---------|------|------------------------|
| `20h`   | 5    | page 0 vram banked in (CPU reads/writes hit the board) |
| `40h`   | 6    | page 1 vram banked in |
| other (e.g. `01h`) | 0 | main memory (the CPU's own RAM) |

The low 16K (`0000-3FFF`) is **always main memory** in every bank -
that's where the bank-switch + draw code lives (it must stay mapped while
it flips `4000-FFFF`). In cpmemu this is a global `g_48ktp_page` pointer
that `mem_read`/`mem_write` consult: non-NULL routes `4000-FFFF` to the
banked page, NULL falls through to normal memory.

**TP selects the video source.** The **TP** bit (port 83h D0) is what
tells the SDI to read the 48KTP over the cable instead of DMAing main
memory: `TP=1` = scan the 48KTP, `TP=0` = DMA main memory (the pre-48KTP
path). This is critical: a program that draws in main memory with `TP=0`
(any 12K program, or anything written before the 48KTP existed) still
displays correctly **even with 48KTP boards fitted** - the boards are
inert until a program sets `TP=1`. So a 48KTP-aware program must both
bank a page in on port 40h (to write it) *and* set `TP=1` (so the SDI
scans it). In cpmemu, `TP=0` falls through to the normal main-memory
streaming path; only `TP=1` sources the frame from vram.

**Display page vs write page.** When scanning (`TP=1`), the SDI shows the
page picked by the **PI** bit (port 83h D1) - the *display* page - which
is independent of whichever page the CPU banked in on port 40h - the
*write* page. That separation is the whole point: a program draws the
back page while the front page is shown, then flips PI to swap
(double-buffering). With `IN` (port 83h D2) set, the two pages composite
via page 0's control area (window mode), exactly as without a 48KTP - the
pages are just sourced from the board now.

**Streaming.** A CPU write to banked vram goes straight to the page
buffer and bypasses the normal region dirty-tracking, so a global
`g_48ktp_dirty` flag (set in the write path, cleared by the card tick)
plus a PI-flip check decide *when* a push happens: a static screen
streams nothing after the first frame, a changing one at the frame
cadence.

*What* gets pushed is decided by a diff, not by those flags. The card
keeps a shadow of the bytes the display was last sent and, on each
flush, compares the current source against it - main memory, 48KTP page
0, or page 1 - emitting only the runs that differ, batched into a single
write. Comparing the destination rather than tracking writes to the
source is what makes double-buffering cheap: a game rewrites its whole
back page every frame, so any write-tracking scheme flags everything
dirty and still ships 48K on each flip, whereas a diff against what the
display already holds yields just the moving sprite. It also covers the
two cases write-tracking cannot see at all - Cromemco-banked writes, and
direct 48KTP vram writes.

Measured effect on a Tetris-like workload (64 bytes changed per frame,
48KTP): 1024.5 KB/s -> 1.8 KB/s. A page flip between two frames that
share a background costs the differing bytes only. See
`_bench_work/results.md` for the full before/after, and
`_bench_work/verify_live.py` for the correctness proof (the display's
image is compared byte-for-byte against the emulator's framebuffer).

**With Cromemco banking (CDOS, Cromix).** Port 40h is shared by design:
on a real Cromemco system every bank-switched memory board listens to
`OUT 40h`. The bus broadcasts the write to both the bank-select card and
the 48KTP, and a banked-in 48KTP page covers 4000-FFFF. `IN 40h` returns
the bank card's value, because the SDI reads FF there and the bus
wire-ANDs. `MON> CARDS` lists the port as `shared 40: ... [by design]`.
Proof: `cpmemu\tests\boot\bus_check.py` (CDOS + SDI + two 48KTP boards).

**With the Z80pack MMU (CP/M 3).** This combination runs, but the binary
MMU is not part of the Cromemco bank-select group, so cpmemu warns
`bus: port 40 decoded by Cromemco SDI and Z80pack MMU` at startup.

See `tests/sdi/sdi48ktp.py` for the CP/M 2.2 coexistence proof (result
byte `2000` = `A5`).

---

## 7. Colour mapping RAM

16 slots, each 12 bits (RGB444). Total state: 24 bytes. Loaded
via the two-write protocol on ports 80h/81h (see Section 5).
Read from on every pixel during DMA — slot index = image-area
pixel value.

For the host renderer, RGB444 is exactly what most modern
graphics APIs want as an indexed palette. Expand to RGB888 on
the display side (each 4-bit channel mapped to 0/17/34/.../255 or
linearly scaled).

---

## 8. Implementation strategy

**Clean-room from manual** — no Z80pack vendor path. Upstream
Z80pack ships `imsai-vio` and `proctec-vdm` video cards but no
Cromemco SDI. We're on our own. This differs from the TU-ART,
APU, and 16FDC which were drop-in vendored.

Three parts to build:

1. **`cromemco_sdi.c`** — the bus-side S-100 card. Owns the
   port surface (80h-83h), the Colour Mapping RAM (24 bytes),
   and the control state (current mode, base address, autofill
   target). On `tick`, samples wall-clock to update VG/VS/HG/ODD
   status bits and emits frame data over TCP.

2. **`sdi-display/`** — separate native Windows binary, sibling
   to `dazzler-display/`, `tek-display/`, `sound-player/`. SDL3
   + DirectX/OpenGL renderer. Receives frame data over TCP,
   draws to an on-screen window. Owns the upscaling decision
   (the SDI's native resolution is small by modern standards;
   2x/3x nearest-neighbour upscale is appropriate for the
   pixelated look).

3. **Wire protocol** — TCP, default port `13752` (one above
   `sound-player` which has 13751, one above `tek-display`
   which has 13770). Framed messages: palette update, frame
   buffer chunk, mode change. See Section 10 for the protocol
   sketch.

---

## 9. Integration with cpmemu

### CNF keys

```
SDI            = on               # default off
SDI_HOST       = 127.0.0.1        # display-side TCP host
SDI_PORT_TCP   = 13752            # display-side TCP port
SDI_48KTP      = 0                # 48KTP dual-port RAM boards: 0, 1, or 2
```

Same shape as `SOUND_PORT_TCP` / `DAZZLER_HOST`. `SDI_48KTP` adds the
dual-port RAM board(s) - see section 6a; default 0 keeps the SDI
DMAing the frame buffer from main memory.

### `s100_card_t` registration

- Ports claimed: `0x80, 0x81, 0x82, 0x83` - plus `0x40` when
  `SDI_48KTP > 0` (the 48KTP bank select), registered with
  `s100_register_shared(..., "cromemco-bank")` so it can share the port
  with Cromemco banking. None of the current cards (DAZZLER, SIO-2,
  etc.) use 80-83h.
- `reset` zeroes the control register (E=0 → display off),
  clears the Mapping RAM, clears autofill state.
- `tick` (called ~1 ms cadence from the run loop) updates
  status-register fields based on wall clock, kicks the TCP
  display.
- `serialize`/`deserialize` for snapshot — palette + control
  state. The frame buffer itself lives in g_mem and is captured
  by the existing RAM snapshot.

### Frame-buffer access

Two approaches:

(a) **Periodic full-buffer push.** On `tick`, copy the entire
image area (12K or 48K) over TCP at ~30 fps. Simple, but moves
~1.5 MB/s of network traffic for the 48K mode and re-pushes
unchanged data.

(b) **Memory-write watcher.** Register the frame-buffer range
with the existing `s100_register(... mem_base, mem_size)` watcher
that DCDD/MMU already use. Each CPU write to the buffer fires
`mem_write` on the SDI card; the card queues a dirty span and
the next tick emits only the changed regions.

Recommend (b) for performance; (a) as a simpler first cut to
validate the rendering side. The `mem_base`/`mem_size` to
register depends on the configured base + size — for 48K mode
register `0x4000`/`0xC000`; for 12K modes register the appropriate
window based on B+A bits at port 82h's last write.

### Reset / mode change races

Software toggles modes at runtime. When the `S` or `F` bit at
port 82h changes, the resolution and bytes-per-pixel change.
Send a "mode change" message to the display process and let it
re-render from the next memory snapshot. No need to be clever
about partial frames.

---

## 10. Display process design

Sibling to `dazzler-display/`, `tek-display/`, `sound-player/`.
Same layout:

```
sdi-display/
  src/                 (C or C++, SDL3-based)
  build/               (sdi-display.exe binary)
  install.bat          (copies the build artifact)
  README.md
```

### Wire protocol (implemented in S2)

Little-endian, length-prefixed messages, card -> display. Every
message is a 4-byte header — `u8 magic 'S'`, `u8 cmd`, `u16 len`
(payload length) — followed by `len` payload bytes:

| Cmd | Name    | Payload                                       | Phase |
|-----|---------|-----------------------------------------------|-------|
| 01  | RESET   | (none)                                        | S2    |
| 02  | MODE    | `u8 ctrl` (82h), `u8 ctrl2` (83h)             | S2    |
| 03  | PALETTE | 48 bytes: 16 x `[r,g,b]` nybbles (0-15 each)  | S3    |
| 04  | FRAME   | `u16 offset`, then page-0 frame bytes         | S3    |
| 05  | FRAME1  | `u16 offset`, then page-1 frame bytes (window)| S8    |

Display process keeps a local copy of palette + frame buffer.
On FRAME, splices in the new bytes at the given offset and
schedules a redraw. On MODE, may need to re-layout the buffer.

Notes on the sketch vs. the shipped protocol: a magic byte was
added for stream resync; the palette is sent as 48 plain bytes
(three nybble values per slot) rather than bit-packed 24 — trivial
to parse, and we own both ends; and there is **no STATUS message**
— the card generates scan timing locally for port 82h reads (S1),
so the display never has to reply.

### Rendering

Pixels per buffer byte depends on mode:

- Nybble-mapped: 2 pixels per byte (upper nybble = left pixel).
- Bit-mapped: 8 pixels per byte (MSB = leftmost pixel).

Mode change at runtime → recompute stride and pixel count.

Window upscale: render to native (e.g. 378x241) then blit
2x or 3x to the SDL window for visibility. Keep nearest-neighbour
filtering — the SDI's whole aesthetic is sharp blocky pixels.

---

## 11. Open questions

1. **Auto-fill mode (AF on port 83h).** Manual Section 2.8
   describes hardware-accelerated rectangle fill. Need to read
   that section closely to spec the exact memory-write semantics.
   Is it a one-shot ("fill this rectangle, then resume normal
   DMA"), or a persistent overlay? Sketch from the example
   programs.

2. **Control-area decoding.** When `F=1` on port 82h
   (bit-mapped mode), the control area bits select per-region
   bit-vs-nybble. The diagram in the manual (Section 2.6) shows
   how a 8x12-cell grid maps to screen regions. Worth working
   through with a known image (Example 4 "Dual Resolution" in
   the manual demonstrates this).

3. **Window mode (IN on port 83h).** Two 48K buffers, control
   area picks per-region which buffer feeds which screen
   region. Probably the trickiest feature to get right; might
   be reasonable to stub initially and revisit when we find
   software that exercises it.

4. **Status register polling cost.** RDOS-era graphics demos
   may sit in a tight `IN 82h` loop waiting for VS. With our
   no-cycle-cost CPU, that loop is very fast and the wall-clock
   advances slowly relative to CPU cycles. Make sure the timer
   we drive VS from is robust to that — base it on
   QueryPerformanceCounter, not on a CPU-cycle counter.

5. **Does any real software exist that we can boot to test?**
   RESOLVED (2026-07-11): no SDI-targeted disk image has
   surfaced in any archive. Verification therefore uses
   **hand-written M80 test programs** built with CPMEMUTK and
   run on Cromemco CP/M 2.2, based on the manual's Examples
   1-6. See §14 for the full test-code plan.

6. **Source of pixel-aspect-ratio truth.** 378x241 on an NTSC
   monitor has a specific pixel aspect ratio (not 1:1).
   Display process should pick: faithful (stretch) or square
   pixels (rectangular window). Probably configurable via the
   display-side cnf.

---

## 12. Implementation order

Modeled after the C1-C5 Cromemco progression:

| Phase | Scope                                                              | Verification |
|-------|--------------------------------------------------------------------|--------------|
| S1    | s100 card surface (ports 80-83). Stub display. Status bits cycle.  | `MON> CARD` lists SDI. Status bits flip at 60 Hz when polled. |
| S2    | sdi-display skeleton — SDL3 window, TCP connect, BLACK fill.       | `cpmemu` start → window appears + connects, draws black. |
| S3    | Palette + nybble-mapped 48K mode. Full-buffer push on tick.        | Hand-loaded palette + image area → recognisable image on screen. |
| S4    | Memory-write watcher for dirty-region streaming.                   | Bandwidth measurably lower; no visible lag. |
| S5    | Bit-mapped modes (12K and 48K high-resolution).                    | Hi-res text-style demo renders. |
| S6    | Auto-fill mode.                                                    | Manual's Example 4 / 5 program reproduces correct rectangular fills. |
| S7    | Dual-resolution control area.                                      | Manual's Example 4 dual-res image renders correctly. |
| S8    | Window mode (`IN` on port 83h).                                    | Two-buffer window scene renders; manual's Example 5/6. |
| S9    | Snapshot serialize/deserialize. CFDC profile gets SDI added.       | Save/restore preserves palette + display state. |
| S10   | `cromemco-sdi.cnf` profile + our M80 test-program suite (§14).     | End-to-end: launch profile, run each SDITEST, expected picture. |

S1-S4 is the meaningful first delivery (you have a colour display
that period code can drive). S5-S8 fills in the corners. S9-S10 is
polish.

---

## 13. References

- **Primary spec:** `D:\VisualStudio\CPMEMU\Cromemco\manual\Cromemco
  SDI Graphics Interface Manual.pdf` (OCR'd, filed in the asset
  tree). Run through `pdftotext` for searchable text; diagrams and
  waveforms need the PDF reader. The programmer's guide (chapter 2)
  is the implementation source of truth; chapter 3 (external
  connections) and chapter 4 (switches) are physical-layer details
  we mostly ignore. Chapter 2 carries worked **Examples 1-6**
  (colour map, high-res, dual-res, window, window+high-res) that
  double as ready-made test-program references (see §14).
- **Existing display-process precedents in this repo:**
  - [`TEK_DISPLAY.md`](TEK_DISPLAY.md) — design notes for an
    external SDL3 display process. Same architectural shape
    proposed here.
  - [`SOUND_CARD.md`](SOUND_CARD.md) — concrete TCP wire
    protocol with framed messages, drop-and-reconnect handling,
    versioning. Good reference for the SDI wire protocol.
  - [`dazzler-display/`](dazzler-display/) — the already-shipped
    Cromemco-graphics-card external display. SDI is "Dazzler
    but better" — same pattern, bigger surface.
- **Cromemco asset folder:** `D:\VisualStudio\CPMEMU\Cromemco\`.
  Holds CDOS / CP/M / RDOS disks + `manual\` (the OCR'd SDI
  manual). No SDI demo software exists in any archive; we write
  our own test corpus (§14).
- **Related project-memory notes:**
  - `[[project-cromemco-imsai-cards]]` — Cromemco roadmap;
    SDI now listed as a separate "graphics-track" item.
  - `[[arch-principles]]` — separate-process display pattern,
    period-correct user-responsibility stance.

---

## 14. Test-code plan (write-our-own)

No period SDI software survived, so the verification corpus is
**hand-written M80 test programs** built with CPMEMUTK and run on
Cromemco CP/M 2.2 with the SDI card enabled. The manual's Chapter 2
Examples 1-6 are the reference — they're short and exercise every
feature — so each test program is essentially "Example N, ported to
M80 and pointed at our port addresses."

### Harness

- **Profile `cromemco-sdi.cnf`** — Cromemco CP/M 2.2 (`cpm22` on
  CFDC drive A) + `SDI = on` + launches the `sdi-display` window.
  Clone of `cromemco.cnf` with the SDI keys added.
- **Build:** each `SDI*.MAC` assembles + links via CPMEMUTK into a
  `.COM`, dropped onto a scratch CFDC disk (or PUT via CPMEMUTK's
  `.PUT`). Run from `A>`; watch the `sdi-display` window.
- **8.3 names, first-6 significant** — keep the `SDI` prefix + a
  short suffix (`SDIBARS`, `SDIHIRE`, `SDIFILL`, `SDIDUAL`,
  `SDIWIN`) so no two collide on the first six chars.

### Programs, mapped to the S-phases

| Program      | Proves (phase) | What it does |
|--------------|----------------|--------------|
| `SDISTAT`    | S1 | Loop `IN 82h`, print the status byte in hex. Confirms the card answers and VG/VS/HG/ODD bits cycle at wall-clock rate. Runnable even before any pixels render (also checkable at `MON>` level). |
| `SDIBARS`    | S3 | Example 1 (colour map) + fill the 48K nybble buffer with 16 vertical colour bars. The "hello world" — first real picture. |
| `SDIGRAD`    | S3/S4 | Animate the palette / rewrite the buffer each frame; confirms dirty-region streaming keeps up with no lag. |
| `SDIHIRE`    | S5 | Example 2 (high resolution) — bit-mapped 48K, draw a checkerboard + a box outline. |
| `SDIFILL`    | S6 | Auto-fill: set left-edge colours, write 0-nybbles, confirm the "repeat pixel to the left" fill renders as solid bands. |
| `SDIDUAL`    | S7 | Example 4 (dual resolution) — control area splits the screen into hi/lo-res regions. |
| `SDIWIN`     | S8 | Examples 5/6 (window mode) — two 48K buffers, control area windows each into a screen region. |

`SDISTAT` + `SDIBARS` are the two that matter first: together they
prove the port surface, the colour map, the frame push, and the
display window end-to-end (S1-S3). The rest fill in the corners in
step with S5-S8.

### Notes

- Colour-bar / checkerboard patterns are chosen because they're
  trivially eyeball-verifiable — a wrong nybble/bit decode or a
  swapped base-address bit shows up instantly as garbled bars.
- Where the manual gives byte-exact port sequences (the Example
  listings do), copy them verbatim first, then parameterise. That
  keeps the first render honest to the hardware before we start
  trusting our own understanding of the control bits.
- These `.MAC` sources live under `cpmemu/tests/sdi/` alongside a
  short `README.md`, same shape as `tests/wdi-selftest/`.
