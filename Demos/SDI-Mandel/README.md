# SDI-Mandel - full-resolution 16-colour Mandelbrot on the Cromemco SDI

A CP/M demo for CPMEMU that renders the Mandelbrot set at the SDI's
**full 16-colour resolution (378 x 241, nybble-48K)**, with every bit of
floating-point done on the **Am9511 APU**, and the 48K frame buffer held
on a **Cromemco 48KTP** dual-port RAM board so the picture coexists with
CP/M.

The Z80 never does floating point itself - it shuttles 4-byte operands to
the APU's byte stack and issues opcodes (the same engine as the Tek
`Demos\mandel`).  Each pixel is coloured by how fast `z = z^2 + c`
escapes; in-set pixels are black.

```
   Z80  --push/pop floats-->  Am9511 APU   (ports A2/A3)
    |                          z = z^2 + c
    |  escape count -> Colour Map slot
    v
   48KTP page 0  (banked at 4000-FFFF via OUT 40h)  --cable-->  SDI
                                                         (TP=1 scans it)
                                                          |
                                          sdi-display window (TCP 13752)
```

## Run it

```
build.bat            (once - assembles SDIMAND.COM, see below)
SDIMAND.BAT          run the demo
```

`SDIMAND.BAT` opens the SDI display window (kept open with `--keep`) and
an **interactive** cpmemu console.  At the `>` prompt:

```
BO                 (boot CP/M)
B:                 (switch to the work drive)
SDIMAND            banded colour
SDIMAND /S         smooth colour
SDIMAND /P1=re,im /P2=re,im    jump straight to that complex box
```

The picture paints in **live**, top-to-bottom, then pauses.

> The zoom is keyboard-driven, so the demo needs an **interactive**
> console - it runs the normal `cpmemu.exe` (not the headless build tool
> `cpmemutk`, which can't feed keystrokes).  The console needs the
> **APU on** (SDIMAND does all its maths on the Am9511).

## Interactive zoom

After each render the program pauses (`Z = zoom   ESC = exit`).  Press
**Z** for a target rectangle - an aspect-locked XOR outline over the
picture:

| Key | Action |
|---|---|
| `A` `W` `S` `D` | move the box left / up / down / right (1px; hold to travel) |
| `+` / `-` | grow / shrink (keeps the screen's proportion) |
| `Enter` / `Space` | zoom in - re-render just the boxed region |
| `Esc` | exit (the image stays on the SDI) |

Zoom is one-way (in).  Each zoom prints the new view corners, e.g.
`-0.752842,0.100000 / -0.737157,0.110000` - which are exactly what
`/P1=re,im /P2=re,im` takes, so you can re-render a found region at will.

**Precision:** the Am9511 is single precision (~7 digits), so the useful
zoom bottoms out around 2^24 - past that the boundary goes blocky.

## Colour modes

| Command | Colouring |
|---|---|
| `SDIMAND` | **banded** - colours repeat every 15 escape iterations (concentric contours) |
| `SDIMAND /S` | **smooth** - one gradient from the boundary in to the set |

Colour Map slot 0 is black (the in-set silhouette); slots 1..15 are a
blue -> cyan -> green -> yellow -> red -> white sweep loaded at startup.

## Files

| File | Purpose |
|---|---|
| `SDIMAND.MAC` | Z80 source (M80 `.Z80` / L80).  The whole demo. |
| `SDIMAND.DOC` | On-disk user guide (CP/M text; `TYPE SDIMAND.DOC`). |
| `build.bat` | Headless build via CPMEMUTK -> `SDIMAND.COM`. |
| `SDIMAND.BAT` | Launch the demo (SDI window + interactive cpmemu console). |
| `CPMFMT.PY` | Formats the source as CP/M text (CRLF + Ctrl-Z) before staging. |
| `tk\` | CPMEMUTK build/run harness (see below). |

### `tk\` harness

Mirrors the `SDI-48KTP-Tetris` model.  `tk\cpmemutk.exe` boots CP/M from
local `.unpacked` disks (`diskmap.json`: A = `qpm22d01` system disk,
B = `src.unpacked` work disk with `M80.COM` / `L80.COM`).

- `build.tks` - assemble + link `SDIMAND.MAC` -> `SDIMAND.COM` on B:.
- `run.tks` / `runs.tks` - boot + run `SDIMAND` / `SDIMAND /S` (used by
  `SDIMAND.BAT`; also the headless verify path).
- `CPMEMU.CNF` - the machine: APU on, SDI on, `SDI_48KTP = 2`, console.

The build tool, the CP/M system disk and the M80/L80 binaries are
local-use (git-ignored).  `build.bat` copies the current
`cpmemu\build-tk\cpmemutk.exe` into `tk\` on every run (and `SDIMAND.BAT` does the
same for `cpmemu.exe`), so rebuild with `cpmemu\build-tk.bat` / `build.bat` first.

## Build (on CP/M, with M80/L80)

`build.bat` does this headlessly, but the manual equivalent is:

```
M80 =SDIMAND
L80 SDIMAND,SDIMAND/N/E
```

## How it works

- **48KTP banking discipline.**  The program and its variables live below
  `4000h` (the common low 16K).  It banks 48KTP page 0 into `4000-FFFF`
  (`OUT 40h,20h`), draws there, then banks main memory back
  (`OUT 40h,01h`) before touching the BDOS again - so CP/M's BIOS/BDOS
  (which the video RAM hides while banked) stays reachable for the
  console I/O done before and after the render.
- **Live paint.**  The display is enabled *before* the render, so each
  pixel write marks the page dirty and the SDI streams the changed rows -
  you watch the set build instead of waiting on black.
- **Frame buffer.**  48K nybble mode: image at `4300h`, column-major
  (`addr = 4300h + (bytecol<<8) + row`), two horizontal pixels per byte
  (low nybble = left, as the manual's page 32 shows).
- **Escape colouring.**  `ec = MAXIT - ITC` at escape; banded =
  `1 + (ec-1) mod 15`, smooth = `1 + (ec*15)/63`.  `MAXIT = 63`.
- **View.**  Square pixels; re in `[-2.25, 0.75]` across 378 px, im
  centred on 0.  The set is fully visible (tips just cropped).

**Precision limit:** the Am9511 is single precision (~7 digits), so a
future zoom will bottom out around 2^24.

## Authors

Neil Breeden & Claude, 2026.
