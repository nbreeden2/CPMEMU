# IMSAI VIO Video Card - Spec and Design

Status: **phases 1-4 done** (2026-12-27): the card core
(`cpmemu/src/imsai_vio.c`, test `cpmemu/tests/vio/vio_core.py`), the
vio-display window (`vio-display/`, test `cpmemu/tests/vio/vio_picture.py`),
the keyboard (`vio:` backend, test `cpmemu/tests/vio/vio_keys.py`) and the
`imsai-vio` profile with z80pack's disks (test
`cpmemu/tests/vio/vio_boot.py`). Phase 5 (finishing) is done too: the
MCP tools `vio_text` and `vio_screenshot` and a snapshot test
(`cpmemu/tests/vio/vio_mcp.py`), and the user docs (GUIDE.md,
COMPANIONS.md, the profile editor).

Neil answered the open questions on 2026-12-27; those choices are
marked **(decided)**. No choices are left open, and no **[VERIFY]**
items are left: each was settled from the manual, z80pack, running the
period software, or by Neil's decision.
There is no real VIO to check against, so they will be settled from the
manual, z80pack and running the period software.

Companion documents: [SDI_CARD.md](SDI_CARD.md) and the Dazzler
(the other memory-watching display cards) and
[COMPANIONS.md](COMPANIONS.md) (how companion programs start and
where their windows open).

