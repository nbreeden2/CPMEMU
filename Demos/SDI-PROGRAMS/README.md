# SDI-PROGRAMS - classic Cromemco Dazzler / SDI programs, disassembled

Twenty vintage Cromemco graphics programs (games, demos, utilities), each
in its own folder with the original `.COM` and a Z80 disassembly `.MAC`:

```
4DTICTAC  AMBUSH  CHASE   D-MATION  DAZCHESS  DOGFIGHT  DOODLE  GOTCHA
INIT      KALEIDO LIFE    MARTINI   PLAY      SCREEN    SDDRAW  SOLO
SPACEWAR  TANKWAR TRACK   X-LIFE
```

Most are for the **Dazzler** (control ports 0EH/0FH, JS-1 joystick 18H-1DH);
a few (e.g. SDDRAW) drive the **SDI** (colour-map 80H/81H, control 82H/83H).

## How they were disassembled

`disasm.py` is a general, fully-automatic Z80 disassembler:

- **Recursive descent** from the entry point at 0100H - it follows every
  jump/call/branch, so reachable bytes become instructions and the rest
  becomes `DB` data (no data mangled into garbage instructions).
- **Self-relocation aware.** Most of these programs are loaders: a stub at
  0100H copies a block elsewhere with `LDIR` and runs it there (DOODLE
  copies 0103H->0200H; several copy to 0000H).  The disassembler detects
  this, disassembles the moved body at its **run address** under `.PHASE`,
  and keeps it at its physical file position so the listing reassembles to
  the same bytes.
- **Labels** for every branch/pointer target (`L####` code, `M####` data);
  loader and body live in separate label spaces (vital when a program
  relocates to low memory).  References outside the image (RAM / system /
  hardware) become an `EQU` block.
- Instructions that a label lands *inside* (overlapping code / data
  pointers) are split into `DB` bytes so the label can be placed.

Every one of the 18 auto-disassemblies was verified by **reassembling the
`.MAC` with M80/L80 and diffing against the original `.COM` - all 20 bytes
identical**.  (The listing is a faithful, rebuildable disassembly, not just
a best-effort dump.)

### DOGFIGHT and SPACEWAR

These two have an unusual layout (a raw body meant to run at 0000H, not a
standard 0100H loader) and were disassembled by **hand-tuned per-program
scripts** kept in their folders (`DOGFIGHT/disasm_z80.py`,
`SPACEWAR/disasm_spacewar.py`).  Those add meaningful data-region labels
(sine tables, sprite frames, score digits, ...) that a generic pass can't
infer.

## Dazzler usage (TECH.DOC)

Each folder also has a **`TECH.DOC`** describing how that program drives the
Dazzler, produced by `dazanalyze.py` from the disassembly:

- **Video mode(s)** from the format register (`OUT 0FH`): bit 5 = X4/2K
  hi-res, bit 4 = colour -> 32x32 or 64x64 (16 colour), or 64x64 / 128x128
  (mono).
- **Base address** from the control register (`OUT 0EH`): bit 7 = display
  on/off, bits 0-6 = base >> 9.  Flags whether the base **changes during
  run** (page flipping / double-buffering) and whether the display is
  blanked.
- The I/O ports each program touches (Dazzler, JS-1 joystick, SDI, ...).

Values are recovered by tracking registers (`LD A,imm`, `OUT (C),r`,
`XOR A`, ...) into each port write.  A few programs compute the base at
runtime (DOGFIGHT, AMBUSH, TANKWAR - all double-buffered) and a few aren't
Dazzler programs at all (INIT = disk-init utility, SCREEN = text editor,
SDDRAW = SDI); those carry a hand-verified **NOTES** section.  Regenerate
with `python dazanalyze.py`.

## Re-running the tools

```
python disasm.py FILE.COM      ->  writes FILE.MAC beside it
python dazanalyze.py           ->  (re)writes every folder's TECH.DOC
```

Computed jumps / jump tables aren't traced (they land in the `DB` dump with
a note); hand-curate from the auto output for a polished, annotated listing,
as the DOGFIGHT / SPACEWAR scripts did.
