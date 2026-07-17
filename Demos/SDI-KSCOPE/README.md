# SDI-KSCOPE - the Dazzler Kaleidoscope on the Cromemco SDI

Bill Sudbrink's classic **Cromemco Dazzler KALEIDOSCOPE** - the demo that
ran in the window of one of the first home-computer stores in California -
ported to the **Cromemco SDI** in its max-resolution 16-colour mode
(378x241 nybble), running under CP/M via the **48KTP** dual-port RAM.

`KSCOPE.ASM` / `KSCOPE.COM` are the untouched Dazzler original (64x64),
kept as a reference. `SDIKSC.MAC` is the SDI port.

## What the port keeps and changes

The original has two parts: a tiny register-math **engine** that evolves
`B`/`C` (coordinates) and `D`/`E`/`H` (mask, colour, phase) into a
4-fold-symmetric colour field, and a Dazzler-specific **plot** routine
tied to that card's quirky quadrant frame buffer.

The port keeps the engine and rewrites only the plotting:

- **Coherent grid, densely tiled.** The evolving coordinates drive a
  **60x60 grid** taken from the *top* bits of `B`/`C` (the meaningful
  pattern; the low bits are just chaotic noise at higher resolution).
  Each cell is a **4x4 tile**, perfectly filling a centred 240x240 square
  - full coverage, no scattered pixels.
- **4-fold symmetry** about the screen centre (x=189, y=120).
- **8 colours**, the Dazzler's own 3-bit RGB set - 16 colours (the SDI
  maximum) contrast harder between neighbouring tiles and break the image
  up; 8 hues hold it together, matching the original card.
- **Live single-buffer draw.** The SDI scans 48KTP page 0 while the engine
  plots into it, so the picture evolving on screen *is* the show. A key
  press returns to CP/M with the last frame left on the display.

## Build (headless, CPMEMUTK)

```
build.bat        ->  SDIKSC.COM
```

Assembles + links `SDIKSC.MAC` (M80/L80) inside emulated CP/M. Requires
`tk\cpmemutk.exe` (local-use-only) + Python (CPMFMT.PY). See SDI-Mandel for
the same harness pattern.

## Run

```
1. Start the display:  ..\..\sdi-display\build\sdi-display.exe
2. From tk\, run        cpmemu.exe        (CPMEMU.CNF: SDI + one 48KTP, 4 MHz)
3. At the prompts:      BO   then   B:   then   SDIKSC
4. Any key returns to CP/M; the last frame stays on the SDI.
```

Runs at **4 MHz** so the kaleidoscope evolves at eye-speed - at unlimited
clock it blurs to noise.

Bill Sudbrink (1970s); SDI port Neil Breeden & Claude, 2026.
