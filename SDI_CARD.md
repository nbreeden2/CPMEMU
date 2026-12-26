# CPMEMU Cromemco SDI

The Cromemco **SDI (Standard Display Interface)** is a two-board S-100
colour-graphics card. It reads a frame buffer out of memory by DMA and
makes an RGB picture from it. It is a big step up from the Dazzler:
up to 756x482, a 16-colour palette chosen from 4096 colours, two-page
windowing, mixed-resolution screens, and a hardware "auto-fill" mode.
The optional **48KTP** dual-port RAM board gives the SDI its own
memory for the picture, so a 48K picture can share the machine with
CP/M.

In cpmemu the card is `cromemco_sdi.c`. The picture is drawn by a
separate window program, `sdi-display.exe`, and the card streams the
frame buffer to it over TCP. The card was built from the *Cromemco SDI
Graphics Interface Manual* (1981). Version 1.8 corrected five places
where cpmemu did not match the manual (pixel order, status bits, the
12K picture size, the 48KTP's low 16K, and the dual-resolution strips).
See [`SDI_CONFORMANCE.md`](SDI_CONFORMANCE.md).

New to the card? Start with the [Quick start](#quick-start). The
numbered sections after it are the reference.

---

## Quick start

1. **Turn the card on in a profile.** It is off by default, and it
   shows nothing unless `SDI_HOST` names the display:

   ```ini
   SDI           = on          ; card at ports 80-83
   SDI_HOST      = 127.0.0.1   ; where sdi-display listens (needed for a picture)
   SDI_PORT_TCP  = 13752
   SDI_AUTOSTART = on          ; cpmemu starts sdi-display.exe for you
   SDI_48KTP     = 2           ; two 48KTP boards (0, 1 or 2)
   ```

   Four shipped profiles have these lines:

   - **imsai-sdi**: IMSAI 8080 with CP/M 2.2 on the FIF disks, the SDI,
     two 48KTP boards and the APU, with PXSHOW and its pictures on the
     hard disk I: (see [§10](#10-pictures-pxshow-pxsconv-and-pxs-files)).
   - **GameNight**: IMSAI 8080 with CP/M 2.2 on the FIF disks, plus
     the SDI, two 48KTP boards and the APU.
   - **cromemco-sdi**: Cromemco CP/M 2.2 on the 16FDC, with the SDI
     and two 48KTP boards.
   - **cdos-sdi**: Cromemco CDOS 2.58 on the 16FDC, with the SDI, two
     48KTP boards, and three disks made from Cromemco's own SDI
     floppies.

2. **The display.** With `SDI_AUTOSTART = on`, cpmemu starts
   `sdi-display.exe 13752`. To start it by hand instead, run it before
   cpmemu.

3. **Run something.** In GameNight, boot CP/M:

   ```
   MON> GO F800
   >BO
   A>B:TETRIS
   ```

   - **`B:TETRIS`**: Tetris on the SDI. The title screen lists the
     keys.
   - **`D:SDIMAND`**: a 16-colour Mandelbrot at 378x241, computed on
     the Am9511 APU. It needs the APU and a 48KTP board. `SDIMAND.DOC`
     on drive D: lists the options and the zoom keys.

   **Pictures.** In imsai-sdi, PXSHOW shows Cromemco `.PXS` pictures
   (§10):

   ```
   A>I:
   I>PXSHOW XMASTREE         (one picture; .PXS is assumed)
   I>PXSHOW SHOW.LST         (slide show; SPACE next, BACKSPACE back, ESC stop)
   I>USER 15
   I15>PXSHOW XMAS.LST /D8 /L   (52 vintage Christmas cards, 8 s each, looping)
   ```

   **Cromemco's own programs.** The cdos-sdi profile boots to the CDOS
   `A.` prompt. Drive A has the 1980 demonstration programs; drive B
   has the SDI Graphics Software and four pictures; drive C has MCAL,
   PRESENT and the C and FORTRAN graphics libraries:

   ```
   A.WEATHER                 (also MATH and HIROTL; BATCH DEMO runs all three)
   A.B:
   B.PIXLOAD NORMAN.PXS      (also GULFBOWL, LANDSCAP, ZOM11)
   B.SDIBAS                  (SDI BASIC; then ENTER "SDIDEMO.ASC" and RUN)
   B.C:PRESENT SHOW.LST      (slide show of the pictures; Space = next)
   B.C:MCAL                  (monitor calibration patterns; Ctrl-C exits)
   ```

   `SDIDEMO.ASC` and `SHOW.LST` are short files we added; `SDIDEMO.ASC`
   uses the call numbers in Cromemco's `SDILIB` library on the same disk. Cromemco's `COLOUR.ASC`
   was written for another version of SDI BASIC and draws nothing.

   **Colour bars without CP/M.** At `MON>`, before you boot:

   ```
   MON> LOAD rom\sdibars.hex
   Loaded 0100-024D, 334 bytes
   MON> GO 0100
   ```

   This draws 16 vertical colour bars (one per palette slot) in 48K
   nybble mode, then loops. Press Ctrl-\ to get back to `MON>`.

---

## Contents

1. [Configuration](#1-configuration)
2. [Modes](#2-modes)
3. [Port map](#3-port-map)
4. [Frame buffer layout](#4-frame-buffer-layout)
5. [48KTP dual-port RAM board](#5-48ktp-dual-port-ram-board)
6. [Colour Map](#6-colour-map)
7. [Limits of the emulation](#7-limits-of-the-emulation)
8. [The sdi-display program](#8-the-sdi-display-program)
9. [Wire protocol](#9-wire-protocol)
10. [Pictures: PXSHOW, pxsconv and .PXS files](#10-pictures-pxshow-pxsconv-and-pxs-files)
11. [References](#11-references)

---

## 1. Configuration

| Key | Default | Meaning |
|---|---|---|
| `SDI` | `off` | Install the card (ports 80-83). |
| `SDI_HOST` | (none) | IPv4 address where sdi-display listens. **Without it the card has no display:** it works on the bus, but nothing is drawn. |
| `SDI_PORT_TCP` | `13752` | TCP port where sdi-display listens. |
| `SDI_48KTP` | `0` | Number of 48KTP boards: 0, 1 or 2 (see [§5](#5-48ktp-dual-port-ram-board)). With 1 or 2 the card also uses port 40h. |
| `SDI_AUTOSTART` | `off` | `on` = cpmemu starts sdi-display.exe for you (needs `SDI_HOST` on this machine). |

At startup the card prints
`sdi: card registered, display target 127.0.0.1:13752, 48KTP=2`, or
`... no display configured ...` when `SDI_HOST` is missing. If the
display is not running, cpmemu prints
`sdi: cannot reach display at 127.0.0.1:13752 (will retry)` and
keeps trying every second.

`MON> CARDS` shows the card's state:

```
  Cromemco SDI           ports: 40 80-83  82h=C0 (on, 48K, nybble)  83h=00  48KTP:2(idle)  display: 127.0.0.1
```

`48KTP:2(idle)` becomes `(scanning)` while the SDI is showing a 48KTP
page (TP = 1).

---

## 2. Modes

Two bits of port 82h pick the mode: **S** (12K or 48K buffer) and
**F** (nybble or bit-mapped):

| Mode        | Buffer | Picture (W x H) | Colours |
|-------------|--------|-----------------|---------|
| Nybble 12K  | 12 KB  | 184 x 121       | 16 (4 bits a pixel) |
| Nybble 48K  | 48 KB  | 378 x 241       | 16 (4 bits a pixel) |
| Bit 12K     | 12 KB  | 368 x 242       | 2 (1 bit a pixel) |
| Bit 48K     | 48 KB  | 756 x 482       | 2 (1 bit a pixel) |

The table on page 15 of the manual gives 189 columns for 12K as well,
but its own memory maps (pages 16-17) give 92 picture columns, which is
what cpmemu draws. Cromemco's HIROTL demo labels the bit-48K screen
"482 (vertical) x 754 (horizontal)"; the buffer holds 189 x 4 = 756.

Where the buffer starts:

- **48K modes:** always `4000`. The buffer fills `4000-FFFF`.
- **12K modes:** `0000`, `4000`, `8000` or `C000`, picked by bits B
  and A of port 82h (address bits A15 and A14). **cpmemu only shows
  `4000-FFFF`, so a 12K picture at base `0000` shows as black.** Use
  base `4000` or higher.

Without a 48KTP board, a 48K picture *is* the memory at `4000-FFFF`,
which leaves no room for CP/M. A 48KTP board moves the picture off
the main memory (see [§5](#5-48ktp-dual-port-ram-board)).

---

## 3. Port map

| Port | Direction | Function |
|------|-----------|----------|
| 80h  | OUT       | Colour Map byte 1: red + slot number |
| 81h  | OUT       | Colour Map byte 2: blue + green |
| 82h  | OUT       | Control register (E S D R C F B A) |
| 82h  | IN        | Status: scan timing (VG VS HG ODD) |
| 83h  | OUT       | Second control register (AF IN PI TP) |
| 40h  | OUT       | 48KTP bank select (only with `SDI_48KTP` 1 or 2) |

Reads of 80h, 81h and 83h return `FF`.

### Port 82h OUT: control register

```
 D7 D6 D5 D4 D3 D2 D1 D0
  E  S  D  R  C  F  B  A
```

- **`E`** (D7): display enable. `0` = display off.
- **`S`** (D6): size. `0` = 12K mode, `1` = 48K mode.
- **`D`** (D5): halves the vertical resolution on real hardware.
  **Ignored by cpmemu.**
- **`R`** (D4): cuts the picture to 75% height on real hardware.
  **Ignored by cpmemu.**
- **`C`** (D3): key code, bit-mapped mode only. `0` = a 0 pixel uses
  Colour Map slot 0. `1` = a 0 pixel uses slot 1.
- **`F`** (D2): format. `0` = nybble-mapped (4 bits a pixel),
  `1` = bit-mapped (1 bit a pixel). With `F = 1`, the control area
  also picks hi-res or nybble for each strip of the screen (dual
  resolution; see [§4](#4-frame-buffer-layout)).
- **`B`** (D1): address bit A15 of the 12K base. Ignored in 48K mode.
- **`A`** (D0): address bit A14 of the 12K base. Ignored in 48K mode.

### Port 82h IN: status register

```
 D7 D6 D5 D4  D3 D2 D1 D0
 VG VS HG ODD  0  0  0  0
```

(Manual page 21. Before 1.8 cpmemu had these four bits in the reverse
order, in the low nybble.)

- **`VG`**: `1` during the visible part of each field (59.94 Hz).
- **`VS`**: a short `1` pulse at the start of vertical blanking. Wait
  for it before you change the Colour Map.
- **`HG`**: `1` during the visible part of each line (15.734 kHz).
- **`ODD`**: `1` during alternate fields.

The timing follows the PC's real-time clock, not the emulated CPU
clock. So a program polling for VS sees it about 60 times a second
at any CPU speed.

### Port 83h OUT: second control register

```
 D7 D6 D5 D4 D3 D2 D1 D0
  -  -  -  -  AF IN PI TP
```

- **`TP`** (D0): two-port. `1` = show a 48KTP page instead of main
  memory (see [§5](#5-48ktp-dual-port-ram-board)). With no 48KTP
  board fitted, TP = 1 copies CPU writes to `4000-FFFF` into the
  page that PI picks, for window mode.
- **`PI`** (D1): which page to show (page 0 or 1).
- **`IN`** (D2): window mode. The control area of page 0 picks, for
  each strip of the screen, whether page 0 or page 1 shows there.
  With `F = 0` both pages are nybble-mapped. With `F = 1`, page 0 is
  nybble-mapped and page 1 is bit-mapped hi-res.
- **`AF`** (D3): auto-fill, nybble mode only. A 0 nybble repeats the
  colour of the pixel to its left, so a program draws a filled shape
  by writing only its left edge. At the start of each line the
  colour is slot 0.

---

## 4. Frame buffer layout

The buffer is stored **in columns**. The byte for column `col` and row
`row` is at:

```
address = base + col * stride + row
```

where `stride` is 128 bytes (12K) or 256 bytes (48K). Only the first
121 (12K) or 241 (48K) rows of each column are shown.

- **Control area**: the first 3 columns of the buffer, in both
  sizes (384 bytes in 12K, 768 bytes in 48K). They are not drawn.
  Instead they control dual resolution and window mode.
- **Image area**: columns 3 onward. 12K has 92 image columns and 48K
  has 189.

How a byte turns into pixels:

- **Nybble-mapped**: one byte = 2 pixels side by side. The **low**
  nybble (D3-D0) is the left pixel and the high nybble (D7-D4) the
  right one (manual page 32). Each nybble is a Colour Map slot.
- **Bit-mapped**: one byte = a block 4 pixels wide and 2 pixels high.
  The top row is bits D0 D1 D4 D5, and the bottom row is D2 D3 D6 D7.
  A 1 bit uses slot 15, and a 0 bit uses slot 0 (or slot 1 when C is
  set).

**Control area bits.** The buffer's columns are grouped into strips
of 8, counted from the start of the buffer: strip `k` is columns
`8k` to `8k+7`. So the first strip holds only the 5 image columns 3-7
(the control columns take the rest), and 48K has 24 strips
(5 + 23 x 8 = 189 columns). Strip `k` is controlled by bit `k AND 7`
of control column `k / 8`, in the same row; bit 0 of column 0 is the
first strip (manual page 33). In bit-mapped mode (`F = 1`), a strip is
drawn hi-res only when its bit is 1; otherwise it is drawn as nybble
pixels at double size. **A full-screen hi-res picture therefore needs
all its control bits set.** In window mode the same bits (page 0's
control area) pick page 0 (`0`) or page 1 (`1`) for each strip.

---

## 5. 48KTP dual-port RAM board

On a real machine the SDI reads its picture out of main memory, which
steals bus cycles. Worse, a 48K picture *is* the memory at
`4000-FFFF`. Cromemco's **48KTP** ("48K Two-Port") board fixes both:
it is 48K of RAM with one port on the S-100 bus for the CPU, and a
cable straight to the SDI for the picture.

**Config.** `SDI_48KTP = 0 | 1 | 2` (default 0). `0` = no board; the
SDI shows main memory. `1` or `2` = that many 48K pages. Page 0 is
bank 5 and page 1 is bank 6.

**Banking.** The CPU reaches a page through the one-hot bank port
**40h**:

| OUT 40h | Bank | `4000-FFFF` is |
|---------|------|----------------|
| `20h`   | 5    | 48KTP page 0 |
| `40h`   | 6    | 48KTP page 1 |
| anything else (e.g. `01h`) | 0 | main memory |

The low 16K (`0000-3FFF`) is **always main memory** while a 48KTP page
is banked in, also with Cromemco banking (`CROMEMCO_BANK`) on: the
48KTP answers only at `4000-FFFF`, and bank 0's memory stays visible
below it (manual pages 34 and 57-58). Put the code that switches banks
there, because it has to stay mapped while `4000-FFFF` changes. Picking a page that isn't fitted gives main
memory. A reset puts bank 0 (main memory) back.

**TP picks what the SDI shows.** `TP = 1` (port 83h D0) shows a 48KTP
page. `TP = 0` shows main memory, as without a board. So a program
that draws in main memory with `TP = 0` (any 12K program, or anything
written before the 48KTP) still shows correctly with the boards
fitted. A 48KTP program must both bank a page in on port 40h (to write
it) *and* set `TP = 1` (so the SDI shows it).

**The page shown and the page written are separate.** With `TP = 1`,
the SDI shows the page that **PI** picks. That has nothing to do with
which page the CPU has banked in on port 40h. So a program can draw
the hidden page while the other one is shown, then flip PI
(double-buffering). With `IN` set as well, the two pages are combined
through page 0's control area (window mode).

**Streaming.** On every update, the card compares the page being
shown with what the display already has, and sends only the bytes
that differ. A still screen costs nothing, and a page flip costs only
the bytes that differ between the two pages.

**CDOS and Cromix.** The CDOS programs (WEATHER, PIXLOAD, SDI BASIC)
use the 48KTP this way. Cromix sets its machine up differently: its
SDI driver puts the 48KTP at `0000-BFFF`, and its programs use the SDI
at ports D4-D7. cpmemu's card is fixed at ports 80-83 and its 48KTP at
`4000-FFFF`, so Cromix graphics programs are not expected to work
(untested).

**Sharing port 40h.** Port 40h is also the bank port of Cromemco
banking (`CROMEMCO_BANK`, used by CDOS and Cromix) and of the Z80pack
MMU (`MMU`, CP/M 3).

- **Cromemco banking:** sharing is by design. A real Cromemco
  system sends every `OUT 40h` to every banked board. `IN 40h` returns
  the bank card's value, and `MON> CARDS` lists the port as
  `shared 40: ... [by design]`.
- **Z80pack MMU:** the combination runs, but cpmemu warns at startup
  (`bus: port 40 decoded by Cromemco SDI and Z80pack MMU ...`).

---

## 6. Colour Map

16 slots, each a 12-bit colour (4 bits each of red, green and blue).
Load a slot with two writes, **always 80h then 81h**:

```
80h:  RRRR SSSS      (red, slot number)
81h:  BBBB GGGG      (blue, green)
```

The 80h write picks the slot and red. The 81h write stores blue and
green, completing the slot. An 81h write without an 80h write just
before it is ignored. The manual says to change the Colour Map only
during vertical blanking (wait for VS) to avoid tearing.

In bit-mapped mode only slots 0 and 15 are used (slots 1 and 15 with
the C bit). A reset clears all 16 slots to black.

---

## 7. Limits of the emulation

- **No NTSC signal.** The picture is drawn straight into a window.
  The status bits still follow real NTSC timing.
- **No bus cycles stolen.** On real hardware the SDI's DMA slows the
  CPU. In cpmemu reading the picture costs the CPU nothing.
- **D and R bits ignored.** See [§3](#3-port-map).
- **Only `4000-FFFF` is shown.** See [§2](#2-modes).
- **Update rate.** The display gets at most about 30 updates a
  second. In window mode without a 48KTP it gets about 10.

`MON> SAVE` / `RESTORE` keep both control registers, the Colour Map
and, if they hold anything, the two 48KTP / window pages. Main
memory is in the normal RAM snapshot.

---

## 8. The sdi-display program

```
sdi-display.exe [-v|--verbose] [-k|--keep] [--dump FILE] [port]
```

| Option | Meaning |
|---|---|
| `port` | TCP port to listen on (default 13752). |
| `-v`, `--verbose` | Log the RESET and MODE messages. |
| `-k`, `--keep` | Keep the window open when cpmemu disconnects (by default it closes). |
| `--dump FILE` | When it exits, write the picture it was showing to FILE as a 24-bit BMP. For tests: `cpmemu/tests/sdi/sdipic.py` uses it. |

The window scales the picture to fit, with sharp (unsmoothed)
pixels, and keeps the shape of the current mode. It prints a line such
as `SDI mode -> 378x241 48K nybble` when the mode changes, and reopens
where you last left it.

---

## 9. Wire protocol

cpmemu connects to sdi-display. Every message is a 4-byte header
followed by `len` payload bytes. The header is `u8 'S'` (magic), then
`u8 cmd`, then `u16 len`. `len` and any offsets are **little-endian**.
Messages only go from the card to the display; the display never
replies.

| Cmd | Name    | Payload |
|-----|---------|---------|
| 01  | RESET   | none |
| 02  | MODE    | `u8 ctrl` (port 82h), `u8 ctrl2` (port 83h) |
| 03  | PALETTE | 48 bytes: 16 x `[r, g, b]`, each 0-15 |
| 04  | FRAME   | `u16 offset`, then bytes for the shown page (or window page 0) |
| 05  | FRAME1  | `u16 offset`, then bytes for window page 1 |

`offset` counts from `4000`. The display keeps its own copy of the
palette and the 48K buffer. It applies each FRAME at the offset and
redraws. When a display connects, the card sends RESET, MODE, PALETTE
and then the whole buffer.

---

## 10. Pictures: PXSHOW, pxsconv and .PXS files

A `.PXS` file is Cromemco's compressed SDI picture: what PIXSAVE saved
and PIXLOAD and PRESENT show (1980-82), under CDOS and Cromix only.
CPMEMU adds two programs for them:

- **PXSHOW.COM** (CP/M 2.2 and CDOS, Z80): shows one picture, or a
  slide show. It needs the SDI and a 48KTP board.
- **pxsconv** (`pxsconv.exe` in the package; Windows and Linux): makes
  `.PXS` files from ordinary pictures, and turns them back into PNG.

### Where they are

| Profile | Drive | What |
|---|---|---|
| imsai-sdi | `I:` (`disks\FIF\hd-SDI.unpacked`) | user 0: PXSHOW, `PXSHOW.DOC`, Cromemco's four pictures and nine of our own, `SHOW.LST`, `CROMEMCO.LST`, `OURS.LST`; user 1: `PXSHOW.MAC` with M80 and L80 to build it; users 2-7: Cromemco's CDOS SDI software (FORTRAN demos, MCAL, SDI BASIC, PIXSAVE, the graphics libraries), run under CP/M with CDOSX, and our CP/M PIXLOAD; each user has a `READ.ME`; user 15: 52 vintage Christmas cards, `XMAS.LST`, and PXSHOW again |
| cromemco-sdi | `B:` (`disks\CFDC\sdi_pxs_cpm_8.dsk`) | PXSHOW, `PXSHOW.DOC`, the 13 pictures, the lists |
| cdos-sdi | `C:` | `PXSHOW.COM` beside Cromemco's PRESENT |

CP/M 2.2 runs only programs in the current user area, so user 15 has
its own copy of PXSHOW. The Christmas cards are public domain, from
[Public Domain Pictures](https://www.publicdomainpictures.net/en/hledej.php?hleda=christmas);
`LICENSES\PICTURES.txt` credits every picture.

### PXSHOW

```
PXSHOW [d:]NAME[.PXS] [/options]     one picture
PXSHOW [d:]*.PXS [/options]          slide show: every match, in name order
PXSHOW [d:]NAME.LST [/options]       slide show: the pictures a list names

  /0  page 0 only (the default for one picture)
  /1  page 1 only (the second 48KTP board)
  /K  keep the Colour Map now loaded
  /G  grey Colour Map
  /Q  quiet
  /Dn slide show: the next picture every n seconds (/D alone: 5)
  /L  slide show: start again after the last
```

The picture stays on screen when PXSHOW returns to CP/M. A list has one
name a line, with or without `.PXS` and a drive (a name with no drive
is on the list's drive): Cromemco PRESENT's format, so its lists work
too. Up to 160 pictures.

| Key | Does |
|---|---|
| SPACE or RETURN | next picture (after the last, the show ends) |
| BACKSPACE or DELETE | the one before |
| ESC (or Ctrl-C) | stop; the picture stays up |

With two 48KTP boards PXSHOW loads the next picture into the page that
is not on screen while you look at the current one, then switches pages
in vertical blank: the change is instant. With one board (or `/0`,
`/1`) each picture loads straight onto the screen, as PRESENT does.
`/Dn` is timed by the SDI itself (the ODD status bit flips every field)
and counts from when a picture appears; with one board the loading time
adds to it. A picture that won't load is reported (`NAME.PXS: file not
found, skipped`) and the show goes on.

How it works: while a 48KTP page is switched in at `4000-FFFF`, the
BDOS is switched out ([§5](#5-48ktp-dual-port-ram-board)), so PXSHOW
keeps its code, stack, decode tables, an 8K file buffer and the slide
list below `4000h`. It decodes a buffer at a time, switching main
memory back to read the next 8K. Before decoding it checks that the
48KTP page is really there (otherwise it would decode over CP/M).

### pxsconv

```
pxsconv [options] PICTURE OUT.PXS     a picture (PNG JPG BMP GIF TGA) to PXS
pxsconv -d IN.PXS OUT.PNG             a PXS file back to a picture
pxsconv -i IN.PXS                     what is in a PXS file
```

| Option | Meaning |
|---|---|
| `-m nybble` | 378 x 241 in 16 colours (the default) |
| `-m bit` | 756 x 482 in 2 colours (Colour Map slots 0 and 15) |
| `--fit` / `--fill` / `--stretch` | whole picture with borders (default) / fill the screen, cropping / fill, changing the shape |
| `--dither fs` / `ordered` / `none` | Floyd-Steinberg (default), Bayer 8x8, or none |
| `--grey` | 16 greys instead of the best 16 colours |
| `--palette FILE` | use this Colour Map: 16 lines of three hex digits (red, green, blue, 0-F), slot 0 first |
| `--save-palette FILE` | write the Colour Map used |
| `--border RRGGBB` | colour of the `--fit` borders (default black) |
| `--preview FILE.PNG` | also write the picture as the SDI will show it |

The SDI's pixels are not square (378 x 241 on a 4:3 screen, each about
0.85 as wide as it is tall); pxsconv allows for that. It picks the best
16 colours (median cut, then k-means) and rounds them to the Colour
Map's 4 bits a channel. Give the `.PXS` an 8.3 name (`XMAS01.PXS`), as
CP/M needs. Some progressive JPEGs are refused ("Corrupt JPEG"): save
them as PNG first.

Files made by pxsconv load with Cromemco's own PIXLOAD as well.

### The PXS format

Worked out from Cromemco's PIXLOAD 0.29 for CPMEMU 1.9. A decoder written from it unpacks all four of Cromemco's
pictures (NORMAN, GULFBOWL, LANDSCAP, ZOM11) **byte-identical** to what
the real PIXLOAD 1.21 leaves in 48KTP memory in the emulator.

**What is stored:** the whole 48K of one 48KTP page, 4000h-FFFFh, in
memory order. Nothing is left out, so the control columns come with the
picture:

| Address | Holds |
|---|---|
| 40F1h | the port 82h byte (mode; C0h in NORMAN, C4h in LANDSCAP) |
| 40F2h | the port 83h byte |
| 40F8h-40FFh | Colour Map red: byte *i* low nybble = slot 2*i*, high nybble = slot 2*i*+1 |
| 41F8h-41FFh | Colour Map green, same order |
| 42F8h-42FFh | Colour Map blue, same order |

So one file can be any 48K mode: NORMAN is 378 x 241 in 16 colours,
LANDSCAP is 756 x 482 bit mode.

**Header, 834 (342h) bytes:**

| Offset | Size | Meaning |
|---|---|---|
| 000h | 1 | algorithm, always 3 (PIXLOAD refuses others: "Unmatched algorithms") |
| 001h | 1 | 14h in all four files; meaning unknown, PIXLOAD 0.29 ignores it |
| 002h | 1 | width in bits of a run count |
| 003h | 1 | the escape symbol |
| 004h | 255 | symbols 1-255 |
| 103h | 1 | symbol 0 |
| 104h | 255 | left child of nodes 1-255 |
| 203h | 32 | left-is-a-leaf bits for nodes 1-255 (MSB first) |
| 223h | 255 | right child of nodes 1-255 |
| 322h | 32 | right-is-a-leaf bits for nodes 1-255 |
| 342h | - | the coded data |

**Data:** a Huffman code, read MSB first, starting at node FFh. A 0 bit
takes the left child and a 1 bit the right; when the child is a leaf,
its number picks a symbol *s* from the symbol table and decoding starts
again at node FFh.

- *s* is not the escape: the next byte = previous byte + *s* (mod 256).
  The "previous byte" starts at 0.
- *s* is the escape: read a count *n* of the header's run width.
  *n* = 0 means the byte is previous + escape (a literal escape).
  Otherwise the previous byte repeats *n* times.

Decoding stops after 49,152 bytes. The file is padded to whole
128-byte records.

---

## 11. References

- *Cromemco SDI Graphics Interface Manual* (1981). Chapter 2 is the
  programming guide, with worked Examples 1-6 (colour map, high
  resolution, dual resolution, window mode).
- **CPMEMU source:** `cpmemu/src/cromemco_sdi.c` (the card) and
  `sdi-display/src/main.c` (the display program); `Demos/SDI-PXS`
  (PXSHOW) and `pxsconv/` (the converter); `cpmemu/tests/sdi/pxs.py`,
  the reference code for the PXS format.
