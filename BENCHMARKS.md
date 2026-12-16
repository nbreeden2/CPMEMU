# cpmemu Benchmarks

Reproducible workloads with recorded baselines. Each entry should
include enough environment detail to re-run and the numbers to diff
against. Add new benchmarks here; treat the existing baselines as
regression targets.

---

## Am9511 APU vs software floating point — XYBASIC Mandelbrot

**Date measured:** 2026-05-22, with an earlier cpmemu build (May
2026, before the first packaged release). The figures are a record of that
build; re-measure before treating a difference as a regression.

**What was compared:** the two binary floating-point builds of XYBASIC
on the `xybasic.unpacked` disk (see its `README.TXT`):

- `XYCPMFP.COM` - software binary floating point.
- `XYCPM95.COM` - the same arithmetic done by the Am9511 APU at ports
  A2h/A3h.

Both ran the 25-line Mandelbrot below (`MANDEL.XYB` on the same disk).
Wall-clock time was taken with an external timer, as CP/M has no fine
clock.

**Configuration:** an IMSAI with the FIF disk controller, the APU and
an SIO-2 console, and nothing else fitted. As a profile for today's
cpmemu (save it in `profiles\`, e.g. as `xybench.cnf`):

```
ROM         = ..\rom\memon80.hex
CPU_SPEED   = 2
FIF         = internal
FIF_DISKMAP = ..\disks\FIF\diskmap.json
APU         = on
SIO2        = on
[SIO2]
CHA      = cmd
CHA_BAUD = 9600
```

The xybasic disk is in `disks\FIF\` but isn't mounted by default. At
`MON>`, mount it on B: before booting:

```
MON> FIF MOUNT B xybasic.unpacked
```

`FIF MOUNT` saves the change to `diskmap.json`, so B: stays the xybasic
disk until you mount the original back (`FIF MOUNT B
SDI-Tetris.unpacked`). Change the clock between runs with
`MON> CLOCK 4` (or `CPU_SPEED = 4`).

**Numbers:**

| CPU clock | Software FP | APU       | Speedup |
|-----------|-------------|-----------|---------|
| 2 MHz     | 1634 sec    | 1281 sec  | 22%     |
| 4 MHz     | 817 sec     | 640 sec   | 22%     |

**Why these numbers are trustworthy:**

1. **Speedup ratio is identical across clock speeds.** If it varied,
   that would suggest host-side timing distortion (the host completing
   chip work faster than the emulated CPU clock allows). Constant 22%
   means the win is pure chip-vs-software algorithmic work.
2. **Visual output is bit-identical** between the two runs — same
   25-line ASCII Mandelbrot, no garbage rows or pixel differences.
   So the chip's FADD/FSUB/FMUL/FDIV are rounding closely enough that
   the iteration loop converges to the same set membership for every
   pixel.

**Regression target:** 22% +/- 1% speedup at any host CPU speed, and
pixel-identical output. If a future change to the Am9511 chip core
(`cpmemu/src/am9511/` in the source tree), the floatcnv layer, or the card wrapper
moves either of these, investigate before merging.

**Test program** (XYBASIC, 25 lines):

```basic
10 FOR Y=-12 TO 12
20 FOR X=-39 TO 39
30 CA=X*0.0458
40 CB=Y*0.08333
50 A=CA
60 B=CB
70 FOR I=0 TO 50
80 T=A*A-B*B+CA
90 B=2*A*B+CB
100 A=T
110 IF(A*A+B*B)>4 THEN GOTO 200
120 NEXT I
130 PRINT " ";
140 GOTO 210
200 IF I>9 THEN I=I+7
205 PRINT CHR$(48+I);
210 NEXT X
220 PRINT
230 NEXT Y
```

**Reference output** (top-bottom symmetric, 25 rows of 79 chars):

```
000000011111111111111111122222233347E7AB322222111100000000000000000000000000000
000001111111111111111122222222333557BF75433222211111000000000000000000000000000
000111111111111111112222222233445Cb\  IW643332222111110000000000000000000000000
011111111111111111222222233444556C     W654433332211111100000000000000000000000
11111111111111112222233346RD978VBCF   JDF9Z6556F4221111110000000000000000000000
111111111111122223333334469  c              D QI6322111111000000000000000000000
1111111111222333333334457DB                   S85332111111100000000000000000000
11111122234B744444455556A                      96532211111110000000000000000000
122222233347BAA7AB776679                         A32211111110000000000000000000
2222233334567b M    P9A                         A532221111111000000000000000000
222333346679Y         G                         9432221111111000000000000000000
234445568\LF                                   B5432221111111000000000000000000
                                             G864332221111111000000000000000000
234445568\LF                                   B5432221111111000000000000000000
222333346679Y         G                         9432221111111000000000000000000
2222233334567b M    P9A                         A532221111111000000000000000000
122222233347BAA7AB776679                         A32211111110000000000000000000
11111122234B744444455556A                      96532211111110000000000000000000
1111111111222333333334457DB                   S85332111111100000000000000000000
111111111111122223333334469  c              D QI6322111111000000000000000000000
11111111111111112222233346RD978VBCF   JDF9Z6556F4221111110000000000000000000000
011111111111111111222222233444556C     W654433332211111100000000000000000000000
000111111111111111112222222233445Cb\  IW643332222111110000000000000000000000000
000001111111111111111122222222333557BF75433222211111000000000000000000000000000
000000011111111111111111122222233347E7AB322222111100000000000000000000000000000
```
