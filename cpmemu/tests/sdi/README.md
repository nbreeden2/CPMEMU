# SDI test programs

Hand-written M80 test programs for the Cromemco SDI graphics card.
No period SDI software survived in any archive, so this is our own
verification corpus (see [`SDI_CARD.md`](../../../SDI_CARD.md) §14).
Each program is short and eyeball-verifiable; together they exercise
every SDI feature in step with the S1-S8 implementation phases.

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
| `sdihires.py`  | S5    | Bit-mapped 48K (754x482) - sub-pixel checkerboard. **Done.** |
| `sdi12k.py`    | S5    | Nybble-mapped 12K (188x121) - colour bars proving 12K geometry. **Done.** |
| `sdifill.py`   | S6    | Auto-fill "copy pixel to the left" - nested filled boxes from their edges only. **Done.** |
| `sdidual.py`   | S7    | Dual-resolution - nybble bars (left) + hi-res checker (right) via the control area. **Done.** |
| `sdiwin.py`    | S8    | Window mode - two pages composited (green page-1 band through red page 0). **Done.** |
| `SDIDUAL`      | S7    | Dual-resolution control area. *(TODO)* |
| `SDIWIN`       | S8    | Two-buffer window mode. *(TODO)* |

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

## SDISTAT (S1)

Reads port 82h 256 times and prints each status byte as hex, 16 per
line. Status low nybble = `ODD HG VS VG`. A changing stream proves the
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
