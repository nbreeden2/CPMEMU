# SDI: matching Cromemco's manual (plan for 1.8)

Status: 2026-12-20. Steps 1-3 done (emulator, programs, tests); step 4
(docs) and step 5 (release) to do.

## Why

A tester, building an FPGA SDI from Cromemco's manual and schematics,
found three faults in our SDI Tetris and SDIMAND (their write-up:
`sdi-display/sdi-demo-fixes.md`). Checked against the manual, every
one of them is right, and **our emulator has the same faults**. That is
why our programs looked fine to us: the programs and the emulator were
wrong in the same way.

Cromemco's own WEATHER demo (from the 1980 SDI disks in
`dist/cpmemu-1.7-win64/disks/IMD`) confirmed it on 2026-12-20, and
showed a fourth fault that the tester's report doesn't cover.

The reference is the *Cromemco SDI Graphics Interface Instruction
Manual*,
`Cromemco/manual/Cromemco SDI Graphics Interface Manual.pdf`. Page
numbers here are the printed ones, which are also the PDF page numbers.

## The five faults

| # | What the manual says | What we do | Page |
|---|---|---|---|
| 1 | In nybble mode, D3-D0 is the **left** pixel and D7-D4 the right one | D7-D4 is left | 32 |
| 2 | Status port 82h, from the top bit: VG (D7), VS (D6), HG (D5), ODD (D4); D3-D0 unused | VG D0, VS D1, HG D2, ODD D3 | 21 |
| 3 | 12K mode: three control columns (base+000, 080, 100); the picture runs from base+180 to base+6F00 = 92 byte columns, **184 x 121** nybble, **368 x 242** bit | two control columns, picture from base+100, 94 columns (188 / 376 wide) | 16-17 |
| 4 | With the 48KTP, selecting bank 5 or 6 leaves the **low 16K (0-3FFFh) of host memory visible**; the program must live there | under Cromemco banking (`CROMEMCO_BANK=on`) the low 16K switches to empty bank 5/6, so the program vanishes | 34, 57-58 |
| 5 | Dual resolution: 24 segments a row, "each bit controls a segment 8 bytes long (except 1st)": the **first** segment is the short one | sdi-display makes the **last** one short | 33 |

Notes:

- On fault 3, the manual's table on page 15 gives 189 for 12K nybble
  mode. The memory map has no room for that, so we follow the map
  (184). The tester came to the same conclusion.
- 48K is right as it is: 3 control columns, 189 picture columns
  (378 x 241 nybble, 756 x 482 bit).
- On fault 4: only CDOS / Cromix profiles hit it. Our IMSAI CP/M
  profiles have no Cromemco banking, so the low 16K was always main
  memory there.
- A doubled nybble (the same colour in both halves, as in colour bars
  and screen clears) looks the same either way round, so fault 1 only
  shows where single pixels are drawn.

## How the steps fit together

The emulator and our programs must change **together**. After the
status fix, a program still waiting on VG at bit 0 waits forever (bit 0
always reads 0), and after the nybble fix a program still putting the
left pixel high draws scrambled. So steps 2 and 3 land as one
change, and nothing ships between them.

## Step 1 - confirm with WEATHER (done 2026-12-20)

- WEATHER.COM, MATH, HIROTL, DIGISIGN and PIXLOAD were taken off the IMD
  disks and put on a copy of the CDOS disk. They ran under the `cdos`
  profile with SDI and two 48KTP boards.
- With the released 1.7, WEATHER crashed at `OUT 40h,20h` (fault 4).
  It also waits for bit 6 of port 82h before turning the display on
  (fault 2: VS is bit 6).
- With a scratch build fixing faults 2 and 4, WEATHER ran to the end.
  Its "CROMEMCO" lettering rendered clean with the manual's pixel order
  and scrambled with ours (fault 1).
- All of this was scratch only. Nothing in the repo changed.

## Step 2 - the emulator

**cpmemu**

- `cpmemu/src/cromemco_sdi.c`, the `SDI_ST_*` bits: VG 80h, VS 40h,
  HG 20h, ODD 10h. Unused D3-D0 read 0.
