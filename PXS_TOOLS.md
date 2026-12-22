# PXS pictures on CP/M (plan for 1.9)

Status: 2026-12-22. Steps 0-6 done (1.9 packages built, not pushed).

## What we are making

1. **PXSHOW.COM** - one CP/M program (Z80) that shows Cromemco `.PXS`
   pictures on the SDI. It does the job of Cromemco's PIXLOAD (show one
   picture) and PRESENT (a slide show), which only run under CDOS and
   Cromix.
2. **pxsconv** - a stand-alone program for Windows and Linux that turns
   an ordinary picture (PNG, JPG, BMP, GIF) into a `.PXS` file, and a
   `.PXS` file back into a PNG.

Files written by pxsconv must also load with Cromemco's own PIXLOAD and
PRESENT, so the pictures work on a real Cromemco system as well.

Decisions taken (Neil, 2026-12-22): new names (not PIXLOAD/PRESENT);
one CP/M program for both jobs; Z80; this plan first.

## The PXS format

Moved to [SDI_CARD.md §10](SDI_CARD.md#10-pictures-pxshow-pxsconv-and-pxs-files)
when 1.9 was released.

## The plan

### Step 0 - version (done)

Bump `config.h` CPMEMU_VERSION to 1.9 and open "## 1.9 - not released
yet" in `packaging/CHANGELOG.md` (regenerate default.cnf and GUIDE
Appendix A, which carry the version).

### Step 1 - reference code in Python (done)

`cpmemu/tests/sdi/pxs.py`: decode and encode, plus raw 48K to PNG.
This is the yardstick the C converter and the Z80 program are checked
against.

The encoder: deltas between bytes, runs, then a Huffman code. It picks
the escape (a rare delta), the run width (tries 4-14 bits, keeps the
smallest file) and builds the tree. A Huffman tree over at most 256
symbols has at most 255 inner nodes, which is exactly the space the
format has (nodes 1-255, root FFh).

**Done** (2026-12-22): `cpmemu/tests/sdi/pxs.py` and `pxs_check.py`.
All checks pass: Cromemco's four files and five synthetic pages
round-trip, and all 14 files (ours and Cromemco's) load with
Cromemco's PIXLOAD 1.21 with the page, Colour Map and 82h/83h bytes
exactly as encoded. Our files come out a little smaller than
Cromemco's (NORMAN 6,144 bytes against 6,272). `pxs.render` draws a
page pixel-identical to sdi-display (NORMAN, LANDSCAP).

One thing learned: PIXLOAD copies a run with LDIR and a count of
*n*-1, so a run of 1 would copy 64K and wreck memory. Runs are always
2 or more.

Checks:
- the four Cromemco files decode as PIXLOAD does;
- decode(encode(x)) == x for those four and for test images;
- a file **we** encode loads with Cromemco's PIXLOAD in the emulator
  and gives the same 48K. That proves the encoder against the real
  thing, not just against our own decoder.

### Step 2 - pxsconv (Windows and Linux) (done)

**Done** (2026-12-22): `pxsconv/` (README.md has the options), built
by `pxsconv/build.bat` and by CMake on Linux; in both packages'
manifest; stb's notice in `packaging/licenses/stb.txt`.
`cpmemu/tests/sdi/pxsconv_check.py` (also a ctest) passes on Windows
and Linux: files byte-identical to `pxs.py`'s for Cromemco's four
pictures and the synthetic pages, `-d` identical to `pxs.render`, and
every option checked. To make byte-identical files possible, Huffman
ties now go to the lower symbol in both (pxs.py changed to match).
Real photos convert well (looked at by eye).

A C program in `pxsconv/`, one exe with no DLLs, built like the other
tools (Windows build.bat, Linux CMake/make; added to both packages).
Reads pictures with `stb_image.h` and writes PNG with
`stb_image_write.h` (both public domain, single header files).

```
pxsconv photo.jpg PHOTO.PXS           16 colours, 378 x 241
pxsconv -m bit photo.jpg PHOTO.PXS    2 colours, 756 x 482
pxsconv -d PHOTO.PXS photo.png        PXS back to a picture
```

What it does with a picture:
- **Size and shape.** The SDI's pixels are not square (378 x 241 on a
  4:3 screen: each pixel is about 0.85 as wide as it is tall), so it
  scales with that in mind. `--fit` (whole picture, borders in the
  background colour; default), `--fill` (fills the screen, crops),
  `--stretch`.
