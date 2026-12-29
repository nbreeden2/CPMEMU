# Processor Technology VDM-1 Video Card - Spec and Design

Status: **all six phases done** (2026-12-28): card core, vdm-display,
keyboard, the machine, CUTS and the MCP tools: `cpmemu/src/proctec_vdm.c`,
`cpmemu/src/tarbell.c`, `cpmemu/src/proctec_cuts.c`, `vdm-display/`,
`rom/cuter-vdm.asm`, keys `VDM`, `VDM_BASE`,
`VDM_PORT`, `VDM_VIDEO`, `VDM_CURSOR`, `VDM_CONTROL`, `VDM_CHARSET`,
`VDM_KBD`, `VDM_KBD_PORT`, `VDM_KBD_BACKSPACE`, `VDM_HOST`, `VDM_PORT_TCP`, `VDM_AUTOSTART`,
`TARBELL`, `TARBELL_BASE`, `TARBELL_ROM`, `TARBELL_DISKS_DIR`,
`TARBELL_DRIVE_A..D`, `CUTS`, `CUTS_PORT`, `CUTS_SPEED`,
`CUTS_TAPE1`, `CUTS_TAPE2`, `CUTS_TAPES`, profiles `altair-vdm` and
`altair-vdm14`, tests `cpmemu/tests/vdm/vdm_core.py`, `vdm_picture.py`,
`vdm_keys.py`, `vdm_boot.py`, `cuts_tape.py` and `vdm_mcp.py`; the
control-port method `vdm.state` and the MCP tools `vdm_text` and
`vdm_screenshot`. The
doc also covers a second card the VDM machine wants, the **CUTS
cassette interface** (section 5). Neil answered the questions in
section 13 on 2026-12-28; the choices they settle are now marked
**(decided)**. The few marked **(proposed)** were not asked on their
own and may still change during the work. There is no real VDM-1 to
test against, so items marked **[VERIFY]** are settled from MAN, the
schematic, z80pack and the period software as each phase reaches them.

Companion documents: [VIO_CARD.md](VIO_CARD.md) (the IMSAI VIO, the
closest relative: a memory-mapped text card with a window and a
keyboard), [SDI_CARD.md](SDI_CARD.md) and the Dazzler (the other
memory-watching display cards), and [COMPANIONS.md](COMPANIONS.md)
(how companion programs start and where their windows open).

Sources, kept in `VDM\` (untracked, like `VIO\` and `Digitalker\`):

| Short name | File or place | Notes |
|---|---|---|
| MAN | `manual\vdm1-revE.pdf`, *VDM-1 Video Display Module* (Processor Technology, (c) 1976, Rev E, sixth printing) | 111 pages, scanned with a rough text layer (`manual\vdm1.txt`). Port and address map (Fig. 2-11), switch options (Table 3-1), theory of operation (section III), the three character ROMs (Fig. 3-1A/B/C). The main hardware source. From deramp.com |
| SCH | `manual\vdm1-revE-schematic.pdf`, `manual\vdm1-errata.pdf` | Rev E schematic, Rev A-D errata. Not read yet |
| PE | `manual\vdm1-review-PE-1976.pdf` | *Popular Electronics* review, Oct 1976 |
| MOT | `MCM657x.pdf`, Motorola data sheet DS 9330 R1, *MCM6570-MCM6579 row select character generators* ((c) 1975) | Fig. 18-20: the MCM6574, MCM6575 and MCM6576 patterns, dot by dot. Read by machine into `charsets\mcm657x.json` (see `charsets\README.txt`); the 6574 reading matches z80pack's table on all 128 characters |
| ZP | z80pack `iodevices/proctec-vdm.c`, `proctec-vdm.h`, `proctec-vdm-charset.h` | Udo Munk's VDM-1 emulation (2017), MIT licence. The character ROM (MCM6574) was "taken from the manual". Full clone in `zp-src\` |
| ZPA | z80pack `altairsim`: `cpm22vdm`, `cpm14vdm`, `conf/system.conf` (MEMORY 10), `srcsim/simio.c`, `srcsim/simmem.h` | z80pack's Altair with a VDM: Tarbell FDC, CUTER ROM, keyboard on ports 04/05 |
| ZPT | z80pack `iodevices/tarbell_fdc.c` | Tarbell 1011D single-density FDC with its 32-byte boot ROM, MIT licence |
| CUT | z80pack `altairsim/roms/cuter-mits.asm`, `.hex` | CUTER 1.3 (c) 1977 Software Technology Corp., changed by Udo Munk for MITS cards: VDM at C8/CC00, keyboard on a MITS PIO at 04/05 |
| ZPD | z80pack `cpm22-vdm.dsk`, `cpm14-vdm.dsk`, `vdm-stuff.dsk` | CP/M 2.2 and 1.4 with a Tarbell BIOS and VDM console (48K), and the VDM games with source |

---

## 1. Goal

An emulated Processor Technology VDM-1: a memory-mapped 64 x 16 text
video board with no firmware of its own. Programs write characters into
1K of screen RAM at CC00 and set scrolling through one output port, C8.
The board shows them on a monitor. Here the monitor is a new companion
program, **vdm-display**, in the style of vio-display.

The VDM-1 (1976) was the first popular S-100 video board, and the
display of the Sol-20. Much early hobby software writes to it directly:
PONG, LIFE, TARGET, CHASE and DEFLECT on z80pack's `vdm-stuff` disk all
come with their source. It is the Altair-side counterpart of the VIO:
the VIO completes "an IMSAI as IMSAI sold it", the VDM-1 completes "an
Altair with a screen".

Why this card: it is small and well documented, z80pack gives an
MIT-licensed reference to check against, and most of the vio-display
work carries over.

---

## 2. The board

### 2.1 Memory map

The board answers a 1K block of memory and one I/O port (MAN Fig. 2-11,
section 3.1.8).

| Address | Size | What |
|---|---|---|
| CC00-CFFF | 1K | Screen RAM, eight 1 x 1024 bit RAMs (IC41-IC48). 16 lines of 64 characters, line by line |
| Port C8 (C8-CB) | 1 | Output: the scroll and blanking byte (2.2). Input: two status bits (2.3). IC29 compares only A2-A7, so the board answers all four ports C8-CB; cpmemu claims all four |

Both are set by the ADDRESS SELECT jumpers into one 74LS85 comparator
(IC29), which compares A10-A15: for memory, with SINP and SOUT low, it
compares the page; for I/O, the six high bits of the port. So memory
moves in 1K steps and the port in steps of 4 (its two low bits must be
zero). CC00 and C8 are the "standard" settings, and every program in
section 11 assumes them.

Memory addresses (Fig. 2-11): A15-A10 select the board, A9-A6 the
memory line (0-15) and A5-A0 the character (0-63). The character
position always matches the screen column; which screen row shows a
memory line depends on the port byte.

A CPU access to screen RAM takes one wait state (XRDY, IC38), and
blanks the character being drawn at that moment (a short dark streak,
MAN III-8).

### 2.2 The port byte (output)

| Bits | Name (Fig. 2-11) | Meaning |
|---|---|---|
| 7-4 | First Displayed Screen Position | The screen row where the picture starts. Rows above it are black (the "window shade") |
| 3-0 | Beginning Display Line Absolute Address | The memory line shown in the first displayed row |

Each displayed row shows the next memory line, wrapping from line 15 to
line 0. So screen row *y* shows memory line (B + *y* - F) mod 16 for
*y* >= F, and black for *y* < F, where F is bits 7-4 and B is bits 3-0.

This follows MAN 2.7.4 **(decided)**: changing F moves the picture up
and down "with a black area above it", and "the first line on display,
regardless of its
vertical position on the screen, should remain the same". z80pack shows
memory line (B + *y*) mod 16 instead, so with F not zero it draws a
different line at the top of the picture. All the software in section
11 writes F = 0, where the two agree.

Writing the port is the only way to scroll. CUTER scrolls by writing a
new B after each line feed at the bottom.

At power-on the latches IC31 and IC32 hold whatever they wake up with;
the emulator starts them at 00 **(proposed)**.

### 2.3 The status bits (input)

The board drives two bits of the data-in bus when the CPU reads its port
(MAN III-8, III-9):

| Bit | Name | Meaning |
|---|---|---|
| 0 | STATUS | A one-shot (IC30, IC25, Q1) fired by every write to the port. It reads 1 for 0.25 to 0.5 seconds after the write, then 0. Software uses it to scroll at a slow, even rate without timing loops |
| 1 | SCAN ADVANCE | 1 while the beam is just to the right of the right-hand margin. Software that writes only then gets a picture without streaks |

The other six bits are not driven by the board **[VERIFY]** in the
schematic. cpmemu returns 1s for undriven bits, as on a bus with
pull-ups. STATUS can also be jumpered to a vectored-interrupt line;
cpmemu does not model that (section 12).

z80pack does not model the status bits: nothing answers a read of C8.
None of the programs in section 11 reads the port **[VERIFY]**, but
period scrolling routines did.

### 2.4 Characters, cursor and the switches

Each character is a 7 x 9 dot pattern in a cell 9 dots wide and 13 scan
lines high. The cell has one blank spacer line, then 12 lines from the
character ROM. The 16 x 64 picture is 576 dots by 208 lines (MAN I-1,
III-1).

**The character ROM** (IC4) takes the low seven bits of the RAM byte:
128 characters, the full ASCII set with lower case, plus the control
characters. Three ROMs were offered (MAN Fig. 3-1A/B/C): MCM6574,
MCM6575 and MCM6576. All three have the same letters and digits; they
differ in codes 00-1F and in up to four symbols:

| ROM | Codes 00-1F | Other differences |
|---|---|---|
| MCM6574 | Graphics symbols (boxes, arrows, a clock face and others) | `#` at 23, `^` at 5E, `~` at 7E; `{` (7B) has three-dot ends |
| MCM6575 | Two-letter control-code names in small letters (NU, SH, SX, EX ...) | `{` has two-dot ends; the rest as the 6574 |
| MCM6576 | The 6574's graphics symbols | A pound sign at 23, an up-arrow at 5E, an overline at 7E; `{` has two-dot ends |