- `cpmemu/src/memory.h`, `mem_read` / `mem_write`: while a 48KTP page
  is selected, 0000-3FFFh comes from bank 0 (the common low 16K), not
  the selected bank. Writes the same.
  - Checked against the Cromix SDI software on 272CSDI.IMD (see
    "Cromix" below): it is a different board setup, not a reason to
    do this differently.
- The snapshot format holds raw memory and registers, so it doesn't
  change.

**sdi-display** (`sdi-display/src/main.c`)

- Nybble decode: even x = low nybble, odd x = high nybble. This is
  needed in normal, auto-fill, dual-resolution and window modes; there
  are four places today.
- Auto-fill works in screen order ("copy the pixel to the left"), so
  it follows from the decode fix. Check it with a test.
- 12K geometry: first picture column 3, 92 columns.
- Dual resolution: the first segment is the short one (48K: 5 columns,
  then 23 of 8). Work out 12K the same way and say so in a comment.
- Window mode uses the same segment map, so it gets the same alignment
  fix.

**Tests** (`cpmemu/tests/sdi/`)

- Re-check every rig: sdi12k, sdihires, sdidual, sdifill, sdiwin,
  sdi48ktp, sdibench, sdibars, dazbench.
  - Rigs that place things by column or by single pixels need new
    numbers.
  - Rigs that fill with doubled nybbles should not change.
- Rebuild `rom/sdibench*.hex` and `rom/sdibars.hex` from their .py
  files.
- Fix the comment in `SDISTAT.MAC`.
- **New test: WEATHER under the `cdos` profile with 48KTP.** It needs
  the CDOS disk with the demo programs kept in the repo (see Decision
  A). The check is a snapshot rendered against a stored picture, so
  it never needs a window on the desktop.
- Also run boot_smoke, api_check, ui_check and ZEXALL.

Done 2026-12-20:

- `cromemco_sdi.c`: status bits; `memory.h`: low 16K is main memory
  while a 48KTP page is in (reads and writes).
- `sdi-display`: pixel order (all four decoders), 12K geometry, segment
  = column / 8; and `--dump FILE.bmp`, which writes the picture at exit
  (for tests, with `SDL_VIDEO_DRIVER=offscreen`).
- New `cpmemu/tests/sdi/sdipic.py`: 12 picture cases (WEATHER, both
  Tetris builds, SDIMAND, the seven rigs), all passing. See
  `cpmemu/tests/sdi/README.md`.
- Rigs: sdi12k (column 3, 92 columns), sdidual (segments 0-15 = columns
  3-127), sdi48ktp (its "red" was intensity 1 of 15). sdibars and
  sdibench*.hex regenerate unchanged, so the ROMs in `rom/` stay.
- boot_smoke 12/12, bus_check, sources_check, companions_check,
  api_check, ui_check and ZEXALL pass; cpmemu and sdi-display build on
  Linux (WSL).
- Found on the way, not caused by this: `tests/config/dryrun_check.py`
  fails 10 profiles (port FF named "Programmed I/O" by the live machine,
  "IMSAI CP-A" by the dry run). The released 1.7 fails the same way.

### Cromix

The Cromix graphics software (272CSDI.IMD: `gload.bin`, `sdidrv.bin`,
`pixload.bin`) expects different hardware settings from the manual's
CDOS setup:

- The SDI is at ports D4-D7, not 80-83 (`pixload.bin` loads the colour
  map with OUT D4/D5 and waits on IN D6 bit 6, VS - fault 2 again).
- The driver is loaded at C000-FFFF into banks 4, 5 and 6, selects the
  48KTP with OUT 40h,20h/40h and draws at 0200-BFFF, so the 48KTP must
  sit at 0000-BFFF there, with the top 16K left visible.
- The Cromix manual (Appendix A): the system board "also resides in all
  unused banks".

Running Cromix graphics would need a choice of SDI port base and 48KTP
address, and an SDI-enabled Cromix (crogen). That is a separate piece
of work for later; nothing here depends on it.