Sources, kept in `VIO\` (untracked, like `Digitalker\`): the manual
and article PDFs, `firmware\viofm1.asm`, `z80pack\` (the VIO and SIO-2
sources, the character ROM header, the BIOS and z80pack's MIT `LICENSE`)
and `disks\` (the four z80pack disks):

| Short name | File or place | Notes |
|---|---|---|
| MAN | *IMSAI VIO Manual* (113 pages, scanned, no text layer) | Section III-A "VIO-D Theory of Operation" from the IMSAI VDP-80 manual, (c) 1977. Memory map, command port, timing, character generation. The main hardware source |
| FW | `viofm1.asm` ("COPYRIGHT IMSAI ... 6/1/77") and `build\rom\viofm1.hex` | The VIO firmware (VIOROM). We already ship the .hex |
| ZP | z80pack `iodevices/imsai-vio.c`, `imsai-vio.h`, `imsai-vio-charset.h` | Udo Munk's VIO emulation, MIT licence. The character ROM was "taken from the manual" |
| ZPB | z80pack `cpm22.dsk`, `BIOS.ASM` | "CP/M 2.2 CBIOS FOR IMSAI 8080 WITH FIF FDC AND VIO VIDEO", a 54K system |
| ZPD | z80pack `vio-stuff.dsk`, `vbasic.dsk`, `imdos202.dsk` | VIO software: games, VBASIC, IMDOS with VIO devices |
| QPM | our `qpm22d01` disk: `CPM62.SYS`, `VMODE.COM` | QP/M already knows the VIO |
| MSG | Gary Sabot, graphics article, *Microsystems* Vol 2 No 2, March 1981 (scanned) | VIO graphics programming example |
| S100 | s100computers.com IMSAI page | "a later IMSAI board", "targeted primarily for the ill-fated VDP-80" |

---

## 1. Goal

An emulated IMSAI VIO: a memory-mapped 80x24 text and character-graphics
video board, with its firmware ROM. Programs write characters into
screen memory at F000; the board shows them on a monitor. Here the
monitor is a new companion program, **vio-display**, in the style of
sdi-display.

The VIO completes the "IMSAI as IMSAI sold it" picture: front panel,
MPU-A, FIF floppies, and a VIO screen instead of a serial terminal. It
also opens a corpus of IMSAI software that cpmemu cannot run today:
the z80pack VIO disks, VBASIC, IMDOS's VIO devices and QP/M's VMODE.

Why this card: the firmware and the boot ROM it needs are already in
our package (`viofm1.hex`, `mpu-a-rom.hex`), the hardware is simple
and well documented, and z80pack gives an MIT-licensed reference to
check against.

---

## 2. The board

### 2.1 Memory map

The VIO answers a 4K block of memory and no I/O ports (MAN III-1).

| Address | Size | What |
|---|---|---|
| F000-F7FF | 2K | Video refresh RAM, sixteen 2102 static RAMs (U11-U18, U28-U35) |
| F000-F77F | 1920 | The screen in 80x24 mode, row by row, top left first |
| F780-F7FE | 127 | Not shown on screen. The firmware keeps its variables here (SYSRAM) |
| F7FF | 1 | Command port (write). Also a RAM byte |
| F800-FFFF | 2K | VIOROM firmware (one 2K PROM at U46) |
| FFFD-FFFF | 3 | Signature `VI0` (V, I, zero), last bytes of the ROM |

The block is selected by switch SW1: a 74LS85 (U50) compares A12-A16
with the switches (on a board set for IMSAI's megabyte bus, A16-A19 must
also be high). The
standard setting is F000, and the firmware is assembled for F000
(`REFRESH EQU 0F000H`), so moving the board needs a reassembled
firmware.

The firmware checks nothing about the bus. Software finds a VIO by
reading `VI0` at FFFD (the z80pack BIOS, QP/M and VMODE all do).

### 2.2 The command port (F7FF)

A write to F7FF stores the byte in RAM, as for any screen address, and
also clocks D0-D4 into a 74LS374 latch (U41, MAN III-A.5). Reading F7FF
returns the RAM byte, not the latch.

| Bit | Signal | Meaning |
|---|---|---|
| 0 | /W80 | 0 = 80 characters a line, 1 = 40 (double-width dots) |
| 1 | /L24 | 0 = 24 lines, 1 = 12 (each scan shown twice) |
| 3-2 | MD1, MD0 | 00 = screen blank; 01 = upper 128 characters, bit 7 = reverse; 10 = lower 128 characters, bit 7 = reverse; 11 = all 256 characters, no per-character reverse |
| 4 | VIDREV | 1 = whole screen reverse video |
| 5 | - | Not latched. The firmware keeps upper/lower case mode here |
| 6 | - | Not latched, unused |
| 7 | - | Not latched. The firmware keeps scroll/wrap mode here |

The firmware's default is 08h: 80x24, lower 128 characters.

The memory layout is linear in every format: row *r*, column *c* is at
F000 + *r* x cols + *c* (z80pack, "all resolutions in all video modes
tested and working"). MAN describes a bit-3 XOR on odd lines in 40-column
mode, done inside the address computer; the result is still linear.
(Not checked against MAN's 512x8 PROM table, but the firmware writes
40-column text linearly and VMODE C shows it correctly; see
`tests/vio/vio_boot.py`.)

### 2.3 Character generation

Characters are 7 dots wide and 10 scans high, from a 7x10x256 character
ROM made of 2308/2708 parts (MAN III-A.6c). The encoded character (the
latched RAM byte) and the scan number address the ROM. In the two
128-character modes, bit 7 of the RAM byte is XORed into the dots for
per-character reverse video; then VIDREV is XORed for whole-screen
reverse.

z80pack carries the 256 patterns in `imsai-vio-charset.h`, taken from the
manual. Mode 01 (upper 128) shows `charset[0x80 | (c & 0x7f)]`
(checked 2026-12-27). MAN Table III-3, "High 128 font ROM addresses",
puts code 80 at ROM address 000, 81 at 001 and so on: bits 0-6 of the
code go straight to the ROM's address lines. The upper half holds the 64
2x3 block graphics (80-BF) and line-drawing pieces (C0-FF), so codes
00-3F in this mode give every block pattern. z80pack draws this mode as
`charset[(c << 1) & 0xff]`, which reaches only the even entries; that is
a z80pack fault, not the board. None of the z80pack programs uses mode
01: VBASIC runs in mode 11 (0C) and the rest in 10 (08).

### 2.4 Timing

| Item | Value (MAN III-A.6a) |
|---|---|
| Dot clock | 12.2304 MHz (6.1152 MHz in 40-column mode) |
| Character clock | 1.7472 MHz (dot clock / 7) |
| Characters per scan | 112 periods, 80 shown |
| Horizontal rate | 15.600 kHz |
| Scans per field | 260, 240 shown (24 x 10) |
| Vertical rate | 60.00 Hz |
| Vertical blanking / sync | 1.282 ms / 769.2 us |
| Output | Composite video, 72 ohm |

There is no status register: software cannot see vertical blanking, so
there is nothing for the emulator to report. A CPU access to screen RAM
blanks the character being drawn at that moment (a short dark streak on
a real screen, MAN III-A.6a.6). An optional wait state can be jumpered
(PRDY, U40).

### 2.5 No keyboard

The VIO has no keyboard input of its own. On a VDP-80, and in z80pack's
IMSAI, the keyboard is on a serial port: **SIO-2 channel B, ports 04
(data) and 05 (status, bit 1 = RxRDY)**. The z80pack BIOS and QP/M read
the keyboard there when CON: is set to CRT:.

---

## 3. The firmware (VIOROM)

`viofm1.asm`, 2K at F800. Entry points:

| Address | Name | What |
|---|---|---|
| F800 | INIT | Clear screen, set 80x24, home cursor, reset tabs |
| F803 | CHAROUT | Print the character in A, with control codes and ESC sequences |
| F806 | MONT | An "8085 MONITOR" using the VIO and an 8251 at ports 02/03 |

Control codes handled by CHAROUT: CR, LF, ^K cursor up, ^L forward,
^H back, ^^ home, ^Z clear screen, ^U clear to end of line, ^V protected
fields, TAB, RUBOUT delete, ^T insert mode, ^D delete line, ^E insert
line, ^P protect toggle.

ESC sequences: ESC 1Dh row col (cursor addressing), ESC I set tab,
ESC 09h clear tabs, ESC T lower 128, ESC E upper 128, ESC G graphics
(256), ESC S scroll/wrap toggle, ESC U upper/lower case, ESC V reverse
toggle, ESC L 24/12 lines, ESC C 80/40 columns.

The cursor is drawn by software (a reversed character), not by the
board.

The monitor (MONT) reads its keyboard from an 8251 at port 3/2
(initialised with AAh, 55h, AAh, 27h) and has commands H (Intel hex
load), R, G, A, V, I, O, T, J, C, D, E, M, F, U, P, L, S, X. The source
uses no 8085-only instructions (no RIM or SIM), and it runs on cpmemu's
Z80 (checked 2026-12-27: `GO F806` at MON> prints "IMSAI SMP/80.0" on the
VIO screen, takes keys from the cpmemu window on channel A, and its D
command dumps memory, stopping when a key is typed, as its source says).

---

## 4. The machine around it

### 4.1 The boot ROM clash

MEMON/80, our usual boot ROM, sits at F800, the same place as VIOROM.
A VIO machine boots from the **MPU-A ROM** instead (`mpu-a-rom.hex`,
D800-DF7F, "IMSAI IEEE MONITOR", boots FIF drive A). That is exactly
z80pack's VIO machine (system.conf "MEMORY 2"):

| Range | z80pack MEMORY 2 |
|---|---|
| 0000-D7FF | RAM |
| D800-DFFF | ROM, `mpu-a-rom.hex` |
| E000-EFFF | RAM |
| F000-F7FF | RAM (the VIO screen) |
| F800-FFFF | ROM, `viofm1.hex` |
| Boot | D800 |

### 4.2 Which CP/M

CP/M has to end below D800, so the VIO machine runs a 54K CP/M with a
VIO-aware BIOS. z80pack's `cpm22.dsk` is one: CPM54.SYS, KBD 04h,
KBDS 05h, VIOINIT F800, VIOOUT F803, VIOTST FFFD. At cold boot it checks
for `VI0`; if found it sets IOBYTE to INITIO OR 1 (CON: = CRT:) and
calls F800. With no VIO it prints `NO VIO` and stays on the TTY.

QP/M's `CPM62.SYS` on our `qpm22d01` disk has the same logic, but its
BIOS is at F200, inside the VIO screen RAM, so it cannot run with a VIO
fitted. There is no smaller QP/M build **(decided)**, so QP/M is not
used on a VIO machine. It is not needed: the `imsai-vio` profile boots
z80pack's 54K CP/M (`cpm22.dsk`, drive A), which is built for the VIO.
QP/M's `VMODE.COM` works on any CP/M that leaves F000-FFFF alone, and
z80pack's `cpm22.dsk` carries a copy.

---

## 5. Emulation design

A new card, `imsai_vio.c`, following `dazzler.c` and `cromemco_sdi.c`.

**Memory.** The card registers a memory watch on F000-F7FF with
`s100_register` and a `mem_write` callback, as the Dazzler does. Reads
are plain RAM reads, so the CPU path is not slowed. Writes mark the
2K buffer dirty (first and last dirty offset). A write to F7FF also
latches bits 0-4.

**Firmware.** The card loads its own ROM file (`VIO_ROM`, default
`..\rom\viofm1.hex`) at F800-FFFF and marks it ROM in `g_rom_bits`, so
CPU writes there are ignored, as on the board. `VIO_ROM = none` leaves
the socket empty (F800-FFFF is then RAM, and nothing answers `VI0`).

**Clash check.** If `ROM=` also loads anything in F800-FFFF, cpmemu
prints a loud banner and exits 2, like a missing ROM does
**(decided)**. Two ROMs on one address is a dead machine with no
visible cause, so cpmemu refuses to start.

**Frames.** On the card's tick (about 1000 Hz) it sends what changed to
vio-display, at most 30 times a second (as the Dazzler self-throttles).
A MODE message goes when the latch changes.

**Not modelled** (section 11): the access streak, the wait-state
jumper, the analogue video.

**Keyboard.** A new serial backend, `vio:`, on any serial channel. Keys
typed in the vio-display window arrive over the companion's TCP link
and are queued as received bytes on that channel. The stock wiring is
`SIO2_CHB = vio:` (ports 04/05). The cpmemu console can type into the
same queue (section 7).

---

## 6. vio-display and the wire protocol

A new SDL3 companion, `vio-display.exe`, sibling of sdi-display. It
listens on **TCP 13758** **(decided)** (13757 is the last speech-card
port; 13758 was unused). cpmemu connects to it, as for
sdi-display. It opens where it was last left (`common/winpos.h`).

Each message is a 4-byte header and `len` payload bytes: `u8 'V'`
(magic), `u8 cmd`, `u16 len` (little-endian).

| Cmd | Direction | Name | Payload |
|---|---|---|---|
| 01 | card -> display | RESET | none |
| 02 | card -> display | MODE | `u8 latch` (bits 0-4 of F7FF) |
| 03 | card -> display | FRAME | `u16 offset` (from F000), then bytes |
| 81 | display -> card | KEY | `u8` byte typed (ASCII; Ctrl+letter gives 01-1A) |

On connect the card sends RESET, MODE and the whole 2K. Unlike
sdi-display, this link is two-way, because the keyboard lives in the
window.

**Drawing.** The display draws 80x24 cells of 7x10 dots, 560x240, with
each scan doubled so a 4:3 window looks right (the texture is 1120x960:
each dot 2 wide, each scan 4 rows). 40-column mode doubles the dot
width, 12-line mode doubles the scan. A blanked screen (mode 00) is
black, background included. The window opens at 840x720, keeps its
shape when resized, and reopens where it was last left.

**Settings** belong to vio-display, not the CNF **(decided)**: F2
changes the colour (white on dark grey 48,48,48 as in z80pack, green,
amber), F3 switches a scanline effect (the last row of each scan at 35%),
F1 shows both in the title bar. They are kept in `vio-display.settings`
beside the program. The F-keys are the window's own; every other key
belongs to the VIO keyboard (phase 3), so Esc does not close the window.

**Command line.** `vio-display [PORT] [-v] [-k|--keep] [--dump FILE] [--type KEYS]`.
PORT defaults to 13758. `--keep` stays open when cpmemu goes; `--dump`
writes the 560x240 picture as a BMP at exit (tests run it with SDL's
offscreen driver) and leaves the saved place and settings alone.
`--type KEYS` (tests) types KEYS once cpmemu connects, through the same
handlers as real keys; `{enter}`, `{bs}`, `{up}`, `{ctrl-c}` and so on name
keys.

**Keys.** Text input goes as typed. Enter sends CR, Backspace sends 08,
Delete sends 7F, Esc sends 1B, Ctrl+letter sends the control code.
Cursor keys send the VIO's own codes (^K up, ^J down, ^H left, ^L right)
**(decided)**, matching the firmware.

---

## 7. Configuration

| Key | Values | Default | Meaning |
|---|---|---|---|
| `VIO` | on / off | off | Fit the card |
| `VIO_BASE` | hex, 4K boundary | `F000` | Board address (SW1). The firmware only works at F000 |
| `VIO_ROM` | HEX file / `none` | `..\rom\viofm1.hex` | Firmware for the 2K socket |
| `VIO_HOST` | host | `127.0.0.1` | Where vio-display runs (as `SDI_HOST`) |
| `VIO_PORT_TCP` | TCP port | `13758` | Where vio-display listens (as `SDI_PORT_TCP`) |
| `VIO_AUTOSTART` | on / off | off | Start vio-display with cpmemu |
| serial backend `vio:` | e.g. `SIO2_CHB = vio:` | - | That channel's input is the VIO window's keyboard |

**Keyboard sources: both (decided).** Keys typed in the vio-display
window and keys typed at the cpmemu console go into one queue on the
`vio:` channel. A user who types in the wrong window still reaches the
machine, and headless tests can type through the control port. Keys
typed at the console while MON> is active go to MON>, not the queue.

As built, the console is not copied into the queue. The `vio:` channel
reports a byte ready when the window queue has one or the console does,
and the window queue is read first. The SIO-2 only takes a byte from
its backend when the program reads that channel, so a console key goes
to whichever channel the running program reads: channel A (`cmd`) for
the MPU-A monitor, channel B (`vio:`) for CP/M with CON: = CRT:. Window
keys only ever reach the `vio:` channel. The queue holds 256 bytes;
more are dropped. RESET empties it.

Any SIO card turns off cpmemu's default console, so a VIO profile must
name its own: SIO-2 channel A on the cpmemu window. That also keeps the
MPU-A ROM's messages visible before CP/M switches CON: to CRT:.

---

## 8. A stock profile: `imsai-vio.cnf`

```
#: IMSAI 8080 with a VIO screen. CP/M uses the VIO window as CON:.
#: Type in the VIO window. QUIT at MON> leaves.
ROM       = ../rom/mpu-a-rom.hex
AUTOSTART = D800
FIF_DISKMAP = ../disks/FIF/diskmap-vio.json