In all three, seven characters with descenders are drawn three lines
lower: `,` `;` g j p q y (2C, 3B, 67, 6A, 70, 71, 79). z80pack carries
only the 6574, as 128 cells of 9 x 13 dots. The 6574 is the ROM used in
MAN's test figures, and the emulator's default. The emulator offers all
three with the `VDM_CHARSET` key **(decided)**; the patterns come from
the Motorola data sheet (MOT), read by machine and checked against
z80pack's 6574 dot for dot.

**Bit 7** of the RAM byte is not sent to the ROM. It is the **cursor**:
when set, the character cell is shown in inverse video (MAN III-4, I-1
"video inversion block cursor ... programmable for each character
location"). CUTER marks its cursor this way, and games use bit 7 for
inverse characters. A blink oscillator with a nominal 0.5 second
period can make the cursor blink.

**The switches** SW1-SW6 (MAN Table 3-1) set these options for the
whole board:

| Switches | Settings |
|---|---|
| SW1, SW2 | Off/Off: no picture. Off/On: normal video (white on black). On/Off: reverse video (black on white). On/On: not allowed |
| SW3, SW4 | Off/Off: no cursor (bit 7 does nothing). Off/On: blinking cursor. On/Off: steady cursor. On/On: not allowed |
| SW5, SW6 | Off/Off: no characters at all, only cursor blocks; CR/VT blanking on. Off/On: control characters blank; CR/VT blanking on. On/Off: control characters shown; CR/VT blanking on. On/On: control characters shown; CR/VT blanking off |

**CR/VT blanking.** When it is on, a carriage return (0D) blanks the
rest of its row, and a vertical tab (0B) blanks the rest of its row and
every row below it. The CR or VT character itself is not blanked. The
board decodes a control character as bits 5 and 6 both zero, so it
treats codes 80-9F (control codes with the cursor bit set) the same way.
Software used this to clear the end of a line or of the screen by
writing one byte.

MAN's final test settings, and the emulator's defaults **(decided)**,
are SW2, SW3, SW5 and SW6 on: normal video, a steady cursor, control
characters shown and no CR/VT blanking. That is the picture z80pack
draws.

### 2.5 Timing

| Item | Value (MAN III-1) |
|---|---|
| Dot clock | 14.318 MHz crystal |
| Character clock | Dot clock / 9, about 1.59 MHz |
| Characters per scan | 102 periods, 64 shown |
| Horizontal | 64 us a scan, about 15.7 kHz |
| Picture | 16 rows x 13 scans = 208 lines shown |
| Vertical | 60 Hz (a 50 Hz change is described in MAN 2.7.7) |
| Output | EIA composite video, 75 ohm |

Software sees the timing only through the two status bits.

### 2.6 No keyboard

The VDM-1 has no keyboard input. A Sol-20 has a parallel keyboard
built in; an Altair or IMSAI owner added one on a parallel card. z80pack
puts a parallel keyboard at **ports 04 (status) and 05 (data)**, on a
MITS 88-PIO as in CUTER-MITS. Status bit 0 is **0 when a key is ready**
(active low), and reading port 05 takes the key. The z80pack CP/M BIOS,
CUTER-MITS, LIFE and DEFLECT all read the keyboard there.

---

## 3. The machine around it

The VDM-1 has no firmware, so it needs software that knows about it.
z80pack's VDM machine (ZPA, "MEMORY 10", run with `-R`) is:

| Range or port | z80pack MEMORY 10 |
|---|---|
| 0000-001F | Tarbell 1011D boot ROM, shown at power-on and reset until the CPU reads above 001F |
| 0000-BFFF | RAM. A 48K CP/M ends at BFFF |
| C000-C7FF | ROM, CUTER (`cuter-mits.hex`) |
| C800-CBFF | RAM, CUTER's variables and stack |
| CC00-CFFF | VDM-1 screen RAM |
| D000-FFFF | RAM |
| Ports 04/05 | Parallel keyboard |
| Port C8 | VDM-1 |
| Ports F8-FC | Tarbell 1011D floppy controller |
| Ports 06/07 | 88-ACR cassette interface: CUTER-MITS's tape (section 5 replaces it with CUTS) |
| Ports 00/01, 12/13 | 88-SIO and 88-2SIO B: CUTER's serial "pseudo ports" |
| Boot | C000 (CUTER) |

**CUTER** (Software Technology Corp., 1977) is the Sol's monitor in a
form for other S-100 machines. Its VDM driver handles cursor movement,
clear screen, scrolling and escape sequences. Cursor keys are control
keys: ^W up, ^A left, ^S right, ^Z down, ^N home, ^K clear screen. The
CP/M BIOS does not drive the VDM itself: its CONOUT calls CUTER's
output entry at C019 (`OUTADDR EQU 0C019H`). So CUTER must be in ROM and
must have run first, to set up its variables at C800.

**The Tarbell 1011D** is a single-density 8-inch controller (FD1771) at
ports F8-FC with a 32-byte boot ROM that shows at 0000 until the CPU
reads above 001F. The ROM reads track 0 sector 1 into 0000 and jumps
into it. Its disks are 77 tracks x 26 sectors x 128 bytes, the same
256,256-byte images FIF uses.

**CUTER reads the sense switches** (`IN FF`) when it starts: bits 0-1
pick its output pseudo port and bits 2-3 its input pseudo port, and 0
means the VDM and the keyboard. So a VDM profile sets `SWITCHES = 00`.
With other switch settings CUTER talks to a serial port instead and the
VDM stays dark. Its only use of the tape port at start is `OUT 06`
(turn the tapes off), which is harmless with no tape card fitted.

**Booting, as z80pack does it.** The machine starts at C000. CUTER
clears the screen and shows its `>` prompt on the VDM. The front
panel's RESET then starts the CPU at 0000, where the Tarbell ROM shows,
and the ROM boots CP/M from drive A. (This doc first said `EX 0`, CUTER's
EXEC command, does it. It does not: CUTER's own fetches above 001F have
already switched the ROM off, so 0000 is RAM by then. z80pack's `-R`
starts at the CUTER ROM and RESET goes to 0000.) The BIOS prints its
sign-on through CUTER, and from then on the VDM is CON: and the parallel
keyboard is the console keyboard.

As built: power-on starts at `AUTOSTART`; with the Tarbell ROM fitted,
RESET (MON> `RESET`, the panel's RESET, `cpu.reset`) starts at 0000
instead (`machine_reset_pc`), so MON> `RESET` then `GO` boots CP/M. CUTER
reads its sense switches, so the profile also fits the CP-A (`CPA = on`,
`SWITCHES = 00`).

**CP/M 1.4 needs a machine without CUTER.** The boot sector of
`cpm14-vdm.dsk` loads 51 sectors at A900-C27F, over CUTER's ROM at C000,
and its BIOS drives the VDM itself. z80pack runs it on its default
memory map, with no CUTER. So it has a profile of its own,
`altair-vdm14`: no ROM key, `AUTOSTART = 0000`, RAM up to CC00. It boots
by itself from the Tarbell ROM and asks `HOW MANY DISKS?`.

**cpmemu had no Tarbell controller** (before phase 4). Its disk
controllers were FIF, the 88-DCDD, the Cromemco floppy controllers and
the WDI, and none of the z80pack VDM disks boots on them. And every stock cpmemu CP/M is bigger than
51K, so it would sit on top of the VDM's RAM at CC00. Section 4 sets out
the choices.

---

## 4. Which machine

**Option T - the z80pack machine (decided).** Add a small **Tarbell
1011D** card (z80pack's `tarbell_fdc.c` is about 500 lines, MIT) and
ship CUTER-MITS, so `cpm22-vdm.dsk` and `cpm14-vdm.dsk` boot **as they
are**, as the VIO decision did with z80pack's disks. A new profile,
`altair-vdm`, is an Altair with a VDM, the parallel keyboard, the
Tarbell card, CUTER and (optionally) the Altair front panel. The Tarbell
card joins the disk controllers that cannot be on together (FIF, DCDD,
CFDC). Cost: a fourth disk controller, about one more phase. It also
brings the Tarbell, a runner-up in the card survey, for free. The CUTS
tape card (section 5) goes beside it, for CUTER's tape commands; it
does not replace it.

**Option F - a VDM on an existing machine.** Keep a serial console and
use the VDM as a second screen, for the games on `vdm-stuff`. This needs
a CP/M of 51K or less, made with MOVCPM and SYSGEN on the FIF or DCDD
disks; no such build is in the corpus today. On an IMSAI, the keyboard
at 04/05 clashes with the SIO-2's channel B, so the profile would be an
Altair (88-2SIO at 10-13, DCDD at 08-0A). No new disk controller, but a
new hand-made CP/M, and no CP/M console on the VDM.

**Option C - card first, machine later.** Phases 1-3 (card, window,
keyboard) work under either option and can be tested from MON> with
`DE`/`OU`. The choice between T and F can wait until phase 4.

**Decided 2026-12-28: T, in C's order**: build the card, window and
keyboard first, then the Tarbell card and the profile.

---

## 5. The CUTS cassette card

CUTER is a tape operating system first: its GET, SAVE, XEQ and CAT
commands, and the RDBLK/WRBLK and byte-level entry points that
programs call, all drive a cassette interface. Processor Technology's
own one is **CUTS**, the Computer Users Tape System, and nearly all
Processor Technology software (BASIC/5, Extended BASIC, the assembler,
games) was sold on CUTS cassettes. This section adds CUTS as a second
new card **(Neil, 2026-12-28)**, so CUTER's tape commands work and the
cassette software can be loaded.

**CUTS does not replace the Tarbell.** A cassette holds files in
sequence and cannot hold or boot a CP/M disk. The VDM machine of
section 4 needs the Tarbell for CP/M and CUTS for CUTER's tapes: two
new cards.

Sources, added to `VDM\cuts\` (untracked):

| Short name | File or place | Notes |
|---|---|---|
| CMAN | `cuts-assembly.pdf`, *CUTS Assembly and Test Instructions* (Processor Technology, 1977), text in `cuts-assembly.txt` | Port selection, data rates, theory of operation, schematic. From bitsavers |
| CSCAN | `cuts-scan.pdf` | A second scan of the CUTS manual, from deramp.com (no text layer) |
| SMAN | `solos-cuter.pdf`, *SOLOS/CUTER User's Manual* (M0100, 1977), text in `solos-cuter.txt` | The tape commands, the tape header, RDBLK/WRBLK, the unit and speed bits |
| SVT | `solace_tape.txt`, from sol20.org's Solace page | Jim Battle's .SVT virtual tape format, also read by MAME (`sol_cas.cpp`) |

### 5.1 The board

CUTS is a UART, a Kansas City Standard modem and two motor relays on one
S-100 card. It records at **1200 or 300 bits per second**, chosen by
program, as Manchester-coded 1200 and 2400 Hz tones: "CUTS/Byte/Kansas
City Standard compatible" (CMAN 1.2.1). Each byte is a start bit, eight
data bits and two stop bits: 11 bits, about 109 bytes a second at 1200
and 27 at 300. One input and one output serve both recorders; the two
relays start and stop the recorders' motors through their remote jacks.

It answers **two ports**. Seven DIP switches set A1-A7 (CMAN 3.2):
S1-1 is A1, the least significant, S1-7 is A7, and a closed (ON) switch
is a 1. So the pair starts on any even port from 00 to FE, and A0 picks
status (even) or data (odd). "All Processor Technology software is
written for a CUTS port assignment of FA (hex). To configure your CUTS
for this port, set Switch No. 2 (S1-2) to OFF and Switch No's. 1 (S1-1)
and 3 through 7 (S1-3 through S1-7) to ON" (CMAN III-1): switches
7..1 = 1111101, A7-A1, which with A0 = 0 is FA. Status is FA, data FB,
the same ports as the Sol-20's built-in tape interface. Every I/O access to the card takes one
wait state.

| Port | Read | Write |
|---|---|---|
| Base (FA) | UART status (below) | Control latch, bits 4-7 (below) |
| Base+1 (FB) | Received byte (clears data ready) | Byte to record |

**Status (read)**, from the CMAN schematic (read by Neil, 2026-12-28).
The names in brackets are CUTER's, from the lines z80pack commented out
as "PROCTEC CUTS", and they agree:

| Bit | Schematic (CUTER) | Meaning |
|---|---|---|
| 7 | TBRE (TTBE) | 1 = transmitter buffer empty, ready for the next byte |
| 6 | DR (TDR) | 1 = a received byte is waiting |
| 5 | open | Not driven |
| 4 | OE (TOE) | 1 = overrun: a byte arrived before the last was read |
| 3 | FE (TFE) | 1 = framing error (no stop bit) |
| 2-0 | open | Not driven |

The open bits are not connected to the DI bus drivers, so they read
whatever the bus floats to; cpmemu returns 1s for them, as for any
undriven bit. CUTER's z80pack build reads an 88-ACR instead, whose data
ready is active low (its `CMA` before `ANI TDR`); CUTS bits are active
high.

**Control (write).** D4-D7 go to the status latch U13, a 74LS175
(CMAN 5.2: "one output turns one recorder motor on and off, another
turns a second recorder motor on and off, a third selects a low data
rate, and the fourth selects a high data rate"). In the schematic (read
by Neil, 2026-12-28) the "low" and "high" rate selects are the two
outputs of **one** flip-flop: 1Q (pin 2) selects HI/1200 and /1Q
(pin 3) selects LO/300, into a 4019 AND-OR selector that picks the
clock. So the speed is a single bit, and the two settings are always
exclusive.

| Bit | Meaning |
|---|---|
| 7 | 1 = tape unit 1 motor on |
| 6 | 1 = tape unit 2 motor on |
| 5 | 1 = 300 bps, 0 = 1200 bps |
| 4 | Not part of the speed. Whether its flip-flop drives anything is **[VERIFY]**; CUTER always writes 0 |

Writing 1 to the speed bit sets Q = 1, /Q = 0 and picks one speed;
writing 0 sets Q = 0, /Q = 1 and picks the other. Which level picks
which speed is fixed by the software, which was written against the real
board: SMAN (RDBLK: "bit 5 (speed) 0 for 1200 baud (or 1 for 300
baud)") and CUTER (`SET TAPE 1` stores 32). The emulator follows it
**(settled 2026-12-28)**.

Power-on clear resets the UART and the latch, which stops both motors
(CMAN 5.3.2). CUTER writes 00 at start ("BE SURE TAPES ARE OFF").

### 5.2 The tape on it

CUTER writes each file as a leader of nulls, a 01 sync byte, a 16-byte
header (five-character name, type, block size, load address, execute
address, spares; SMAN "File Header") and the data in blocks, each with a
check byte. Reading, CUTER looks for at least ten nulls followed by the
sync byte, so a tape is a stream of bytes with gaps between files.

The emulation works at the level of **bytes, not sound** **(decided)**:
the UART sees what CUTER would see after the modem has done its work.
A tape image is the byte stream plus where the gaps and carrier are,
which is what the Solace **.SVT** format holds (SVT). It is plain text:

| Line | Meaning |
|---|---|
| `SVT1` | First line, always |
| `READONLY` | The write-protect tab is out |
| `L text` | A line of the cassette label |
| `B 300` / `B 1200` | The speed of what follows; it can change along the tape |
| `S dddd` / `C dddd` | Tenths of a second of silence / of carrier |
| `D hex...` | Data bytes, up to 32 a line; `#` (framing) and `+` (overrun) mark bad bytes; `MM` is one byte-time of carrier |
| `H name type len start exec` | Shorthand for a standard CUTER header block |
| `F file` | Data from an .ENT or .HEX file |

The Sol software archive at sol20.org keeps its tapes as .SVT files,
and Solace and MAME both read them, so this is the format with a corpus
**(decided)**. A WAV reader and writer (real Kansas City audio, for a
real recorder or an archive of recordings) is possible later; it is not
in this plan (section 12, limits).

### 5.3 The port clash with the Tarbell

The Tarbell answers F8-FC. CUTS's standard FA/FB sits inside that, so
both cards cannot keep their factory ports. Processor Technology met the
same clash on the Sol, whose tape is at FA/FB: the Tarbell BIOS's SOLOS
build moves the Tarbell to E8 (`DISK EQU 0E8H`).

| Choice | What changes |
|---|---|
| **CUTS at 06/07 (decided)** | Where z80pack already puts CUTER's tape (the 88-ACR). The z80pack CP/M disks keep their F8 Tarbell and boot as they are. CUTER is reassembled for CUTS's status bits at 06/07 (5.4) |
| CUTS at FA/FB, Tarbell at E8 | Matches the Sol. The CP/M BIOS on `cpm22-vdm.dsk` must be reassembled with `DISK EQU 0E8H` and SYSGENed, so the disk is no longer as z80pack ships it |

`CUTS_PORT` defaults to FA, the factory setting, and the `altair-vdm`
profile sets 06. A user who fits both at their factory ports gets
cpmemu's usual overlap warning, as on a real bus.

### 5.4 The CUTER build

z80pack's `cuter-mits.hex` speaks to an 88-ACR. A CUTS machine needs
CUTER with Processor Technology's own tape settings (TDR 40h, TFE 08h,
TOE 10h, active high, no `CMA`) at the CUTS port, and everything else of
Udo Munk's MITS changes kept (VDM at C8/CC00, keyboard at 04/05, the
88-SIO and 88-2SIO pseudo ports). That is about six changed lines in
`cuter-mits.asm` **(decided)**. The source is assembled with z80pack's
own z80asm (MIT, in the clone), and the result is shipped as
`rom\cuter-vdm.hex`, with the changed source beside it as
`rom\cuter-vdm.asm`. The profile loads that instead of `cuter-mits.hex`.

As built (phase 5): five changed lines, marked `*CPMEMU*` - TDR 40h,
TFE 08h, TOE 10h, and no `CMA` before the TDR and TTBE tests; the ports
stay 06/07. Unchanged, the source rebuilds z80pack's `cuter-mits.hex`
byte for byte (`z80asm -8 -fh -l`), which is how the build was checked.
`cuter-mits.hex` is no longer shipped.

### 5.5 Emulation design

A new card, `proctec_cuts.c`.

**Ports.** Status and control at `CUTS_PORT`, data at `CUTS_PORT`+1.

**Two tape units.** Each holds a tape image (or none), a position along
the tape and a motor bit from the latch. The tape moves only while its
motor bit is on. Both units feed the one UART input, as both recorders
do on the real card; if both motors run, unit 1 wins **(proposed)**.

**Playing.** While a motor runs, the tape position advances at the
selected speed in emulated time. When it passes a data byte, the byte
lands in the UART: TDR goes to 1; if the last byte was not yet read,
TOE goes to 1. Silence and carrier deliver nothing. A byte recorded at
a different speed from the latch's setting is read as garbage with a
framing error, as on the real card **(proposed)**.

**Recording.** A byte written to the data port while a motor runs is
recorded at the tape position, replacing what was there, and TTBE goes
to 0 for one byte-time. While a recording motor runs with nothing
written, carrier is recorded (the UART's idle tone). Whether the tape is
playing or recording is the cassette recorder's PLAY or REC button:
`MON> TAPE n RECORD` arms it, as Solace's REC button does, and a tape
marked `READONLY` refuses **(decided)**. Without REC armed, bytes
written to the data port go nowhere, which is what a real CUTS does
with its recorder on PLAY.

**Speed.** `CUTS_SPEED = real` (default) moves the tape at 1200 or
300 bps of emulated time, so an 8K BASIC takes over a minute, as it
did. `CUTS_SPEED = fast` delivers the next byte as soon as the program
has read the last one, as Solace's "Fast" does **(decided)**.

**Images.** A tape is loaded into memory when mounted. A tape changed by
recording is written back to its file when it is ejected, when another
tape is mounted, or when cpmemu exits **(decided)**; Solace instead
asks the user to save. A new blank tape is made with `TAPE n NEW file`.

**MON> commands** **(proposed)**:

| Command | What |
|---|---|
| `TAPE` | Both units: file, position in seconds, motor, speed, PLAY or REC, changed or not |
| `TAPE n LOAD file` | Put a tape in unit n (1 or 2), rewound |
| `TAPE n NEW file` | Put a new blank tape in unit n |
| `TAPE n EJECT` | Take the tape out (writing it back if changed) |
| `TAPE n REWIND` / `TAPE n POS secs` | Move the tape (the remote-jack lead pulled out, as Solace's "forcing motor") |
| `TAPE n PLAY` / `TAPE n RECORD` | The recorder's buttons |

The same operations go on the control port (`tape.*` methods) for tests
and the MCP bridge. There is no companion window: a cassette has no
screen. disk-display could show the tape counters later.

**Not modelled:** the audio (levels, AGC, the 5 V digital output
jumper), rates above 1200 (CMAN 3.4 mentions pads for up to 9600 but
gives no wiring), and the wait state.

**As built (phase 5).**

- The MON> commands are as proposed, with `TAPE n` for one unit; the
  shortest form is `TAP`. The control port has `tape.state` and
  `tape.load`, `tape.new`, `tape.eject`, `tape.rewind`, `tape.pos`,
  `tape.play`, `tape.record`, each returning the state.
- `CUTS_TAPES` defaults to the `tapes` folder beside cpmemu, which is
  `..\tapes` from the profiles in both the build and the package. A
  name without an extension gets `.svt`.
- Both motors on: unit 1 feeds the UART (as proposed).
- A byte recorded at one speed and read at the other arrives as one
  garbage byte (never a null) with FE set, so CUTER never finds a leader.
- While recording, the tape moves in time in both speed modes, so the
  carrier CUTER records during its motor-start delay is on the tape
  however it is read back. Fast only makes the transmitter always ready.
- CUTER writes 00 to the latch when it stops a tape, so the speed bit
  (and MON> TAPE's speed line) shows 300 only while a 300 bps tape runs.
- An `H` line makes 50 nulls (as CUTER writes), 01, the 16-byte header
  and its check byte; an `F` line (Intel .HEX or Solace .ENT) makes the
  data in blocks of 256 with check bytes, as CUTER writes them. Real
  archive tapes (checked on sol20.org's PILOT tape) hold the data blocks
  and their check bytes in `D` lines after the `H`, so a tape is just its
  byte stream. cpmemu writes tapes back as `D`, `C`, `S` and `B` lines
  (short carrier as `MM`), keeping the `L` label lines and `READONLY`.
- `NEW` refuses a file that exists. Recording over part of a tape
  replaces just that stretch; a byte cut at either edge becomes carrier.

### 5.6 Configuration

| Key | Values | Default | Meaning |
|---|---|---|---|
| `CUTS` | on / off | off | Fit the card |
| `CUTS_PORT` | hex, even | `FA` | Status port; data is the next port |
| `CUTS_SPEED` | real / fast | real | Tape speed (5.5) |
| `CUTS_TAPE1`, `CUTS_TAPE2` | .SVT file / none | none | Tape in each unit at start |
| `CUTS_TAPES` | folder | `..\tapes` | Where `TAPE n LOAD` looks for a bare name |

**Reset** (power-on clear) stops both motors, clears the UART and sets
1200 bps; the tapes stay in their units, where they were. **Snapshot**
keeps the latch, the UART state, each unit's file name, position and
PLAY/REC, and whether the tape has unsaved changes; the tape's contents
are the file's, as disk images are for disk cards **(proposed)**.

### 5.7 Software for CUTS

| Where | What | Status |
|---|---|---|
| Ours, made with `TAPE n NEW` and CUTER's SAVE | Tapes saved from the emulator | Always |
| sol20.org "Virtual Media" | Processor Technology and third-party Sol tapes as .SVT: BASIC/5, Extended BASIC, the assembler, games | Not shipped **(decided)**: GUIDE.md points to the archive |
| A small test tape | Made by the test suite from a .HEX file (an `F` line), saved and read back through CUTER | Ships with the tests |

Programs written for a Sol call SOLOS at C000 too, and CUTER answers
the same entry points ("CUTER(TM) HAS BEEN WRITTEN SO AS TO BE
COMPATIBLE WITH SOLOS(TM)"). Programs that read the Sol's own keyboard
or screen ports directly (FA bit 0, FC, FE) will not see this machine's
keyboard at 04/05 or the VDM at C8; that is a property of the period
software, not something the emulator should hide.

---

## 6. Emulation design

A new card, `proctec_vdm.c`, following `imsai_vio.c`.

**Memory.** The card registers a memory watch on CC00-CFFF (`VDM_BASE`)
with `s100_register` and a `mem_write` callback, as the VIO does. Reads
are plain RAM reads. Writes mark the 1K buffer dirty. The RAM is the
machine's own memory, so the snapshot already holds it.

**Port.** The card registers its port (`VDM_PORT`, default C8). A write
stores the scroll byte, starts the STATUS one-shot and sends a MODE
message to vdm-display. A read returns STATUS in bit 0, SCAN ADVANCE in
bit 1 and 1s elsewhere.

- STATUS stays 1 for 0.375 seconds after the write (the middle of MAN's
  0.25-0.5 s), measured in **emulated** time: CPU cycles at the
  configured CLOCK, or host time when the CPU runs unthrottled
  **(decided)**.
- SCAN ADVANCE reads 1 for the part of each 64 us scan past the right
  margin. With no beam to follow, it is worked out from the same
  emulated time (the character clock, 14.318 MHz / 9): 1 for 38 of
  every 102 character periods **(proposed)**.

**Switches.** `VDM_VIDEO`, `VDM_CURSOR` and `VDM_CONTROL` (section 8)
stand for SW1-SW6. They are board hardware, so they are CNF keys and
are sent to vdm-display in the MODE message, not kept as window
settings **(decided)**. So is `VDM_CHARSET`, the ROM in the socket.

**Frames.** As in the VIO: on the card's tick it sends the changed run
of the 1K to vdm-display, at most 30 times a second, with a full
compare each second. A MODE message goes when the port byte changes.

**Keyboard.** The card also carries an optional parallel keyboard
(section 7.3) on `VDM_KBD_PORT` (default 04: status 04, data 05).
z80pack puts it on a separate 88-PIO; here it is part of the VDM card
so one switch fits the whole "VDM terminal" **(decided)**. It can be
turned off (`VDM_KBD = off`) for a machine whose keyboard comes another
way.

As built: the keyboard is a bus card of its own, "ProcTech VDM-1
keyboard" (descriptor `VDM_KBD`), because its ports are set apart from
the VDM's; it is fitted when `VDM = on` and `VDM_KBD` is on. The status
port reads 00 with a key ready and 01 without (bit 0 active low; the
other bits read 0, as in z80pack). The data port takes the key and reads
00 when there is none. Writes to either port are ignored.
`VDM_KBD_BACKSPACE = del` (added 2026-12-29) makes the Backspace key read
as DEL (7F) instead of ^H (08), as a keyboard wired that way would: CP/M
1.4 erases only with DEL. `altair-vdm14` sets it; the default is `bs`.

**Not modelled** (section 12): the access streak, the wait state, the
vectored-interrupt jumper, the analogue video.

---

## 7. vdm-display and the wire protocol

A new SDL3 companion, `vdm-display.exe`, made from vio-display: the
same wire layout, window handling, settings file and test hooks, with
the VDM's own drawing; a separate program, not one shared with
vio-display **(decided)**. It listens on **TCP 13759** **(decided)**:
13758 is vio-display, 13759 is unused. cpmemu connects to it. It
opens where it was last left (`common/winpos.h`).

### 7.1 Messages

Each message is a 4-byte header and `len` payload bytes: `u8 'D'`
(magic), `u8 cmd`, `u16 len` (little-endian).

| Cmd | Direction | Name | Payload |
|---|---|---|---|
| 01 | card -> display | RESET | none |
| 02 | card -> display | MODE | `u8 port byte`, `u8 switches` (bits 0-1 video, 2-3 cursor, 4-5 control, as in section 8; bits 6-7 the character ROM: 0 = 6574, 1 = 6575, 2 = 6576) |
| 03 | card -> display | FRAME | `u16 offset` (from the base), then bytes |
| 81 | display -> card | KEY | `u8` key typed |

On connect the card sends RESET, MODE and the whole 1K.

### 7.2 Drawing

The display draws 16 rows of 64 cells, each 9 dots x 13 scans: 576 x 208.
On a real monitor that picture is a little wider than it is tall, so
each dot is drawn 2 wide and each scan 5 rows high: a 1152 x 1040
texture **(proposed)**. The window opens at 864 x 780 and keeps that
shape when resized.

For each cell: the window shade (rows above F) is dark; the
character's 12 ROM lines come from the chosen ROM's patterns below a blank
spacer line; bit 7 inverts the cell if the cursor switch allows it,
and the blink makes it alternate every 0.25 seconds (a 0.5 s period);
control characters and CR/VT blanking follow the control switch; then
the video switch decides white on black, black on white, or nothing.

As built, where MAN leaves the detail open **[VERIFY]**:

- The inverted cell is the whole 9 x 13 cell, the spacer line and the
  two dark columns included, so a cursor on a space is a solid block.
- CR/VT blanking starts with the cell after the CR or VT and blanks
  everything there, a bit-7 cursor block too.
- Reverse video swaps lit and dark over the whole picture, so the window
  shade and the blanked cells are light.
- Video off draws black, not the dark background colour.

Colours and the scanline effect are window settings, as in vio-display:
F2 cycles white on dark grey (z80pack's 48,48,48), green and amber; F3
switches scanlines; F1 shows both in the title bar. They are kept in
`vdm-display.settings` beside the program.

### 7.3 Keys

The VDM keyboard is a parallel ASCII keyboard. Text input goes as typed.
Enter sends CR (0D), Backspace 08, Tab 09, Esc 1B, Delete 7F,
Ctrl+letter the control code. The cursor keys send CUTER's codes:
^W up, ^Z down, ^A left, ^S right, Home ^N **(decided)**. F-keys belong
to the window; every other key goes to the machine.

**Command line**, as vio-display: `vdm-display [PORT] [-v] [-k|--keep]
[--dump FILE] [--type KEYS]`.

---

## 8. Configuration

| Key | Values | Default | Meaning |
|---|---|---|---|
| `VDM` | on / off | off | Fit the card |
| `VDM_BASE` | hex, 1K boundary | `CC00` | Screen RAM address (ADDRESS SELECT) |
| `VDM_PORT` | hex, multiple of 4 | `C8` | The port (ADDRESS SELECT) |
| `VDM_VIDEO` | normal / reverse / off | normal | SW1-SW2 |
| `VDM_CURSOR` | steady / blink / off | steady | SW3-SW4: what bit 7 does |
| `VDM_CHARSET` | 6574 / 6575 / 6576 | 6574 | The character ROM (IC4), section 2.4 |
| `VDM_CONTROL` | show / show-crvt / blank-crvt / cursor-only | show | SW5-SW6. `show`: control characters shown, no CR/VT blanking (On/On). `show-crvt`: shown, CR/VT blanking (On/Off). `blank-crvt`: control characters blank, CR/VT blanking (Off/On). `cursor-only`: only cursor blocks (Off/Off) |
| `VDM_KBD` | on / off | on | The parallel keyboard on the card |
| `VDM_KBD_PORT` | hex, even | `04` | Keyboard status port; data is the next port |
| `VDM_KBD_BACKSPACE` | `bs` / `del` | `bs` | What Backspace sends: 08 (^H) or 7F (DEL) |
| `VDM_HOST` | host | `127.0.0.1` | Where vdm-display runs |
| `VDM_PORT_TCP` | TCP port | `13759` | Where vdm-display listens |
| `VDM_AUTOSTART` | on / off | off | Start vdm-display with cpmemu |

**Keyboard sources: both (decided)**, as for the VIO. Keys typed in the
vdm-display window and keys typed at the cpmemu console reach the
keyboard port, so headless tests can type through the control port. As
with the VIO, the console is not copied into a queue: the keyboard
reports a key ready when the window queue has one or the console does,
and the window queue is read first. Keys typed while MON> is active go
to MON>. The queue holds 256 bytes; RESET empties it.

Option T's machine has no serial card, so the cpmemu console has no
channel of its own; this merge is what lets it type at all. With a
serial card fitted, the usual rule applies: any SIO card turns off
cpmemu's default console.

**The keyboard turns off the default console too (phase 3).** With no
serial card, cpmemu fits its default console at 02-05 and 22-25, and its
second channel at 04/05 would sit on the keyboard (an `IN 05` would also
take a console key as channel data). So when the keyboard is fitted the
default console is not, as for a serial card; the cpmemu console still
types into the keyboard and still reaches MON>. A profile that names a
console with `SIO_BACKEND` keeps it, and cpmemu reports the overlap.

Port clashes are reported, not refused, as for any card: with an IMSAI
SIO-2 fitted, `VDM_KBD_PORT = 04` collides with channel B, and cpmemu
prints its usual "ports 04-05 decoded by" warning at start-up.

---

## 9. A stock profile: `altair-vdm.cnf` (option T)

```
#: Altair 8800 with a VDM-1 screen, a parallel keyboard and a
#: Tarbell floppy. Type in the VDM window. At MON> type RESET then
#: GO to boot CP/M. QUIT at MON> leaves.
ROM       = ../rom/cuter-vdm.hex    # CUTER for VDM + CUTS (section 5.4)
AUTOSTART = C000
CPA       = on      # the sense switches CUTER reads
SWITCHES  = 00      # CUTER: VDM out, keyboard in

TARBELL = on        # ports F8-FC     - Tarbell 1011D floppy (boot ROM at 0000)
VDM     = on        # CC00-CFFF, C8   - Processor Technology VDM-1 (+ keyboard 04/05)
#> vdm-display.exe 13759
CUTS    = on        # ports 06-07     - Processor Technology CUTS cassette

CUTS_PORT  = 06     # off FA/FB, which the Tarbell uses (section 5.3)
CUTS_TAPE1 = none

VDM_HOST      = 127.0.0.1
VDM_PORT_TCP  = 13759
VDM_AUTOSTART = on

INCLUDE TARBELL.disks.cnf
```

The machine starts at CUTER's `>` prompt, where GET, SAVE, CAT and
XEQ use the cassette in unit 1. Drive A is `cpm22-vdm.dsk`, drive B
`vdm-stuff.dsk`.

As built, `cpmemu/profiles/altair-vdm.cnf` is this, with the CP-A
(`CPA = on`) for CUTER's switches, `CUTS_SPEED = real` and
`CUTS_TAPE1/2 = none`; phase 4 shipped it without the CUTS lines and
with z80pack's `cuter-mits.hex`. The drives are `TARBELL_DISKS_DIR = ..\disks\TARBELL`,
`TARBELL_DRIVE_A = cpm22-vdm.dsk`, `TARBELL_DRIVE_B = vdm-stuff.dsk` in
`TARBELL.disks.cnf`. `altair-vdm14.cnf` is the CP/M 1.4 machine of
section 3 (`TARBELL14.disks.cnf`, drive A `cpm14-vdm.dsk`), with
`VDM_KBD_BACKSPACE = del`. Since 2026-12-29 both profiles also fit the
graphical Altair front panel and the Cromemco Dazzler (ports 0E/0F),
for `KSCOPE` on drive A of both CP/M disks, a z80pack kaleidoscope that
draws on the Dazzler. They run at `CPU_SPEED = 4` (was 2), so KSCOPE
draws at a useful pace.

---

## 10. Reset and snapshot

**Reset** leaves the port latches alone **[VERIFY]** in the schematic
(IC31/IC32 have no reset line in MAN's description) and clears the
STATUS one-shot. The screen RAM keeps its contents; at power-on it
follows `RAM_POWERON`. The keyboard queue is emptied.

**Snapshot.** The RAM is already in the memory image. The card adds a
small section: the port byte, the switches and the config it was saved
with. The keyboard queue and the one-shot are dropped. On restore the
card resends RESET, MODE and the whole buffer.

---

## 11. Software

| Where | What | Status |
|---|---|---|
| z80pack `cuter-mits.asm` | CUTER 1.3 for MITS cards (VDM, keyboard 04/05, 88-ACR tape) | The source of our `cuter-vdm.hex` (section 5.4); shipped with a credit file (section 13, item 12) |
| z80pack `cpm22-vdm.dsk` | CP/M 2.2, 48K, Tarbell BIOS with VDM console through CUTER; BIOS, BOOT, FORMAT, COPY sources; WM (WordMaster), MICRO80, SURVEY, KSCOPE | Option T, as it is |
| z80pack `cpm14-vdm.dsk` | CP/M 1.4, 48K; loads over C000-C27F, so not on the CUTER machine. Boots from the on-card ROM (checked in phase 4) | `altair-vdm14`, as it is |
| z80pack `vdm-stuff.dsk` | PONG, LIFE, LIFE8, TARGET, CHASE, DEFLECT (each .ASM, .PRN, .HEX, .COM) and PCL-DSII.COM | Both options |

Notes on the games, from their source:

- LIFE and DEFLECT read the keyboard at 04/05 (bit 0 active low), with
  Udo Munk's "*UM*" changes for the Altair keyboard.
- CHASE and TARGET read keys through the BIOS jump table; PONG and
  LIFE8 through the CP/M console. All of them reach the keyboard at
  04/05 only through the VDM BIOS, so under option F they would read
  the serial console instead.
- PONG, LIFE, LIFE8, TARGET and CHASE write 00 to C8 at start (no
  scrolling).
- DEFLECT writes its scroll byte to port FE (the Sol's VDM port), not
  C8; on a C8 board that write goes nowhere, which is harmless while the
  port byte stays 00.
- KSCOPE on the CP/M disk is a Dazzler program (ports 0E/0F).

---

## 12. Limits of the emulation

- **Dark streaks** from CPU access during display are not drawn (as for
  the VIO).
- **The wait state** on screen access is not modelled; cpmemu's
  CPU_SPEED covers speed.
- **The vectored-interrupt jumper** on STATUS is not modelled.
- **Analogue video** (sync, blanking, bloom, the horizontal position
  control) is not modelled; vdm-display draws clean dots.
- **The 50 Hz change** is not modelled; the picture is the same.
- **Only one VDM-1.** Period software ran two boards at different
  addresses; that would need a second card instance and window.
- **CUTS works on bytes, not sound.** No WAV tapes, no audio levels or
  AGC, no rates above 1200 bps (section 5.5).
- **The S-100 CLOCK is always 2 MHz.** The real CUTS derives its bit
  clock from bus CLOCK (pin 49), which the S-100 spec fixes at 2 MHz.
  An 8080 CPU card keeps it at 2 MHz, but some Z80 cards put 4 MHz on
  it; there CUTS runs at 2400/600 bps, and tapes recorded at 2 MHz do not
  read back (the SIO-2's UARTs double their baud rate the same way).
  cpmemu keeps 1200/300 bps whatever `CPU_SPEED` is, as a CPU card
  that holds CLOCK at 2 MHz would. Only CUTER's CPU-timed lead-in
  follows `CPU_SPEED` (about 5 s at 4 MHz, 7 s at 2 MHz). (Noted by
  Neil, 2026-12-29.)

---

## 13. Decisions (answered by Neil, 2026-12-28)

The questions this draft asked, and the answers. Each one is reflected
in the section it names.

1. **Real VDM-1 board:** none. [VERIFY] items are settled from MAN, the
   schematic, z80pack and the period software.
2. **Which machine** (section 4): **T** (Tarbell card + CUTER, the
   z80pack disks as they are), built in C's order.
3. **Character ROMs:** **all three**, MCM6574, 6575 and 6576, chosen
   with `VDM_CHARSET` (default 6574). Neil supplied the Motorola data
   sheet (MOT); its pattern figures were read by machine into
   `VDM\charsets\mcm657x.json`. The 6574 reading matches z80pack's
   table on all 128 characters, and the 6575 and 6576 were checked by
   eye against the scan (section 2.4).
4. **Switches SW1-SW6 as CNF keys** (section 8), not window settings:
   yes.
5. **Status bits** (STATUS and SCAN ADVANCE, section 2.3): modelled.
6. **Scrolling with F not zero:** follow **MAN** (section 2.2).
7. **The keyboard on the VDM card** (`VDM_KBD`, ports 04/05), not a
   separate 88-PIO card: yes.
8. **Keyboard sources:** both the vdm-display window and the cpmemu
   console.
9. **Cursor keys** send CUTER's codes (^W ^Z ^A ^S, Home ^N): yes.
10. **TCP 13759** for vdm-display: yes.
11. **A separate vdm-display**, made from vio-display: yes.
12. **Shipping CUTER** (c) 1977 Software Technology Corp., as changed by
    Udo Munk and then by us for CUTS (`cuter-vdm.hex` and its source),
    with a credit file in the IMSAI.txt style; the z80pack disks are
    credited the same way: yes.
13. **MCP tools in the first release:** `vdm_text` and
    `vdm_screenshot`: yes.

**The CUTS card (section 5).** CUTS is added as its own card, and the
Tarbell is still needed beside it (a cassette cannot boot CP/M).

14. **CUTS port:** 06/07 in the `altair-vdm` profile, so the z80pack
    CP/M disk keeps its F8 Tarbell (section 5.3).
15. **Our own CUTER build** (`cuter-vdm.hex`), assembled with z80pack's
    z80asm: yes.
16. **Bytes, not sound:** tapes are Solace .SVT files; WAV is left for
    later.
17. **PLAY and REC as recorder buttons** (`TAPE n RECORD`): as proposed.
18. **Tape speed:** real 1200/300 bps by default, `CUTS_SPEED = fast` to
    skip the wait: yes.
19. **Writing tapes back:** automatic, on eject, remount and exit.
20. **The sol20.org tapes:** not shipped; GUIDE.md points to the
    archive.


---

## 14. Phases (proposed)

1. **Card core. Done 2026-12-28.** Keys `VDM`, `VDM_BASE`, `VDM_PORT`,
   the three switch keys and `VDM_CHARSET` (`VDM_HOST`, `VDM_PORT_TCP`
   and `VDM_AUTOSTART` come with phase 2, the keyboard keys with phase
   3); the memory watch, the port latch on C8-CB, the status bits, the
   MON> CARDS line, the `card_desc.c` text, the snapshot section.
   `tests/vdm/vdm_core.py` refuses bad keys, writes screen RAM and the
   port from MON> and the control port, checks RESET, runs a program at
   CPU_SPEED = 2 that times STATUS (0.375 s of emulated time) and
   samples SCAN ADVANCE (about 38/102), and round-trips a snapshot.
2. **vdm-display. Done 2026-12-28.** The window (from vio-display), the three character
   sets (6574, 6575, 6576) generated into a C header from
   `VDM\charsets\mcm657x.json` (the Motorola data sheet; credit in
   `packaging/licenses/`), the MODE message's ROM bits, scrolling and the
   window shade, the cursor and its blink, the switch options with CR/VT
   blanking, the wire protocol, `VDM_HOST`, `VDM_PORT_TCP`,
   `VDM_AUTOSTART`, the companion entry, F1-F3 settings, packaging.
   `tests/vdm/vdm_picture.py` compares every dot of a set of pictures
   with its own model: 12 cases (scroll and wrap, each control and
   cursor switch, reverse, video off, the 6575 and 6576).
3. **Keyboard. Done 2026-12-28.** `VDM_KBD`, `VDM_KBD_PORT`, the KEY
   message, the console merge, the key codes and `--type KEYS`; the
   keyboard replaces cpmemu's default console (section 8).
   `tests/vdm/vdm_keys.py` types through the window and the console and
   reads both back on port 05, and checks RESET, `VDM_KBD = off`, a moved
   and an odd `VDM_KBD_PORT`, and the default console rule.
4. **The machine (option T). Done 2026-12-28.** The Tarbell 1011D card (ports F8-FC, the
   boot ROM shadow at 0000-001F, the disk-controller exclusivity, MON>
   mount commands), CUTER in `rom\` (z80pack's `cuter-mits.hex` until
   phase 5 replaces it with `cuter-vdm.hex`), the `altair-vdm` profile, the
   z80pack disks unchanged in `disks\TARBELL\`, the credit file, the
   profile in the shipped list and the GUIDE.md profile table.
   `tests/vdm/vdm_boot.py` boots CUTER, types `EX 0`, reaches A> on the
   VDM screen, runs DIR and starts LIFE and PONG from drive B.
   As built: RESET goes to 0000 with the ROM fitted
   (section 3; `EX 0` does not boot), `TARBELL_ROM`, MON> `TARBELL`
   (`TAR`), the second profile `altair-vdm14` for CP/M 1.4, the credit
   file `packaging/licenses/PROCTECH.txt`. `vdm_boot.py` boots CUTER,
   then RESET + GO to A>, DIR B: and PONG on 2.2; CP/M 1.4 to A>, DIR B:
   and LIFE; MON> TARBELL MOUNT/UNMOUNT/DIR and the rewritten
   `TARBELL.disks.cnf`; `TARBELL_ROM = off`; and a second disk
   controller turning the Tarbell off.
5. **CUTS. Done 2026-12-28.** The card (`proctec_cuts.c`: ports, UART, latch, two units,
   real and fast speed, PLAY/REC), the .SVT reader and writer, the
   `TAPE` MON> commands and `tape.*` control-port methods, the CUTS keys,
   the snapshot section, `cuter-vdm.hex` and its source, the `tapes\`
   folder, `card_desc.c`. `tests/vdm/cuts_tape.py` SAVEs a block through
   CUTER to a new tape, GETs it back and compares, at 1200 and 300, and
   checks a speed mismatch fails.
   As built (5.4, 5.5): `cuts_tape.py` also runs fast mode (4K, a
   second file after the first, recording over the start), a hand-made
   tape (`H` + `F` with an Intel .HEX), CAT and Ctrl-@, CUTS_TAPE1, the
   written-back .SVT, NEW/LOAD/RECORD refusals, RESET stopping the motor
   and a snapshot keeping tape and position.
6. **Finish. Done 2026-12-28.** A `vdm.state` control-port method, the MCP tools
   `vdm_text` and `vdm_screenshot`, `tests/vdm/vdm_mcp.py` (text, a save
   and restore round trip, the screenshot against vdm-display's own
   picture), and the docs: GUIDE.md, COMPANIONS.md, the mcp-bridge
   README, the profile editor, Appendix B (port 13759), CUTS and the
   tape commands in GUIDE.md and MONITOR.md, and VDM1_CARD.md in the
   package's `docs\`.
   As built: `vdm.state` returns `base`, `port`, `port_byte`,
   `switches` (packed as in the MODE message) and `ram` (1K as hex).
   `vdm_text` gives the 16 rows in screen order (start line and window
   shade applied, CR/VT blanking and the control switch too), the
   memory line behind each row, the bit-7 cells as `marked`, and the
   switches by name. `vdm_screenshot` is 576 x 416 (vdm-display's
   576 x 208 with each scan drawn twice). `vdm_mcp.py` boots altair-vdm
   to CP/M, runs DIR twice so the screen scrolls and checks the text
   reads in order with the cursor on the B> row; saves, scribbles on
   the screen and port byte, restores; and compares a poked screen
   (shade, start line, control characters, bit 7) with vdm-display's
   dump dot for dot. The profile editor needed nothing new. The tape
   (CUTS) has control-port methods but no MCP tools.