## Step 3 - our SDI programs

Each program gets the same three kinds of change:

- **nybble:** put the left (even) pixel in the low nybble;
- **status:** VG = 80h (or VS = 40h);
- **12K origin:** first column 3, X up to 183.

The sources are checked line by line, and each is rebuilt with
cpmemutk.

| Program | Where | Changes |
|---|---|---|
| SDI Tetris, 12K (the one on the shipped `SDI-Tetris` disk) | `D:\VisualStudio\SDI-Tetris` (SDI189.MAC, TETDRAW.MAC) | nybble, status, 12K origin (as in the tester's report) |
| SDI Tetris, 48KTP | `D:\VisualStudio\SDI-48KTP-Tetris` (SDI48TP.MAC, SDI189.MAC) | nybble, status |
| SDIMAND | `Demos/SDI-Mandel/SDIMAND.MAC` | nybble (PUTPIX, XORPX) |
| SDILIB and the native ports | `Demos/SDI-PROGRAMS/SDILIB.MAC`, plus 4DTICTAC, D-MATION, DAZCHESS, DOODLE, LIFE, MARTINI, SPACEWAR and `_DBTEST` | nybble (WPSETB, WXOR), status (VGBIT); check each port for its own plotting |
| KSCOPE | `Demos/SDI-KSCOPE/SDIKSC.MAC` | nybble (PLOTPX) |

The 20 Dazzler originals in SDI-PROGRAMS drive the Dazzler, not the
SDI, so they stay as they are.

Done 2026-12-20, all built with cpmemutk:

- SDI-Tetris (12K): SDI189.MAC 1.1 (pixel order, VG, 3 control columns,
  picture from column 3, X 0-183) and EDGEX 183. The old work was
  committed first as it was built (13a79ae).
- SDI-48KTP-Tetris: SDI48TP.MAC (pixel order in PSET, HLIN, VLIN; VG).
  Its /BX box ends at its layout's EDGEX = 374 by design.
- The unused SDI378.MAC (both Tetris repos) and the 48KTP repo's copy of
  SDI189.MAC got the same fixes, so no wrong copy is left to reuse.
- SDIMAND (PUTPIX, XORPX); KSCOPE (PLOTPX); SDILIB (WPSETB, WPXORB, VG)
  and the seven ports plus `_DBTEST`; 4DTICTAC and DAZCHESS have their
  own SDI writer, fixed the same way.
- The new SDI-Tetris and SDI-Mandel builds (and their sources and .REL
  files) are copied to `dist/Disks/FIF`, `cpmemu/build/disks/FIF` and
  `cpmemu/tests/boot/rt/disks/FIF`.
- Note: all three Tetris repos' build.bat also copy into
  `D:\CPMEMU\disks\RTRTET.unpacked` and `TETRIS.unpacked` (an old
  folder outside the repos), so those hold whichever Tetris was built
  last - now the 48KTP one.

Then copy the new .COM files to every place that has a copy:

- `dist/Disks/FIF/SDI-Tetris.unpacked` and
  `dist/Disks/FIF/SDI-Mandel.unpacked`, which go into the package;
- `cpmemu/build/disks/FIF/...`;
- `cpmemu/tests/boot/rt/disks/FIF/...`.

Each program is checked by snapshot and render, the same way as
WEATHER. The tester's `/BX` box check for the 12K Tetris (all four
sides showing) goes in as a test.

## Step 4 - docs

- `SDI_CARD.md`:
  - the resolution table (12K is 184 x 121 / 368 x 242);
  - the status byte;
  - the control area (12K = 3 columns), the picture columns
    (12K = 92), the pixel order and the dual-resolution segments;
  - a note on the 48KTP with CDOS / Cromix.