FIF     = internal  # port FD         - IMSAI FIF disk
VIO     = on        # F000-FFFF       - IMSAI VIO video (screen + firmware)
#> vio-display.exe 13758
SIO2    = on        # ports 02-05     - IMSAI SIO-2 (A = console, B = VIO keyboard)

VIO_HOST      = 127.0.0.1
VIO_PORT_TCP  = 13758
VIO_AUTOSTART = on

[SIO2]
CHA      = cmd
CHA_BAUD = 9600
CHB      = vio:
```

The FIF drive A disk is a 54K CP/M with the VIO BIOS (section 10).
Exact keys follow GUIDE.md at the time of writing the profile.

---

## 9. Reset and snapshot

**Reset** clears the latch to 00 (screen blank) **(decided: assumed,
as U41's reset wiring was not traced)**. The screen RAM keeps its contents (2102s are static and
not cleared by reset); at power-on it follows `RAM_POWERON`. The
firmware's INIT sets 08h.

**Snapshot.** The RAM is already in the memory image. The card adds a
small section: the latch byte and the config it was saved with. The
keyboard queue is dropped. On restore the card resends RESET, MODE and
the whole buffer.

---

## 10. Software

| Where | What | Status |
|---|---|---|
| `viofm1.hex` | VIO firmware | Shipped already |
| `mpu-a-rom.hex` | MPU-A boot ROM | Shipped already |
| z80pack `cpm22.dsk` | 54K CP/M 2.2 with VIO BIOS, `CLSV.COM` | As-is in `disks\FIF\VIO` |
| z80pack `vio-stuff.dsk` | ALIENS, PACMAN, CRAWL, MYCHESSN, MYCONFIG, PENCILV1/V3, VIOPEN.COM + .MAC | As-is in `disks\FIF\VIO` |
| z80pack `vbasic.dsk` | VBASIC.COM and V* games: VBJACK, VBOX, VCRAPS, VDEMO, VDRAWPKR, VOTHELLO, VPOKER, VTEST | As-is in `disks\FIF\VIO` |
| z80pack `imdos202.dsk` | IMDOS 2.02, VIO devices VK1: and VK2: | As-is in `disks\FIF\VIO` |
| our `qpm22d01` | `VMODE.COM` (F init, S clear, R reset, I/N, U, V, C, L) | Shipped; BIOS clash in 4.2 |

All the z80pack disks are 256,256-byte 8-inch SSSD images, the FIF
format we already serve. They ship **as they are today**, one image
each, not reworked or merged **(decided)**: the diskmap names the
`.dsk` files directly, which FIF already supports (fifc's diskmap test
mounts a `.dsk` beside an `.unpacked`). `cpm22.dsk` is drive A in
`diskmap-vio.json`; the others mount on B-D or by `MOUNT`. A credit
file in the CROMEMCO.txt style covers them and the IMSAI ROMs (IMSAI is
defunct; posterity; removal contact), with z80pack's MIT notice for
anything taken from z80pack.

Pac-Man and similar names on vio-stuff are period hobbyist ports; we
would ship them as found, not promote them.

---

## 11. Limits of the emulation

- **Dark streaks** from CPU access during display are not drawn
  **(decided)**. They depend on the real CRT and beam timing, would be
  messy to emulate, and nothing depends on them.
- **Wait-state jumper** is not modelled; cpmemu's CPU_SPEED covers speed.
- **Analogue video** (sync, blanking, bloom) is not modelled; vio-display
  draws clean dots.
- **Megabyte bus (A16-A19)** is ignored; cpmemu has a 64K bus plus the
  banking MMU.
- **Only one VIO.** A second board at another address would need its own
  firmware build and window.

---

## 12. Decisions

Answered by Neil, 2026-12-27:

1. Real VIO board: no, and no plan to reproduce one. [VERIFY] items are
   settled from the manual, z80pack and the period software.
2. Keyboard source: both the VIO window and the cpmemu console.
3. `ROM=` overlapping VIOROM: refuse to start (exit 2).
4. z80pack disks: ship them as they are today, no rework.
5. Colours and scanlines: vio-display's own settings, no CNF keys.
6. Cursor keys: yes, mapped to the VIO control codes.
7. TCP 13758 for vio-display: yes.
8. MCP tools in the first release: `vio_text` (the screen as 24 lines
   of text, the cursor and the mode) and `vio_screenshot` (a PNG).

9. Dark streaks from CPU access: not drawn (section 11).
10. Reset clears the latch: assume yes (section 9).
11. A smaller QP/M build: there is none, and none is needed; the VIO
    machine runs z80pack's 54K CP/M (section 4.2).

---

## 13. Phases

1. **Card core. Done 2026-12-27.** Keys `VIO`, `VIO_BASE`, `VIO_ROM`
   (`VIO_HOST`, `VIO_PORT_TCP` and `VIO_AUTOSTART` come with phase 2),
   firmware load and ROM marking, the clash check, the memory watch, the
   latch, the MON> CARDS line and the snapshot section. The firmware is
   reloaded after a POWER cycle. `tests/vio/vio_core.py` calls INIT and
   CHAROUT and checks screen RAM, the latch, RESET and the empty socket.
   Found on the way: the `rom/viofm1.hex` shipped since 1.0 began with an
   assembler symbol table and had a space before every record, so it
   could never load. It is now plain Intel HEX (the same 2048 bytes as
   z80pack's copy).
2. **vio-display. Done 2026-12-27.** SDL3 window, character ROM from
   z80pack (converted to `vio-display/src/vio_charset.h`; credit in
   `packaging/licenses/VIO.txt`), the four modes, 40/12 scaling, reverse,
   the wire protocol (card side: 30 Hz, changed run only, full compare
   each second), keys `VIO_HOST`, `VIO_PORT_TCP`, `VIO_AUTOSTART`, the
   companion entry, window place, F1-F3 settings, packaging entries.
   `tests/vio/vio_picture.py` compares every dot of four pictures (80x24
   text with a reversed character, 40 columns + 256 characters + whole
   screen reverse, 12 lines + upper 128, blank) with its own model.
3. **Keyboard. Done 2026-12-27.** The `vio:` serial backend (any
   channel; transmit is dropped), the KEY message, the console merge
   (section 7), the key codes in vio-display (Enter 0D, Backspace 08,
   Tab 09, Esc 1B, Delete 7F, Ctrl+letter, cursor keys ^K ^J ^H ^L,
   Home ^^) and its `--type KEYS` test hook. `tests/vio/vio_keys.py`
   types through the window and the console and reads both back on
   port 04. MONT reads the 8251 at 02/03 (channel A), not port 04, so
   with `SIO2_CHA = cmd` its keys come from the cpmemu console only.
   Nothing in the profile calls MONT, so channel A stays the cpmemu
   window (section 7).
4. **Profile and disks. Done 2026-12-27.** `cpmemu/profiles/imsai-vio.cnf`
   (section 8, plus `CPU_SPEED = 4` like the other IMSAI profiles and
   welcome text); the four z80pack images unchanged in
   `disks\FIF\VIO\` (local corpus `dist\Disks\FIF\VIO\`) with
   `diskmap-vio.json` (A: cpm22, B: vio-stuff, C: vbasic, D: imdos202);
   `packaging/licenses/IMSAI.txt` (new: the IMSAI ROMs and the VIO
   disks); the profile in the shipped list and the GUIDE.md profile
   table. The MPU-A ROM boots drive A by itself and prints nothing on
   channel A. `tests/vio/vio_boot.py` boots to A> on the VIO screen,
   lists B-D, switches VMODE C, L and V and checks the latch, starts
   VBASIC (answers Y, 61440, A, Return, Return), loads and runs VDEMO.
   Also tried by hand: PACMAN plays; IMDOS boots when mounted as A
   (`FIF MOUNT A VIO/imdos202.dsk`, `GO D800`). The upper-128 question
   is settled (section 2.3).
5. **Finish. Done 2026-12-27.** A `vio.state` control-port method
   (latch, the 2K screen RAM, the firmware's cursor at F780/F781); the
   MCP tools `vio_text` (rows of text, mode, cursor, the reversed cells)
   and `vio_screenshot` (a 560x480 PNG, each scan drawn twice) in
   `mcp-bridge/src/bridge.py`, which reads the character set from
   `vio-display/src/vio_charset.h`; both draw from cpmemu's memory, so
   vio-display need not run. `tests/vio/vio_mcp.py` checks the text and
   cursor after the boot, a save / blank / restore round trip, and
   compares `vio_screenshot` dot for dot with vio-display's own picture.
   Docs: a VIO section in GUIDE.md section 7 (plus the package table,
   the component index and Appendix B), the companion tables in
   COMPANIONS.md, the mcp-bridge README; VIO_CARD.md is shipped in
   `docs\`. The profile editor lists VIO with the graphics cards; its
   card text comes from `card_desc.c`.
