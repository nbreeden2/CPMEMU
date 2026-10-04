# CPMEMU Altair 88-DCDD / FDC+ Disk Controller — Design Specification

*Status: draft. Nothing is built from this yet.*

This card emulates the **Altair 88-DCDD floppy disk controller** (and
its modern reimplementation, deramp.com's FDC+) — the streaming I/O
controller used by Altair-flavored CP/M 2.2 distributions and a
substantial software catalog (Lifeboat CP/M, WordStar, SuperCalc 2,
Zork, BDS-C, 8MB CP/M-on-HDD, and others).

Today CPMEMU boots IMSAI/Z80pack-flavored CP/M 3 via the FIF card on
port FDh talking to fdcServer. Altair-flavored CP/M 2.2 has a
different BIOS that talks to a different controller (ports 08h /
09h / 0Ah, streaming-style) with a different on-disk sector format.
This card slots in alongside FIF so both ecosystems coexist —
neither blocks the other.

The card is hardware-faithful at the I/O port boundary; the FDC+'s
"serial server" mode (PC speaks SDS protocol to a real Altair) is
**not** emulated here — see §11. From CP/M's perspective the new
card is indistinguishable from a real 88-DCDD reading real platters.

---

## Contents

1. [Goals](#1-goals)
2. [Non-goals](#2-non-goals)
3. [Architecture](#3-architecture)
4. [Port interface](#4-port-interface)
5. [Streaming-FDC semantics](#5-streaming-fdc-semantics)
6. [Sector format on disk](#6-sector-format-on-disk)
7. [Disk image file layout](#7-disk-image-file-layout)
8. [Boot path](#8-boot-path)
9. [CNF wiring](#9-cnf-wiring)
10. [Implementation order](#10-implementation-order)
11. [What this card does NOT do](#11-what-this-card-does-not-do)
12. [Open questions](#12-open-questions)

---

## 1. Goals

- **Boot stock Altair CP/M 2.2 disk images unmodified.** The .dsk
  files at `deramp.com/downloads/altair/software/8_inch_floppy/CPM/`
  must boot to `A>` with no patching. Pass criterion: type `B`
  at the ALTMON `.` prompt, watch CP/M load, run `DIR`, see files,
  exit a transient and warm-boot cleanly.
- **Bit-exact port emulation.** Every status bit and command bit
  documented in the BIOS source is honored. Programs that bypass
  BDOS and do raw FDC I/O (very rare on CP/M, but it happens) see
  the right answers.
- **Multiple drives.** The 88-DCDD supports up to 4 floppy drives;
  the FDC+ Serial Drive supports up to 16 in serial-server mode.
  Card supports 4 drives at minimum (drives A:–D:), with room to
  extend if a disk image actually exercises more.
- **Coexist with FIF.** The two cards claim disjoint port ranges
  (FIF at FDh; DCDD at 08h/09h/0Ah). A CPMEMU session can have
  both registered. CP/M sees whichever its BIOS talks to.
- **8MB hard-disk image support.** The `CPM22-8MBS-56K.DSK` /
  `BLANK-8MB.DSK` files use the same 88-DCDD interface but with
  more tracks (2048) and a hard-disk geometry. Optional but worth
  designing for from day one — same card, different geometry per
  drive.

## 2. Non-goals

- **No emulation of the FDC+ Serial Drive Server (SDS) protocol.**
  That protocol exists because real FDC+ hardware needs a wire to a
  PC; in emulator-land the .dsk file is already accessible. If a
  future need arises to drive real FDC+ hardware from CPMEMU
  (CPMEMU as the PC-side server), that's a separate card living on
  a serial port, not on this one. See §11.
- **No real-time platter rotation.** We "cheat" — the sector-true
  flag advances on demand rather than on a wall-clock timer. The
  BIOS does spin on sector-true polling, but a tight loop returning
  the right answer immediately works in practice (SimH's Altair
  model does the same thing). See §5.
- **No floppy media emulation.** No track-zero physical edge case
  beyond the TRACK0 status bit, no missing-disk detection beyond
  the timeout the BIOS already has, no write-protect notch beyond
  a CNF flag.
- **No 5.25" Minidisk drives in v1.** The same card design supports
  Minidisk geometry (4 tracks fewer, 16 sectors/track, different
  timing) but Minidisk images are a small fraction of the available
  software corpus. Add later if a disk image requires it.
- **No bit-level read/write head positioning emulation.** Step
  In / Step Out commands position the head; we model just the
  current-track integer and the TRACK0 flag, not seek time.

## 3. Architecture

```
┌────────────────────────────────────────────────────────┐
│  Emulated 8080/Z80 CPU (cpu.c)                         │
│         │                                              │
│         ▼                                              │
│  io.c    in(port) / out(port, val)                     │
│         │                                              │
│         ▼                                              │
│  s100_card_t dcdd_card  (src/dcdd.c)                   │
│         │                                              │
│         ▼                                              │
│  Streaming-FDC state machine:                          │
│    - current drive (0..3)                              │
│    - current track per drive (0..76)                   │
│    - track buffer (32 × 137 bytes = 4384 bytes)        │
│    - current byte offset within sector data port       │
│    - head-loaded flag                                  │
│    - sector "rotation" counter (0..31, advances on     │
│      sector-true poll)                                 │
│         │                                              │
│         ▼                                              │
│  Drive backends:                                       │
│    DRIVE_A = host/path/to/cpm48k.dsk    (file)         │
│    DRIVE_B = host/path/to/wordstar.dsk  (file)         │
│    DRIVE_C = (empty)                                   │
│    DRIVE_D = (empty)                                   │
└────────────────────────────────────────────────────────┘
```

Like `ptr300.c` and `sio2.c`, the card is registered as a single
`s100_card_t` claiming three ports. State is per-drive plus
controller-level (selected drive, head load).

Disk images are accessed via stdio (open / lseek / read / write)
not mmap. The file is open for the lifetime of the card; sector
reads do a `lseek(track * track_size); read(track_size)` into the
in-memory track buffer; sector access then pulls from the buffer.
That matches how the BIOS actually uses the controller — it always
reads a whole track at a time even though it presents a per-sector
API to BDOS.

## 4. Port interface

Three ports, all latched/streaming. All bits map exactly to what the
BIOS source defines.

### Port 08h — Drive Select / Drive Status

**OUT 08h, val** (DRVSLCT):
| Bits | Value | Meaning |
|---|---|---|
| 7   | 1 | Deselect all drives |
| 7   | 0 | Select drive in bits 0–3 |
| 3:0 | 0–3 | Drive number to select |

**IN 08h** (DRVSTAT):
| Bit | Name     | Active | Meaning |
|----:|----------|-------:|---------|
| 0   | sENWD    | 0=ready  | Enter New Write Data — set during a write when ready for next byte. We synthesize this; always 0 if write-mode + room in buffer, 1 otherwise. |
| 1   | sMOVEOK  | 0=ok     | OK to Move Head — set when head is positioned and not in motion. Always 0 in emulator. |
| 2   | sHDSTAT  | 0=loaded | Head Status Flag — 0 when head is loaded, 1 when retracted. Mirrors our head_loaded flag (inverted). |
| 3   | sDSKEN   | 0=on     | Disk Selected & Enabled — 0 when a drive is selected and powered. |
| 5   | sINTEN   | 0=on     | Interrupts Enabled — mirror of last OUT 09h interrupt-enable command. (BIOS only reads, never enables interrupts.) |
| 6   | sTRACK0  | 0=on     | On Track Zero — 0 when current track of selected drive is 0. |
| 7   | sNRDA    | 0=ready  | New Read Data Available — 0 when a byte is waiting in the data port; the BIOS polls this for byte-at-a-time reads. **Active-low. The BIOS uses `IN 08; ORA A; JM loop`** — sign bit set means loop. |

**No drive selected** (8h written with bit 7 = 1) returns 0xFF on all
status reads.

### Port 09h — Drive Command / Sector Position

**OUT 09h, val** (DRVCMD) — one-shot, executed on the rising edge of
each set bit:
| Bit | Name      | Action |
|----:|-----------|--------|
| 0   | cSTEPI    | Step head IN (track++). Capped at 76. |
| 1   | cSTEPO    | Step head OUT (track--). Floor at 0; sets sTRACK0=0 at floor. |
| 2   | cHDLOAD   | Head load. Sets head_loaded=1, sHDSTAT=0. |
| 3   | cHDUNLD   | Head unload. Sets head_loaded=0, sHDSTAT=1. Also stops any in-flight read. |
| 4   | cINTEN    | Interrupt enable. Updates the sINTEN status bit. No actual interrupts generated in v1. |
| 5   | cINTDIS   | Interrupt disable. |
| 6   | cHCSON    | Head current reduction for tracks ≥43. Ignored — no thermal model. |
| 7   | cWRTEN    | Write enable. Required before any data-port OUT lands on disk. |

Multiple bits in one OUT are valid (e.g. STEPI + HDLOAD). Each is
processed independently.

**IN 09h** (DRVSEC):
| Bits | Name      | Meaning |
|-----:|-----------|---------|
| 0    | sNEWSEC   | Sector True — 0 when the sector under the head matches the rotation counter. Drives the BIOS's per-sector polling loop. **Active-low.** |
| 1–5  | (sector # 0–31) | Current sector number (5-bit). Counter wraps 0→31→0 over a "revolution". |
| 7    | (reserved) | 0 |

The sector counter advances every time the BIOS reads DRVSEC and the
previous read had sNEWSEC=0 — i.e. we report sector N once, then on
the next read of DRVSEC the counter increments and sNEWSEC stays 0.
This makes the BIOS's "wait for sector N" loop terminate after N
sector-true cycles (matches real platter rotation in behavior, not
in timing).

### Port 0Ah — Read/Write Data

**IN 0Ah** (DRVDATA):
- Returns one byte from the in-memory sector buffer.
- Advances the byte offset (0..136).
- After the last byte (offset 137 for data tracks, 133 for system
  tracks), reading more bytes returns 0xFF and may also be the
  trigger for "sector finished" → advance sector counter on next
  DRVSEC poll. (To be confirmed in §12.)
- If head is unloaded or no drive selected, returns 0xFF.

**OUT 0Ah, val** (DRVDATA write):
- Only valid if cWRTEN was issued recently AND a sector was
  positioned via the rotation counter.
- Buffers up to 137 bytes; on the 137th byte the sector is flushed
  to the .dsk file at the correct offset.
- Each write also recomputes the on-the-fly checksum (see §6).

## 5. Streaming-FDC semantics

The 88-DCDD is a **streaming** controller — sectors aren't buffered
in the card. The BIOS reads a sector by:

1. Stepping the head to the right track (`STEPI` / `STEPO`).
2. Loading the head (`HDLOAD`).
3. Polling DRVSEC (port 09h) until sNEWSEC=0 AND sector number
   matches what BIOS wants.
4. Reading 133 or 137 bytes from port 0Ah, one byte at a time.
   Between bytes, the BIOS spins on sNRDA (port 08h bit 7).

In real hardware, sNRDA pulses every ~64 cycles at 2 MHz (~32 µs)
as the platter rotates. The BIOS read loop is exactly fast enough to
keep up.

**Our approach: don't model rotation in wall-clock time.** Just have
sNRDA "always ready" once a sector is positioned, and have the
sector counter advance on each DRVSEC poll until it matches the
requested sector. This is what SimH does and the BIOS doesn't care —
the BIOS *only* checks the status bits, not how long they take.

The one place rotation timing leaks in: `dNxtSec` in BIOS.ASM has
a 1.4-second timeout that fires "disk not ready" if sector-true
never asserts. We make sure sector-true asserts in well under
1.4s — trivially satisfied by "advance every poll".

**Practical state model per drive:**
```c
typedef struct {
    int   fd;           // open .dsk file, or -1
    char *path;
    int   readonly;
    int   current_track;     // 0..76
    int   head_loaded;       // 0 or 1
    int   sector_counter;    // 0..31, advances on DRVSEC poll
    uint8_t track_buf[32*137]; // pre-loaded on track change
    int   track_loaded;      // 0 = buf empty, 1 = buf matches current_track
    int   data_offset;       // 0..136 within current sector
    int   write_enabled;     // mirror of last cWRTEN
    int   write_dirty;       // 1 if track_buf has unwritten data
} dcdd_drive_t;
```

Controller-level state: `selected_drive` (0..3 or -1), `interrupt_enabled`.

## 6. Sector format on disk

**Empirically resolved 2026-05-20.** All sectors are **137 bytes
uniformly** in the .dsk file regardless of track:

```
offset 0:     track number, with sync bit 0x80 OR'd in
offset 1:     sector number (logical) on data tracks; small
              constant on system tracks (see disk-format docs)
offset 2-3:   zero / framing bytes
offset 4-130: payload, layout differs per track type (see BIOS.ASM)
offset 131..: stop byte / checksum (BIOS-specific)
```

Sector → file offset: `track * 32 * 137 + sector * 137`. Uniform
formula across all 77 tracks. The .dsk file is 337,664 bytes:
`32 * 137 * 77 = 337,408` plus a 256-byte trailing pad we ignore.

### The 138-byte write trailer (the gotcha)

The BIOS *reads* sectors as 137 bytes (per the file format above)
but *writes* sectors as **138 bytes**: 137 bytes of payload + 1
trailing "CRC/stop" byte that the on-disk file format does not
store. Real 88-DCDD hardware writes that trailer to the floppy
media as part of the inter-sector framing; the SDS protocol and
.dsk file format both discard it.

This bit us during implementation. Our card has to:
1. Accept 138 byte writes per sector before the BIOS's polling
   loop terminates. Don't gate `sENWD` on `data_offset < 137` —
   that starves the BIOS on the 138th byte and it polls forever.
2. Silently discard bytes past offset 137 in the sector buffer.
3. Flush 137 bytes to file on the 137th write; let the 138th go
   to the bit bucket.

### sNEWSEC must pulse, not stay LOW

Naive "always at a sector boundary" doesn't work. The BIOS does a
**rising-then-falling edge detect** on bit 0 of port 09h:

```asm
; wait for sNEWSEC HIGH (between sectors)
.poll1: IN A,(9) / RRCA / JP NC,.poll1
; wait for sNEWSEC LOW (sector boundary)
.poll2: IN A,(9) / RRCA / JP C,.poll2
```

If we leave sNEWSEC permanently LOW the first loop never exits.
Our implementation cycles a `phase` counter 0..3 per drive; on
phase 0 sNEWSEC is LOW (boundary) and on 1..3 it's HIGH. The
sector counter advances on the HIGH→LOW transition. This makes
the BIOS see exactly the pulse pattern it expects without modeling
wall-clock platter rotation.

**Checksum** is the 8-bit sum of all bytes in the sector including
the stop byte; the checksum byte itself is chosen so the total
modular sum is zero. The BIOS recomputes on every read and rejects
mismatches.

**Sector skew (data tracks only):** The BIOS reads sectors in
logical order 0,1,2,..., but the on-disk physical order is skewed.
Physical sector P maps to logical sector L via `L = (P * 17) mod
32`. The BIOS does this remap; the card just serves physical
sectors in physical order from the buffer.

## 7. Disk image file layout

The .dsk files in `FDC+/Disks/` are **raw track concatenations** —
no header, no metadata, no per-sector framing beyond what's in the
sector itself.

For an 8" SSSD image:
```
offset 0:        track 0, sector 0, all 133 bytes
offset 133:      track 0, sector 1
...
offset 4256:     track 0, sector 31
offset 4384:     track 1, sector 0 (still system track at 133 bytes)
...
offset ~26340:   track 6, sector 0 (now data tracks at 136 bytes)
...
offset 337407:   track 76, sector 31, last byte
```

Total: `6 * 32 * 133 + 71 * 32 * 136 = 25,536 + 308,992 = 334,528`
or thereabouts, depending on exact track-format mix. The actual
.dsk files are 337,664 — slight overhead we'll empirically resolve.

**Sector → file offset:**
```c
static off_t sector_offset(int track, int sector) {
    if (track < 6)
        return track * 32 * 133 + sector * 133;
    else
        return 6 * 32 * 133 + (track - 6) * 32 * 136 + sector * 136;
}
```

(Or, if the .dsk files actually use 137 bytes/sector uniformly, that
formula simplifies. To verify — see §10 step 2.)

**8MB hard disk** images have different geometry (likely 2048 tracks,
32 sectors, 137 bytes each = 8,978,432 bytes — which matches the
file size). The card handles geometry per-drive: each drive has its
own (`tracks_per_disk`, `sector_size`) tuple set at mount time based
on file size.

## 8. Boot path

### 8.1 Terminology

Three different things live in the bootstrap chain and they're easy
to conflate. Glossary:

- **Boot ROM** — the EPROM on the disk controller card itself (or
  on a separate monitor card). Small (≤2 KB). Lives at a fixed
  high-memory address. Read by the CPU at power-on. Its only job
  is to read sector 0 of track 0 of drive 0 into RAM and jump to
  it. *This is what `DBL.HEX`, `HDBL.HEX`, `MDBL.HEX`, `MBL.HEX`,
  `ALTMON.HEX`, `TURMON.HEX`, and the user-supplied `FDC+.HEX`
  are.*
- **Disk boot sector** — the first ~4 KB of the disk's track 0.
  This is BOOT.ASM compiled. Loaded into RAM at `0x0000` by the
  boot ROM. Its job is to load the rest of CP/M (CCP, BDOS, BIOS)
  from the remaining system tracks.
- **CP/M resident system** — CCP + BDOS + BIOS, loaded by the disk
  boot sector to addresses calculated from the disk image's
  MEMSIZE (e.g. 0xA400 for 48K, 0xE400 for 56K). Lives in high
  RAM and is the running CP/M.

The disk image ships with the boot sector and the resident system
**already baked in**. The boot ROM is the only piece CPMEMU has to
load — everything else comes off the disk via the DCDD card.

### 8.2 Available boot-loader ROM variants

The Altair / FDC+ ecosystem has several boot ROM flavors depending
on what kind of drive is attached. Standalone HEX files are all in
`FDC+/CODE/`:

| ROM | ORG | Purpose |
|---|---|---|
| `DBL.HEX` | 0xFF00 | Original 88-DCDD floppy boot loader, 32-sector geometry |
| `DBL33.HEX` | 0xFF00 | DBL variant for 33-sector floppy format |
| `MDBL.HEX` | 0xFF00 | Minidisk Boot Loader (5.25") |
| `HDBL.HEX` | 0xFC00 | Hard Disk Boot Loader (8MB HDD path) |
| `MBL.HEX` | 0xFF00 | Multi-Boot Loader — chooser ROM |
| `TURMON.HEX` | 0xFF00 | Turnkey monitor (combined boot + minimal monitor) |
| `ALTMON.HEX` | 0xF800 | Altair Monitor (general-purpose; `B` cmd jumps to disk-boot ROM at FF00) |
| `FDC+.HEX` | (user) | **User-supplied.** Combined ROM bundling ALTMON at F800 and a CDBL-style boot loader at FC00. The intended ROM for CPMEMU's Altair profile. |

### 8.3 CPMEMU boot flow (intended)

1. **Load the boot ROM.** Use the existing `ROM=` CNF entry to load
   `FDC+.HEX` (or any of the variants above) at its ORG address.
2. **Mount the disk.** Point `DCDD_DRIVE_A` at a bootable .dsk image
   (e.g. `cpm48k.dsk`).
3. **Start the boot.** Two equivalent paths:
   - `GO F800` → drops at the ALTMON `.` prompt → type `B` →
     ALTMON's B command jumps to FC00 (or FF00, depending on which
     ROM you loaded) → that's the CDBL/DBL boot loader → loads the
     CP/M boot sector → loads CCP/BDOS/BIOS → `A>` prompt.
   - `GO FC00` (or `GO FF00`) — straight to the disk boot loader,
     skip the monitor. For scripted boot / faster cold-start.

CPMEMU treats the boot ROM as opaque bytes — it just provides the
address space and the disk-controller card. The ROM does the work.

### 8.4 What CPMEMU does NOT have to do

- **Assemble BOOT.ASM or BIOS.ASM.** Those are on the disk already.
  The .ASM files in `FDC+/CODE/` are reference sources from when
  the disks were originally built; we don't recompile them.
- **Patch CP/M for memory size.** Each `cpm<N>K.dsk` is pre-built
  for its declared MEMSIZE; BOOT.ASM's CCPBASE formula was evaluated
  at disk-build time. The boot sector encodes the right load
  addresses for its own MEMSIZE. CPMEMU just runs whatever the
  disk tells it to.
- **Provide a separate DBL.** If the user's `FDC+.HEX` includes a
  CDBL at FC00, that's the boot loader. If they load just
  `ALTMON.HEX`, they'd also need `DBL.HEX` (or one of the variants)
  at its respective ORG. Either way it's `ROM=`-mechanism territory,
  not card territory.

## 9. CNF wiring

```ini
[DCDD]
; Per-drive image mounts. A-D drive letters. Each value is a host
; path to a .dsk file; omit to leave the drive unmounted.
DRIVE_A = ..\..\..\FDC+\Disks\cpm48k.dsk
DRIVE_B = ..\..\..\FDC+\Disks\wordstar.dsk
DRIVE_C =
DRIVE_D =

; Read-only protection. Comma-separated list of drive letters.
READONLY = C,D
```

The CNF parser auto-prefixes a section header to the keys inside
it, so `[DCDD]` + `DRIVE_A =` resolves to the same key as a bare
`DCDD_DRIVE_A =` at the top level. Match the convention used by
`[SIO2]` / `[SIO88]` in the other shipped profiles.

The card is always registered (ports 08/09/0A always claimed), so
`MON> CARDS` lists it whether or not any drive is mounted.

**ROM=** is the existing CNF mechanism for loading a HEX file into
the address range it specifies. For Altair operation, point it at
the user-supplied `FDC+.HEX` (which bundles ALTMON @ F800 + CDBL
@ FC00). For an IMSAI / Z80pack profile, point it at `MEMON80.HEX`
as today. The same exe boots either ecosystem; the choice lives
in the per-profile CNF.

If `ROM=` only accepts a single file, accept either:
- A pre-merged single HEX (the user's `FDC+.HEX` is already this).
- Extend the CNF parser to take a list (`ROM = altmon.hex, dbl.hex`)
  so an Altair profile composed of two stock ROMs can be loaded as
  one entry. Cheap addition; defer until needed.

For a turnkey "boot an Altair disk" experience, ship a
`profiles/altair.cnf` profile that bundles:
- ROM = fdcp.hex   (user-supplied)
- DCDD_DRIVE_A = cpm48k.dsk
- CPU = 8080 (or Z80 — works either way)
- AUTOSTART = F800

`cpmemu --profile altair` then drops you at the ALTMON `.` prompt
on launch.

## 10. Implementation order

Each step is a verifiable checkpoint.

1. **Skeleton card.** New `src/dcdd.c` + `src/dcdd.h`. Claims ports
   08h, 09h, 0Ah. All reads return 0xFF, all writes are no-ops.
   `MON> CARDS` lists "DCDD". No disk file backend yet. Verify:
   build clean, register correctly.

2. **Disk image format probe.** Read the first ~1 KB of
   `cpm48k.dsk` (offset 0..4384) and inspect with `xxd`. Find the
   actual sector-size boundary by looking for the sync-byte pattern
   `80 xx 00 00 ...` (track 0 with high bit). Confirm whether
   sectors are 133, 136, or 137 bytes in the file. Update `§7`
   formula. **Do this before writing the byte-by-byte logic.**

3. **Status + drive-select state.** Implement port 08h IN/OUT with
   real status bits. Read DRVSTAT from `MON> INP 08`. No data yet.

4. **Track buffer + sector counter.** Implement port 09h IN/OUT.
   Step in/out, head load/unload work. Sector counter advances on
   DRVSEC poll. No data transfer yet.

5. **Data port.** Implement port 0Ah IN. Connect to track buffer
   from a stub file (cpm48k.dsk). Verify a single sector reads
   correctly by hand: do the OUT/poll/IN sequence from `MON>` and
   check byte-by-byte against the .dsk file.

6. **Boot.** Load the user-supplied `FDC+.HEX` via the `ROM=`
   mechanism (it covers ALTMON @ F800 + CDBL @ FC00 in one
   bundle). `GO F800`, type `B` to ALTMON, which calls CDBL at
   FC00, which loads the disk boot sector, which loads CP/M. **Pass
   criterion**: see the CP/M banner and `A>` prompt.
   Alternative cold-boot path that skips the monitor: `GO FC00`.

7. **Run a transient.** `DIR`, `STAT`, `PIP A:=B:FOO.TXT`. Verify
   warm boot works (returning to `A>`). At this point we have a
   working CP/M 2.2 Altair system.

8. **Writes.** Implement port 0Ah OUT + cWRTEN gating. Verify with
   `PIP B:NEW.TXT=CON:` then `DIR` shows the file.

9. **Multi-drive + 8MB hard disk.** Mount drives B–D. Mount the
   8MB image as one drive (different geometry — confirm sector
   offsets correct for the larger track count).

10. **Polish:** CNF, `MON> CARDS` status string ("3 drives, B/W"
    or similar), `MON> DCDD` diagnostic command listing mounted
    drives + current track per drive.

## 11. What this card does NOT do

These items are intentionally out of scope. Note them here so
future-us doesn't accidentally re-litigate the decision.

- **FDC+ Serial Drive Server (SDS) protocol.** Not implemented in
  this card. If we ever want CPMEMU to *be* the PC-side server for
  a physical Altair connected via serial, that's a separate
  backend on a 88-2SIO channel — the existing serial-card layer
  already supports TCP listeners and could host an `sds:` backend
  spec that talks the SDS protocol to a real FDC+ over the wire.
  Independent design, independent file. See `FDC+/Example/` for
  the reference C implementation we'd port.

- **Floppy timing fidelity.** No rotation period, no head-load
  delay, no seek time. CP/M doesn't care; programs that
  benchmark disk speed will see infinitely fast disks. If we ever
  want realistic timing for fidelity reasons, add cycle accounting
  to the sector counter and NRDA assertions.

- **Real interrupts.** The cINTEN command is accepted and the
  sINTEN status bit reflects state, but no actual 8080 interrupt
  is raised by the card. CP/M BIOS doesn't use FDC interrupts.

- **Minidisk (5.25") geometry.** v1 supports 8" SSSD and 8MB HDD
  geometry. Adding Minidisk is a per-drive constant change, not a
  rearchitecture.

## 12. Open questions

1. ~~Actual on-disk sector size.~~ **Resolved 2026-05-20: 137
   bytes uniformly. The BIOS *writes* 138 bytes per sector with
   one trailing byte discarded by the file format. See §6.**

2. ~~What does "end of sector" look like to the BIOS?~~ **Resolved:
   the BIOS counts bytes and stops. Reads exactly 137 bytes then
   returns. No "tail polling".**

3. **Skew table** in BIOS.ASM is for data tracks only. Do we need
   to honor it in the card, or does the BIOS handle the remap
   on its end (so the card just serves physical sectors)? Likely
   the latter — the card serves what's on disk, the BIOS does the
   logical-to-physical map. To confirm.

4. **8MB drive — RESOLVED 2026-10-04 (read/write).** The FDC+ "8Mb
   Altair 8 inch" drive (2,048 tracks, 8,978,432-byte image) mounts
   and reads/writes like a floppy. What it took:
   - The 8Mb BIOS picks the sector format from `track AND 7Fh`:
     system format (data at +3) wherever that is < 6, i.e. tracks
     0-5, 128-133, 256-261, ... and writes those sectors as **133
     bytes + a trailing zero (134)**, not 137. `dcdd.c` used to flush
     a sector only at byte 137, so those writes never reached the
     file. Sectors are now marked dirty and flushed when the head
     leaves them (sector advance, step, head unload, deselect,
     unmount, snapshot, shutdown); full 137-byte sectors still flush
     immediately.
   - The earlier "logical vs physical track mapping" concern was a
     misreading: the header sync byte holds only `track AND 7Fh`
     (`0x82` = any track 2 mod 128). The card's step counter was
     always right and needs no translation.
   - Usage per the FDC+ manual: 8Mb CP/M (`CPM22-8MB-56K.DSK`)
     expects **8MB images on A:/B: and 77-track floppies on C:/D:**.
     Not enforced by the card (the BIOS's DPH table decides, as on
     real hardware).
   - Verified by booting `CPM22-8MB-56K.DSK` and running PIP `[V]` on
     14 x 40K files to the blank 8MB B: (crossing the 128-133 system
     band), a cold restart, and an independent decode. All 65,536
     sectors pass the BIOS checksum rule and every file is
     byte-identical.

5. **Coexistence with FIF in a single profile.** Can the same
   CPMEMU instance have both DCDD and FIF cards active? They claim
   disjoint ports, so yes mechanically — but does either BIOS look
   at the other's ports and get confused? Should be fine since
   different disk distributions use different BIOSes; verify after
   v1 ships.

6. **Card name.** `DCDD` (matches BIOS equates), `ALTAIR_FDC`
   (clearer to the user), `FDCP` (matches the modern card name)?
   Spec uses `DCDD` in C, `ALTAIR_FDC` in the CNF section header.
   Confirm naming before §10 step 1.

7. **`ROM=` multi-file support.** Today `ROM=` takes one path. For
   Altair operation we expect a single combined `FDC+.HEX`, so
   one file is enough — but if the user wants to use stock
   `ALTMON.HEX` + `DBL.HEX` as separate ROMs, the parser would
   need to accept a list. Trivial to add; defer until someone
   actually wants to load two separate HEXes.

---

## See also

- [FDC+/CODE/FDC+ Manual.pdf](FDC+/CODE/FDC+%20Manual.pdf) — the
  primary deramp.com user-manual for the FDC+ card
- [BIOS.ASM](FDC+/CODE/BIOS.ASM), [BOOT.ASM](FDC+/CODE/BOOT.ASM) —
  the on-disk-baked source we're targeting compatibility against
- [ALTMON.ASM](FDC+/ALTMON/ALTMON.ASM) — Altair monitor ROM source
- [DBL.ASM](FDC+/CODE/DBL.ASM), [HDBL.ASM](FDC+/CODE/HDBL.ASM),
  [MDBL.ASM](FDC+/CODE/MDBL.ASM), [MBL.ASM](FDC+/CODE/MBL.ASM),
  [TURMON.ASM](FDC+/CODE/TURMON.ASM) — boot ROM variant sources
- Pre-built HEX files for all of the above in `FDC+/CODE/`
- [FDC Serial Server Protocol.txt](FDC+/FDC%20Serial%20Server%20Protocol.txt) —
  the SDS protocol spec (NOT implemented here; informational only)
- [FDC+/Example/](FDC+/Example/) — the reference Linux server, useful
  if we later build the SDS-server-mode complement
- [ADDING_A_CARD.md](ADDING_A_CARD.md) — general process this card
  follows
- [MODEM_CARD.md](MODEM_CARD.md), [SOUND_CARD.md](SOUND_CARD.md) —
  precedents for design-doc-first card development
