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
B>MANDEL
```

The console shows one `.` per row; the Tek window fills in the set.
`MANDEL` warm-boots back to `B>` when done.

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
  zoom into that region. Each click echoes `Position N set at x,y` (Tek
  coords 0..1023) so you can see where it landed.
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
  shift loops are guarded by `IF CELLSH GT 0` so `CELLSH = 0` assembles
  clean.
- **Two long jumps are `JP`, not `JR`.** Once the macros expand, the
  per-pixel iteration loop body exceeds the +/-127-byte `JR` range, so the
  escape-skip and loop back-edge use absolute `JP`.

### Resolution / depth knobs (top of `MANDEL.MAC`)

`CELLSH = log2(1024 / NX)` - the cell that scales the `NX` x `NY` compute
grid up to the 1024-wide tube (and the band height the fill draws).

| EQU | 128x128 | 256x256 | 1024x1024 (native) |
|---|---|---|---|
| `NX`, `NY` | 128 | 256 | 1024 |
| `CELLSH` | 3 | 2 | 0 |
| typical run | seconds | ~1 min | ~3 min |

`MAXIT = 48` is the escape limit (raise for crisper edges, at more
compute). The view is square: re in [-2.25, 0.75], im in [-1.5, 1.5]
(`dx = dy = 3/NX`, `re0 = -9/4`, `im0 = -3/2`). 1024x1024 is fast in
practice because the exterior escapes in 1-2 iterations and most rows
emit nothing - only the cardioid-interior rows run the full `MAXIT`.

## Authors

Neil Breeden & Claude, 2026-05-31.
