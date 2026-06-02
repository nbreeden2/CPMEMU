# MANDEL - Mandelbrot set on a Tektronix 4010, computed on the Am9511 APU

A CP/M demo for CPMEMU that iterates the Mandelbrot map `z = z^2 + c`
entirely on the **Am9511A** arithmetic processor (the S-100 hardware FPU)
and plots the result on the **Tektronix 4010** storage-tube display
(`tek-display`) running in 1024x1024 square mode.

The Z80 never does floating point itself - it only shuttles 4-byte
operands to/from the chip's byte stack and issues opcodes. Pixels that
stay bounded for the whole iteration limit are plotted as a solid
**in-set silhouette** (the classic cardioid + bulb); escaped pixels are
left dark.

```
   Z80  --push/pop floats-->  Am9511 APU      (ports A2/A3)
    |                          z = z^2 + c
    |  in-set runs -> filled Tek vectors
    v
   SIO-2 chB (ports 04/05)  --TCP-->  tek-display --TEK1024
```

## Files

| File | Purpose |
|---|---|
| `MANDEL.MAC` | Z80 source (Microsoft M80 `.Z80` / L80). The whole demo. |
| `mandel.cnf` | cpmemu profile: APU on + SIO-2 chB wired to the Tek. Deployed to `D:\CPMEMU\profiles\`. |
| `MANDEL.BAT` | One-shot scenario launcher (fdcserver + tek-display + cpmemu). Deployed to `D:\CPMEMU\`. |

## Build (on CP/M, with M80/L80)

```
M80 =MANDEL              ; assemble  MANDEL.MAC -> MANDEL.REL
L80 MANDEL,MANDEL/N/E    ; link      MANDEL.REL -> MANDEL.COM
```

Source files for M80 must be CP/M text (CR/LF + Ctrl-Z EOF); use
`CPMFMT.PY` on the repo host before copying onto a disk image.

> **Toolchain gotcha (cost me a long detour):** the `M80.COM` that was
> first on the mandel disk was a **corrupt 20224-byte build of MACRO-80
> 3.44** whose macro handling is broken - *any* `MACRO`/`ENDM`, even a
> trivial no-arg one, fails with an `A` (argument) / `Q` error and the
> body assembles inline. Its embedded strings still say "MACRO-80 3.44",
> so it looks genuine. The good build is **20096 bytes** (the one on
> breakout / hd-sutil / music / etc.). If macros mysteriously won't
> assemble, check `M80.COM`'s size first.

## Run

From `D:\CPMEMU\`:

```
MANDEL.BAT
```

That starts `fdcserver` (disk I/O), `tek-display.exe --connect --TEK1024`
(the storage tube), and `cpmemu --profile mandel` (APU on, chB -> Tek).
In the cpmemu console window, at the Memon ROM `>` prompt:

```
>BO          (boot CP/M)
A>B:
B>MANDEL                                       full set, 256x256 (default)
B>MANDEL /1024                                 full set, 1024x1024
B>MANDEL /512 /P1=-0.745,0.113 /P2=-0.735,0.123  that box at 512x512
```

Command-line switches (parsed from the CP/M command tail):

- **`/128` `/256` `/512` `/1024`** — render resolution (default `/256`).
  256 is responsive; 1024 is crisp but the compute-bound interior is slow.
- **`/P1=re,im` `/P2=re,im`** — two corners as **complex (math) coordinates**
  — exactly the `re,im` decimals the `Position N set at ...` report prints
  (e.g. `-0.743640,0.131825`). Given both, the demo jumps straight to that
  box instead of the full view, so you can explore at 256 and re-render a
  found region at 1024. Because the coordinates are absolute complex values
  (not screen pixels), they reproduce a region found by **any depth of
  zoom** — copy the two reported corners verbatim. Corner order / direction
  don't matter; without them you get the full Mandelbrot.
- **`/PORT=NN`** — Tek serial port, `NN` in **hex** (default `04`). The
  status/control port is `NN+1`. Defaults to `04`/`05` (Z80pack SIO-2
  card 1 channel B, which `mandel.cnf` wires to tek-display). For a real
  machine on a different channel use e.g. `/PORT=22` (card 2 chA → 22/23).
  Implemented with the Z80 `OUT (C)`/`IN (C)` form so the port is runtime.
- **`/INIT`** — program the 8251 USART on the Tek channel before plotting
  (`00 00 00 40 4E 37` → reset, mode 8N1 ×16, TxEN|RxEN|DTR|RTS). Needed on
  **real hardware** if CP/M didn't initialize that channel; baud is strapped
  on the card. No-op against cpmemu (it ignores 8251 control writes).

So a real-hardware run on a card-2 port might be:
`MANDEL /1024 /PORT=22 /INIT`

The console shows one `.` per row; the Tek window fills in the set, then it
enters the interactive zoom loop (below). `MANDEL` runs until you press `X`.

Equivalent manual launch:

```
start /d disks fdcserver
start tek-display.exe --connect --TEK1024
start cpmemu --profile mandel
```

The demo requires the **APU** (it spins in the APU busy-wait if there's
no chip) and a **connected Tek** (it spins in the chB TxRDY wait until
`tek-display` dials in). `CPU_SPEED = 0` (unlimited) in `mandel.cnf`
keeps the 128x128 run snappy.

## Interactive zoom (GIN)

After each render the demo enters the Tek **GIN** (graphic-input) mode,
prints `Zoom: Nx` (magnification vs the full view), and prompts:

```
Click two corners to zoom; right-click resets, X exits.
```

- **Left-click two opposite corners** of a box (any corners, any
  direction — the math uses absolute differences + the box centre) to
  zoom into that region. Each click echoes `Position N set at re,im` — the
  **complex (math) coordinates** of that point (a bell rings too). Copy
  both lines into `/P1=re,im /P2=re,im` to re-render the exact region at
  another resolution; because they're absolute complex values they survive
  any depth of zoom.
- **Right-click** resets to the full set.
- **Press `X`** (crosshair up) to exit back to CP/M.

A crosshair follows the mouse while GIN is active. The host reads the
click back over **SIO-2 channel B** — the same wire it plots to: `TKIN`
polls RxRDY (status bit 1, port 05) and reads port 04; `GINRD` unpacks the
6-byte report `[key, Xhi, Xlo, Yhi, Ylo, CR]`; two corners drive a
square-fit view recompute on the APU.

**Zoom factor = `3 / (box width in the complex plane)`** — a *small* box
is a *big* jump. The readout is `FIXD(DX0/DX + 0.5)` (rounded; the chip's
`FDIV` returns 0.9999997 for x/x and `FIXD` truncates toward zero).

**Precision limit:** the Am9511 is single precision only (24-bit mantissa,
~7 digits — no double/quad), so the deepest useful zoom is **≈ 2²⁴ ≈
1.5×10⁷**. Past that, adjacent pixels compute the same complex number and
the boundary goes blocky, then flat. The demo defaults to **256×256** (not
1024) so the compute-bound zoomed-in interior renders stay responsive.

## Design notes

- **Floats live in chip-native format in memory.** All constants are
  built from integers via the APU's `FLTS` (16-bit int -> float), so
  there are no hand-encoded float bytes. `ITOF` pushes the low/high
  bytes, issues `FLTS`, and pops the 4-byte float.
- **Z80 block I/O fits the chip's LIFO byte stack.** `PSHF` pushes a
  float with `OTIR` (ascending); `POPF` pops it with `INDR` (descending
  from `addr+3`) so the bytes land back in the same `[low,mid,high,exp]`
  layout. Macros `ADDF/SUBF/MULF/DIVF/SQF/MKINT/CPYF` wrap the push /
  command / pop dance.
- **Escape test.** Each iteration computes `mag = zx^2 + zy^2`, then
  `mag - 4` on the APU and reads the status SIGN bit: sign set => `mag < 4`
  (stay), clear => escaped. In-set pixels (survived `MAXIT`) are plotted.
- **Tek vector fill (solid).** `ESC FF` clears the tube. Then, scanning
  each row, the code tracks the contiguous in-set run(s) and draws each
  as a filled band: for the cell height it emits `GS` + a dark-move +
  a draw vector (`DRAWSPAN` / `TKXY`), one horizontal stroke per
  scanline. This is genuinely solid (no halftone gaps) and far fewer
  bytes on the wire than plotting every pixel as a point. At native
  1024 res (`CELLSH = 0`) it's one stroke per run per row; the cell
  cell shifts are runtime (`SHLHL`/`SHRHL`, zero-guarded for `CELLSH = 0`).
- **Two long jumps are `JP`, not `JR`.** Once the macros expand, the
  per-pixel iteration loop body exceeds the +/-127-byte `JR` range, so the
  escape-skip and loop back-edge use absolute `JP`.

### Resolution / depth

Resolution is a **runtime** choice (the `/128 /256 /512 /1024` switch
above), not an assemble-time constant. Internally it's one value,
`CELLSH = log2(1024 / NX)`, set by the command parser; `NX/NY/CELL` derive
from it (`SETRES`), and the cell shifts are runtime (`SHLHL` / `SHRHL`).

| `/switch` | `/128` | `/256` (default) | `/512` | `/1024` |
|---|---|---|---|---|
| `CELLSH` | 3 | 2 | 1 | 0 |
| full-view run | seconds | ~1 min | ~mins | ~3 min |

`MAXIT = 48` (top of `MANDEL.MAC`) is the escape limit — raise for crisper
edges at more compute. The full view is square: re in [-2.25, 0.75], im in
[-1.5, 1.5] (`dx = dy = 3/NX`, `re0 = -9/4`, `im0 = -3/2`). The full view
is fast (exterior escapes in 1-2 iterations, most rows emit nothing);
*zoomed-in* views are slower — more all-interior, full-`MAXIT` rows.

## Authors

Neil Breeden & Claude, 2026-05-31.