- **Colours.** Picks the best 16 colours for the picture from the
  SDI's 4,096 (4 bits each of red, green, blue); median cut, then a few
  rounds of k-means. `--grey` for 16 greys. `--palette FILE` to force
  a given set (for a slide show where every slide shares one map).
- **Dithering.** `--dither fs` (Floyd-Steinberg, default for photos),
  `--dither ordered`, `--dither none`.
- **Bit mode.** 756 x 482, two colours; threshold or dithered.
- Writes the control columns (82h/83h bytes, Colour Map) the way
  Cromemco's files have them, so PIXLOAD sets the mode and colours.
- Names: warns when the output name is not a CP/M 8.3 name.

Checks: same output as the Python encoder for the same picture and
settings; `-d` of the four Cromemco files gives the same pictures
sdipic gets from the emulator.

### Step 3 - PXSHOW, one picture (done)

**Done** (2026-12-22): `Demos/SDI-PXS/` (PXSHOW.MAC, build.bat via
CPMEMUTK, README.md). PXSHOW.COM is 1,775 bytes. Besides the options
below it has `/0` and `/Q` (quiet), and checks the 48KTP page exists
before decoding (else it would decode over CP/M). Tested by
`cpmemu/tests/sdi/pxshow_check.py`: under IMSAI CP/M with two 48KTP
boards (eight pictures byte-exact, /1 /G /K /Q, eight error cases
with CP/M surviving each), with one board (/1 refuses), and under
CDOS. At 4 MHz under CDOS: NORMAN 3.7 s (Cromemco's PIXLOAD 1.21:
14.7 s), GULFBOWL 12.7 s (PIXLOAD 9.1 s); the decoder could be made
faster if that matters.

Found on the way, not ours: Cromemco's PIXLOAD **0.29** (cdos-sdi
drive A, the one PRESENT runs) never finishes with `CPU_SPEED = 4`; it
starts by timing a loop against TUART timer interrupts. Unthrottled
(the cdos-sdi profile sets no CPU_SPEED) it works. Not looked into.

```
PXSHOW NORMAN           .PXS is assumed; picture stays up, back to CP/M
PXSHOW NORMAN /1        load into page 1 (second 48KTP board)
PXSHOW NORMAN /K        keep the current Colour Map
PXSHOW NORMAN /G        standard grey Colour Map
```

How it works:
- The 48KTP page sits at 4000h-FFFFh; while it is switched in, CP/M's
  BDOS (high memory) is switched out. Only the low 16K stays (manual
  pp.34, 57-58), so PXSHOW keeps its code, stack and file buffer below
  4000h.
- It reads the file in blocks (about 8K) into that buffer, switches the
  page in (OUT 40h: 20h = page 0, 40h = page 1), decodes the block,
  switches main memory back (OUT 40h,01h), reads the next block, and so
  on. Any file size works; the decoder keeps its place between blocks.
- Then it loads the Colour Map from the control columns and writes
  82h/83h, during vertical blank (port 82h status VS).
- The Huffman decode itself follows the format above; written fresh in
  Z80 (EXX keeps the picture pointer and last byte in the second
  register set, LDIR does the runs).

Checks: for all four Cromemco pictures, the 48K PXSHOW leaves is
byte-identical to what PIXLOAD leaves (the emulator snapshot test used
for the format work), plus sdipic picture cases.

### Step 4 - PXSHOW, slide show (done)

