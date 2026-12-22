# SDI test programs

Hand-written test programs for the Cromemco SDI graphics card, and
`sdipic.py`, which runs them (and real programs) and checks the
picture. Each program is short and eyeball-verifiable; together they
exercise every SDI feature in step with the S1-S8 implementation phases.

Period software does exist after all: Cromemco's 1980 SDI disks (IMD
images, kept in the local-only `Cromemco\disks\IMD`) hold WEATHER,
MATH, HIROTL and others. From 1.8 they ship on two CDOS disks with the
`cdos-sdi` profile. WEATHER is the reference test for the pixel order
(see [`SDI_CONFORMANCE.md`](../../../SDI_CONFORMANCE.md)).

The programs are based on the worked Examples 1-6 in Chapter 2 of the
*Cromemco SDI Graphics Interface Manual*
(`Cromemco\manual\...` in the asset tree).

Two flavours of test program:

- **Bare-metal generators** (`*.py`) - a tiny built-in assembler that
  emits an Intel HEX loaded via `ROM=` + `AUTOSTART`, no CP/M / disk /
  CPMEMUTK needed (same pattern as `tests/wdi-selftest`). These are the
  primary bring-up tests for each phase and are CI-friendly.
- **CP/M programs** (`*.MAC`) - the same behaviour as an on-disk
  `.COM`, built with CPMEMUTK. Kept for the "runs like real software"
  path; secondary to the generators.

| Program        | Phase | Proves |
|----------------|-------|--------|
| `SDISTAT.MAC`  | S1    | Card answers on ports 80-83; status port 82h scan-timing bits cycle. |
| `sdibars.py`   | S3    | Colour map + nybble-48K buffer render 16 vertical colour bars (one per palette slot). **Done.** |
| `sdihires.py`  | S5    | Bit-mapped 48K (756x482) - sub-pixel checkerboard. **Done.** |
| `sdi12k.py`    | S5    | Nybble-mapped 12K (184x121) - colour bars proving 12K geometry. **Done.** |
| `sdifill.py`   | S6    | Auto-fill "copy pixel to the left" - nested filled boxes from their edges only. **Done.** |
| `sdidual.py`   | S7    | Dual-resolution - nybble bars (left) + hi-res checker (right) via the control area. **Done.** |
| `sdiwin.py`    | S8    | Window mode - two pages composited (green page-1 band through red page 0). **Done.** |
| `sdi48ktp.py`  | T4    | 48KTP dual-port RAM coexistence - vram and 48K of main memory hold independent data at once (result byte 0x2000 = A5). **Done.** |
| `SDIDUAL`      | S7    | Dual-resolution control area. *(TODO)* |
| `SDIWIN`       | S8    | Two-buffer window mode. *(TODO)* |

## sdipic.py - picture tests

```
python tests\sdi\sdipic.py              every case
python tests\sdi\sdipic.py WEATHER      one case
python tests\sdi\sdipic.py --update     store the new pictures as right
```

Each case boots cpmemu (`--no-autostart`, from `tests\boot\rt`) with the
SDI pointed at port 13799, where `sdi-display --dump` listens under SDL's
offscreen driver, so no window opens. The case types its commands, waits,
and shuts cpmemu down; sdi-display writes the picture it was showing to
`out\<case>.bmp` (and a `.png` beside it) and exits. So this tests the
whole chain: the program, cpmemu's SDI card and memory, the stream and
sdi-display's decoder.

Most cases compare a hash with `sdipic.json`. The live Tetris cases
check their `/BX` calibration box instead (all four sides drawn).