- The `cromemco-sdi` skill, which has the same errors.
- `packaging/CHANGELOG.md`:
  - the 1.8 entry (all five faults; which programs changed);
  - the wrong 1.6 note ("Corrections the code had right all along:
    ... 188x121 ... 376x242"), which gets a line in 1.8 saying it was
    wrong. Earlier entries stay as written.
- Programs' README / TECH notes that describe the pixel order.
- Reply to the tester (Neil sends it): what we changed, and thanks.

Done 2026-12-20:

- `SDI_CARD.md`, `GUIDE.md`, the `cromemco-sdi` skill (SKILL.md and
  both references), `cromemco_sdi.h`, `tests/sdi/README.md` and the
  1.8 changelog entry (with the line correcting the 1.6 note).
- `Demos/SDI-PROGRAMS/gen_shim.py`, which generates the 4DTICTAC and
  DAZCHESS shims, had the old pixel order in its template; fixed to
  match the rebuilt .MAC files.
- The CDOS SDI disks ship (decision A): `dist/Disks/CFDC/`
  `sdi_demo_cdos258_8.dsk` (CDOS 2.58 + WEATHER, MATH, HIROTL,
  DIGISIGN, PIXLOAD, and our DEMO.CMD for
  `BATCH DEMO`) and `sdi_graphics_cdos_8.dsk` (255SDIGR's SDI BASIC
  and tools, PIXLOAD 1.21 from 272CSDI, four .PXS pictures, and our
  SDIDEMO.ASC). Masters in `Cromemco/disks/`. Profile `cdos-sdi` +
  `CFDC.disks-cdos-sdi.cnf`, in the manifest; boot_smoke case
  `cdos-sdi`; sdipic cases MATH, HIROTL, NORMAN, LANDSCAP, SDIBAS.
- Neil then asked for the rest of the CDOS-usable files from 272CSDI
  (option 1 of the IMD discussion): a third disk, drive C,
  `sdi_tools_cdos_8.dsk`, with MCAL 01.08, PRESENT 1.02, CNVFNT, CGRAF1/
  FGRAF1/GRAF2.REL and DOCUMENT.DOC (Ctrl-Z added). FONT left out: it
  calls RST 08 (Cromix), and CDOS stops it with "Invalid jump to
  location 0008H". SHOW.LST (our slide list) added to drive B.
  sdipic cases MCAL, MCALGRID, PRESENT.
- The five IMDs are Cromix-filesystem disks in Cromemco's uniform
  format (MFM 512-byte sectors on every track, no boot loader), so
  CDOS can't read them and the 16FDC can't mount them; reading .IMD
  directly in the 16FDC is possible later (the format is public
  domain; Dunfield's source may not be reused or redistributed).
- Found on the way, not emulator faults:
  - Cromemco's SDI.CMD says `@ sdi`: an older CDOS called BATCH `@`.
    Under CDOS 2.58 it is `BATCH SDI`, and the file has junk after
    the text (no Ctrl-Z), which BATCH then runs. Neil: take it off
    drive A (it is in the IMD extracts); DEMO.CMD does its job.
  - Cromemco's COLOUR.ASC draws nothing: it calls USR function 4,
    which this SDIBAS (0.06) doesn't have (SDILIB skips 4 and 5), and
    never calls Scron (63), so the screen stays off (port 82h E = 0).
    Real hardware would be the same.

## Step 5 - release 1.8

Done 2026-12-20: `config.h` now says 1.8, and `CHANGELOG.md` has a
`## 1.8` section.

Still to do:

- full test pass;
- Windows and Linux packages;
- tag, and upload to CPMEMU-Distribution.

Only when Neil says go.

## Decisions for Neil

- **A. Where do the 1980 SDI disks live?** Done: Neil moved them to
  `Cromemco/disks/IMD/`; the extracted files are in `extracted/` and
  the readers (imd.py, cromix.py) in `tools/` beside them, and the CDOS
  test disk is `Cromemco/disks/sdi_demo_cdos258_8.dsk`. `Cromemco/` is
  local-only (git-ignored). Neil: yes, ship them in 1.8 - done, see
  step 4.
- **B.** Done: committed as built, then fixed on top.
- **C.** Agreed: a changelog note is enough.
- **D.** Agreed: one commit for steps 2 + 3 in each repo, then docs.
  Push only when Neil says.