**Done** (2026-12-22): PXSHOW.COM is now 3,456 bytes (ends 0E19h,
below the tables at 1000h). As planned, plus: BACKSPACE or DELETE goes
back, ESC or Ctrl-C stops; `/D` alone is 5 seconds; `/0` or `/1` keeps
a show to one page; a picture that won't load is reported and skipped
(`NAME.PXS: file not found, skipped`). A wildcard show is sorted by
name. The slide list (up to 160) sits at 3880h-3FFFh. `/Dn` is timed by
the SDI's ODD status bit (flips every field), counted while waiting and
while decoding, so with two boards a picture stays up n seconds
however long the next one takes to load; with one board the load time
adds to it. Keys come through BDOS 11 + BDOS 1 (both CP/M 2.2 and
CDOS); BDOS 6 is avoided because CP/M 2.2's BDOS 11 keeps the key it
saw. Tested in `pxshow_check.py` (IMSAI two boards, one board, CDOS,
and Cromemco's SHOW.LST); at 4 MHz with two boards SPACE shows the
next picture in 0.4 s, against 2.7 s for a small picture on one board.
Not done: PRESENT's arrow keys (an ANSI arrow starts with ESC) and its
-start/-end options.

```
PXSHOW SHOW.LST         a list file: one picture name per line
PXSHOW *.PXS            every matching picture on the drive
PXSHOW SHOW.LST /D5     move on by itself every 5 seconds
PXSHOW SHOW.LST /L      start again after the last one
```

- Keys: SPACE or RETURN = next, BACKSPACE = back, ESC = stop (the last
  picture stays up).
- **With two 48KTP boards** (`SDI_48KTP = 2`), it loads the next slide
  into the page that is not on screen while you look at the current
  one, then switches to it in vertical blank: the change is instant.
  With one board it loads straight into page 0, as PRESENT does.
- The list format is PRESENT's (names with or without .PXS), so
  Cromemco's slide lists work too.

### Step 5 - disks, profiles, tests (done)

**Done** (2026-12-22), Neil's choice: a new IMSAI profile, `imsai-sdi`
(SDI, two 48KTP boards, APU, front panel), with its own drive map
`disks/FIF/diskmap-sdi.json` (A: CP/M, B: SDI-Tetris, D: SDI-Mandel,
I: a new hard disk `hd-SDI.unpacked`: PXSHOW, its pictures and lists
in user 0, its source with M80/L80 in user 1). Also: cromemco-sdi gets
drive B `sdi_pxs_cpm_8.dsk` (via a new `CFDC.disks-sdi.cnf`), cdos-sdi
drive C gets PXSHOW.COM; both welcome texts name PXSHOW. Our own
pictures (answer to open question 1, for now): nine drawn by
`Demos/SDI-PXS/pictures/makepics.py`; Neil is converting Christmas
photos to add. Added the same day: 52 vintage Christmas cards, public
domain from publicdomainpictures.net (Neil, 2026-12-22; one duplicate
removed; the JPEGs are not in git), by `pictures/makexmas.py` ->
`pictures/xmas/XMAS01-XMAS52.PXS`, on hd-SDI in user 15 with XMAS.LST
and a PXSHOW.COM; credited in `packaging/licenses/PICTURES.txt`; sdipic
PXCARDS. `Demos/SDI-PXS/make_disks.py` makes all the disks.
Tests: sdipic PXNORMAN (same picture as PIXLOAD's NORMAN), PXXMAS,
PXSLIDES (two-page flip); boot_smoke imsai-sdi (new), cromemco-sdi and
cdos-sdi look for the files.

Plan as written:

- PXSHOW.COM, the four Cromemco pictures, some pictures of our own made
  with pxsconv, and a SHOW.LST, on:
  - an IMSAI CP/M FIF disk (`.unpacked`) for the IMSAI SDI setups;
  - the Cromemco CP/M 2.2 disk set of the cromemco-sdi profile
    (cpmtools, as for the cdos-sdi disks).
- Welcome text of the SDI profiles names PXSHOW.
- sdipic cases: PXSHOW NORMAN (must match the PIXLOAD case's picture),
  a pxsconv picture, and the slide show's two-page flip.
- boot_smoke: the files are on the disks.

### Step 6 - docs and release

- SDI_CARD.md: a "Pictures" section (PXSHOW, pxsconv) and the format
  above (moved there from this file).
- GUIDE.md: SDI demo rows.
- `pxsconv/README.md`: the converter's options.
- CHANGELOG 1.9.
- Both packages built and tested from a clean unzip. No push until Neil
  has tried it.

## Open questions (can wait until the step that needs them)

1. Which pictures of our own to ship (step 5). They must be free to
   share; Neil's own photos would be best.
2. Should pxsconv also write 12K-mode pictures? PXS is a 48K format
   (PIXLOAD writes 4000h-FFFFh), so 12K would need its own format:
   proposed **no**.
3. The Cromix half of Cromemco's PIXLOAD (`.BIN`) is out of scope, as
   Cromix SDI isn't emulated.

## Licensing

PXSHOW and pxsconv are written from scratch from the format described
here; no Cromemco code is copied. The four Cromemco pictures already
ship on the cdos-sdi disks. stb_image / stb_image_write are public
domain (or MIT, at the user's choice).