| Case | What |
|------|------|
| `WEATHER`   | Cromemco's own demo (1980) on CDOS + two 48KTP boards. Uses the shipped `dist\Disks\CFDC\sdi_demo_cdos258_8.dsk` (local); every CDOS case is skipped without the disks. |
| `MATH`, `HIROTL` | Cromemco's other two 1980 demos from the same disk: a graph in bit mode, 756x482 line art. |
| `NORMAN`, `LANDSCAP` | `PIXLOAD` 1.21 on drive B (`sdi_graphics_cdos_8.dsk`) showing a 378x241 photo and a 756x482 picture. |
| `SDIBAS`    | SDI BASIC on drive B running `SDIDEMO.ASC` (our example, Cromemco's library calls): 15 filled circles. |
| `MCAL`, `MCALGRID` | Cromemco's monitor calibration program on drive C (`sdi_tools_cdos_8.dsk`): colour bars, convergence grid. |
| `PRESENT`   | Cromemco's slide-show program running our `SHOW.LST`; it chains `A:PIXLOAD`, so its first slide must match `NORMAN`. |
| `TETRIS12K` | Our 12K Tetris (`B:TETRIS /BX`): box on all four edges of 184x121. |
| `TETRIS48`  | The 48KTP Tetris from the sister repo, as `B:TET48`: grey box to X 374. Skipped if that repo isn't beside this one. |
| `SDIMAND`   | `D:SDIMAND`, the full Mandelbrot set (APU, 48KTP), unthrottled. |
| `PXNORMAN`  | Our `PXSHOW NORMAN` from `I:` (`hd-SDI.unpacked`, the imsai-sdi drive map): must be the same picture as the `NORMAN` case (Cromemco's PIXLOAD). |
| `PXXMAS`    | `PXSHOW XMASTREE`, one of our own pictures (`Demos\SDI-PXS\pictures`): must be exactly what `pxs.py` draws for the file. |
| `PXCARDS`   | `PXSHOW XMAS.LST` in user 15, then SPACE: the second Christmas card (a scan through pxsconv), checked against `pxs.py`. |
| `PXSLIDES`  | `PXSHOW CROMEMCO.LST`, then SPACE: GULFBOWL, loaded ahead into page 1, shown by the flip; checked against `pxs.py` the same way. |
| `sdibars` ... `sdi48ktp` | The bare-metal rigs below; `sdi48ktp` also checks its pass byte (2000h = A5). |

## pxs.py and pxs_check.py - Cromemco's PXS pictures

`pxs.py` is the reference code for Cromemco's compressed picture format
(`.PXS`, made by PIXSAVE, shown by PIXLOAD and PRESENT); the format is
in [`PXS_TOOLS.md`](../../../PXS_TOOLS.md). It decodes a file to the
48K page, encodes a 48K page, and draws a page as sdi-display does. It
is the yardstick for pxsconv and PXSHOW.

```
python tests\sdi\pxs.py info  NORMAN.PXS
python tests\sdi\pxs.py png   NORMAN.PXS norman.png
python tests\sdi\pxs.py raw   NORMAN.PXS norman.raw     the 48K page
python tests\sdi\pxs.py pack  norman.raw NORMAN.PXS
python tests\sdi\pxs_check.py              all checks (about 2 minutes)
python tests\sdi\pxs_check.py --offline    no emulator
```

`pxs_check.py` first round-trips Cromemco's four pictures (read from
`dist\Disks\CFDC\sdi_graphics_cdos_8.dsk`) and five synthetic pages
(blank, colour bars, random noise, a gradient, bit mode), at automatic
and forced run widths. Then the real test of the encoder: every file
it wrote goes on a fresh 8" disk as drive C, and **Cromemco's own
PIXLOAD 1.21** loads each one under CDOS in cpmemu. The page, Colour
Map and 82h/83h bytes PIXLOAD leaves (from an emulator snapshot) must
be what was encoded. Cromemco's four files are loaded too, as the
control. The PIXLOAD part is skipped without the local CDOS disks.

`pxsconv_check.py` (also a ctest) checks the converter, `pxsconv/`,
against `pxs.py`: byte-identical files for the same page, `-d` drawing
what `pxs.render` draws, and each conversion option doing what it says.

`pxshow_check.py` runs PXSHOW (`Demos\SDI-PXS`) in cpmemu: under IMSAI
CP/M with two 48KTP boards (every picture, /1 /G /K /Q, and eight error
cases, each followed by a DIR to show CP/M survived, then slide
shows: a wildcard in name order, a list file with bad entries skipped,
SPACE / BACKSPACE / ESC, /D1 /L, /0, and their errors), with one board
(/1 must refuse rather than decode over CP/M; slide shows on page 0),
and under CDOS (the same, plus Cromemco's own SHOW.LST). With two
boards the next picture must be loaded ahead into the other page. After
each picture an emulator snapshot gives the SDI's pages, Colour Map and
82h/83h, which must match `pxs.py`. Skipped if PXSHOW.COM isn't built.

## sdibars.py (S3) - the first picture

Generates a bare-metal program that loads the palette, selects 48K
nybble mode, paints 16 vertical colour bars (one per Colour Map slot),
and spins:

```
python tests\sdi\sdibars.py build\rom\sdibars.hex
sdi-display\build\sdi-display.exe
cpmemu --profile sdibars
```

You should see 16 vertical bars: black, red, orange, yellow, lime,
green, sea-green, cyan, sky-blue, blue, violet, magenta, rose, grey,
light-grey, white. The `sdibars` profile wires the program hex + the
SDI card + the display together.

## sdifill.py (S6) - auto-fill

Demonstrates Auto-Fill mode (port 83h AF bit): with AF on, a 0 nybble
means "copy the colour of the pixel to the left", so a solid region is
drawn from just its left edge (manual 2.8). This program clears the
image, turns on auto-fill, and draws five nested filled rectangles (a
bullseye) using only their vertical edges - each box is a left edge in
its colour and a right edge in the parent's colour, and auto-fill
spreads the colours to fill the boxes. Only ~3% of the buffer is drawn.

```
python tests\sdi\sdifill.py build\rom\sdifill.hex
sdi-display\build\sdi-display.exe
cpmemu --profile sdifill
```

You should see a bullseye of solid nested rectangles (dark-blue
background, then red, yellow, green, cyan, white centre). With
auto-fill off you'd see only the thin vertical edge lines - so the
picture is a direct demonstration of the fill.

## sdi48ktp.py (T4) - dual-port RAM coexistence

Proves the point of the 48KTP board: the SDI's 48K frame buffer lives on
the board, not in the CPU's own RAM, so `0x4000-0xFFFF` stays free for
CP/M + a user program while a full 48K picture is on screen.

The program banks in page 0 and fills the 48K window with `0x11`, page 1
with `0x33`, then banks out and fills main memory `0x4000-0xFFFF` with
`0x99` ("CP/M RAM"). It then verifies main memory is still all `0x99`
(vram writes never leaked into the CPU's RAM) and each vram page kept its
value (the main fill never leaked into vram). Result byte at `0x2000`:
`A5` = all checks passed, `5A` = a check failed.

```
python tests\sdi\sdi48ktp.py build\rom\sdi48ktp.hex
sdi-display\build\sdi-display.exe        (optional - to see the frame)
cpmemu --profile sdi48ktp
MON> EXAMINE 2000                         -> A5
```

The `sdi48ktp` profile sets `SDI_48KTP = 2` (both bank 5 = page 0 and
bank 6 = page 1). You should see a solid red page-0 frame while main
memory holds `0x99`. For the real-software proof, run an SDI program in a
48K mode under CP/M with `SDI_48KTP` set - it now has room to run.

## SDISTAT (S1)

Reads port 82h 256 times and prints each status byte as hex, 16 per
line. Status high nybble = `VG VS HG ODD`. A changing stream proves the
card's wall-clock scan-timing generator runs even under a zero-cost
poll loop.

### At the monitor (no CP/M needed)

The S1 acceptance check runs entirely at the power-on monitor with the
`sditest` profile:

```
cpmemu --profile sditest
MON> CARDS          # lists "Cromemco SDI  ports: 80-83 ..."
MON> OUTP 82 E1     # E=1 (on), S=1 (48K), F=0 (nybble)
MON> INP 82         # repeat - values change (VG/HG toggle)
```

### On CP/M

Assemble + run on a Cromemco CP/M 2.2 image with `SDI = on`
(see the `cromemco-sdi` profile). Build via CPMEMUTK:

```
python CPMFMT.PY SDISTAT.MAC
M80 =SDISTAT
L80 SDISTAT,SDISTAT/N/E
SDISTAT
```
