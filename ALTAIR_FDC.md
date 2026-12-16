# CPMEMU Altair 88-DCDD Disk Controller

The `DCDD` card emulates the **MITS Altair 88-DCDD floppy disk
controller**, as reimplemented by deramp.com's FDC+. It runs the
Altair flavour of CP/M 2.2 and its software (Lifeboat CP/M, WordStar,
SuperCalc 2, Zork, BDS C, the FDC+ 8MB "hard disk" CP/M) straight from
the `.dsk` images published for real Altairs, with no patching.

The card copies the controller's three I/O ports (08h-0Ah) exactly, so
CP/M's own BIOS, read from the disk, drives it as it would a real
88-DCDD.

New to the Altair? Start with the [Quick start](#quick-start). The
numbered sections after it are the reference.

---

## Quick start

### Boot Altair CP/M

1. Start the `altair` profile (an Altair 8800 with the 88-DCDD, an
   88-2SIO console, and 48K CP/M on drive A:):

   ```
   cpmemu --profile altair
   ```

2. At `MON>`, start the ALTMON monitor ROM, then type `BOOT` at its
   `*` prompt:

   ```
   MON> GO F800
   *BOOT
   ```

   CP/M loads from drive A: and gives the `A>` prompt.

3. To change disks, go back to `MON>` with Ctrl-\ and use `DCDD`:

   ```
   MON> DCDD DIR
   MON> DCDD MOUNT B wordstar.dsk
   MON> GO
   ```

   Then press Ctrl-C at `A>` so CP/M logs in the new disk.

### The shipped profiles

| Profile | CP/M | Drives | Boot |
|---|---|---|---|
| `altair` | 48K CP/M 2.2 | A: `cpm48k.dsk` | `GO F800`, then `BOOT` at `*` |
| `altair63k` | 63K CP/M 2.2 | A: `cpm63k.dsk` | `GO FF00` (straight into the disk boot loader) |
| `altair8mb` | 56K CP/M 2.2 for the FDC+ 8MB drive | A: `CPM22-8MB-56K.DSK`, B: `BLANK-8MB.DSK`, C: `blank2.dsk` | `GO F800`, then `BOOT` at `*`; the prompt is `A0>` |

All three use the 88-2SIO card for the console (channel A) and put a
raw TCP wire on channel B (`tcp-listen:13742`), for file transfer with
a terminal program. They also open the Altair front panel
([FRONT_PANEL.md](FRONT_PANEL.md)).

### Disk images

The images live in `disks\DCDD\`:

| Image | Contents |
|---|---|
| `cpm48k.dsk`, `cpm56k.dsk`, `cpm63k.dsk` | Bootable CP/M 2.2 for 48K, 56K and 63K |
| `cpm22b23-56k.dsk` | CP/M 2.2 build b23, 56K (see [section 6](#6-what-the-card-does-not-do)) |
| `LIFEBOAT-CPM22-48K.DSK` | Lifeboat CP/M 2.2, 48K |
| `bdsc.dsk`, `wordstar.dsk`, `supercalc2.dsk`, `zork.dsk` | BDS C, WordStar, SuperCalc 2, Zork |
| `CPM48K_UTILITIES.dsk`, `sutils.dsk`, `sysdev.dsk`, `games.dsk` | Utilities, development tools and games |
| `blank1.dsk`, `blank2.dsk`, `blank3.dsk` | Empty 8" floppies |
| `CPM22-8MB-56K.DSK`, `BLANK-8MB.DSK` | 8MB drive: bootable CP/M and an empty disk |

These are Altair-format images. They can't be used on the IMSAI FIF
controller, and the FIF's `disks\FIF\` images can't be used here.

---

## 1. Configuration

A profile turns the card on and keeps its drive mounts in a separate
file that it `INCLUDE`s. This is the `altair` profile's card part:

```
ROM = ..\rom\FDCBOOT-F800.HEX

DCDD    = on
SIO88   = on

INCLUDE DCDD.disks.cnf
```

and `DCDD.disks.cnf`:

```
[DCDD]
PATH    = ..\disks\DCDD\
DRIVE_A = cpm48k.dsk
```

| Key | Meaning |
|---|---|
| `DCDD` | `on` fits the card (ports 08h-0Ah). Off by default, like every card. |
| `PATH` | Folder for the images, relative to the CNF file. |
| `DRIVE_A` ... `DRIVE_D` | The image on each drive. A bare filename is taken from `PATH`; a name with a folder in it is used as given. Leave a drive out to leave it empty. |
| `READONLY` | Drives to write-protect, as letters: `READONLY = C,D`. Writes to them are ignored. |

Inside `[DCDD]` the keys get the section name in front, so `DRIVE_A`
there is the same key as `DCDD_DRIVE_A` outside any section.

**Keep the `[DCDD]` keys in their own file.** `MON> DCDD MOUNT` and
`UNMOUNT` rewrite that file so the change is still there next time. If
the `[DCDD]` keys share a file with other settings, cpmemu won't
rewrite it and warns: "mixes [DCDD] entries with other config; MON>
DCDD persistence disabled for this file".

**One disk controller at a time.** FIF, DCDD and CFDC (Cromemco) are
alternatives. If a profile turns on more than one, cpmemu keeps one and
says so, for example "FIF turned off - DCDD is the active disk
controller (only one at a time)".

### 1.1 Boot ROMs

| ROM | Where | Use |
|---|---|---|
| `rom\FDCBOOT-F800.HEX` | F800-FFFF | ALTMON 1.11 monitor with the disk boot loader. `GO F800`, then `BOOT` at the `*` prompt. |
| `rom\FDCBOOT-FF00.hex` | FF00 | The disk boot loader alone. `GO FF00` boots drive A: at once. |

The ROM only loads the first sectors of drive A:. The rest of CP/M
comes off the disk, which is built for its own memory size.

## 2. MON> DCDD

| Command | Effect |
|---|---|
| `DCDD` | The `PATH` folder and all four drives. |
| `DCDD A` | One drive: its image, track count, and `[R/O]` if protected. |
| `DCDD DIR` | The images (`.dsk`, `.hdd`) in the `PATH` folder. |
| `DCDD MOUNT B file` | Put an image on a drive. A bare name comes from `PATH`. |
| `DCDD UNMOUNT B` | Empty a drive. |

`DCDD` can be shortened to `DC`. Mounting or unmounting saves the
change to the profile's DCDD include file. Afterwards press Ctrl-C at
the CP/M prompt so CP/M logs in the new disk.

## 3. Image format

An image is a plain copy of the disk, track by track: 32 sectors per
track, **137 bytes per sector** on every track, with no header. A
sector is at byte `track * 32 * 137 + sector * 137`.

| Drive | Tracks | Image size |
|---|---|---|
| 8" floppy | 77 | 337,568 bytes (most images carry 96 bytes of padding: 337,664) |
| FDC+ 8MB drive | 2,048 | 8,978,432 bytes |

The card works out the drive type from the file size when it mounts the
image. Any other size (a 5.25" Minidisk image, or a truncated file) is
refused.

What a sector holds (the track number with bit 7 set, the sector
number, the data, the stop byte and the checksum) is the BIOS's
business. The card stores and returns the bytes as they are.

### 3.1 The 8MB drive

- 8MB CP/M (`CPM22-8MB-56K.DSK`) expects **8MB images on A: and B:**
  and normal 77-track floppies on C: and D:, as the FDC+ manual says.
  The card doesn't enforce this; the BIOS's drive table decides, as on
  real hardware.
- The BIOS uses the short system-track sector layout wherever
  `track AND 7Fh` is below 6 (tracks 0-5, 128-133, 256-261 ...) and
  writes those sectors as 133 bytes plus a zero. The card saves a
  sector when the head moves on from it, so short writes reach the
  file too.

## 4. Port interface

All status bits are active low: 0 means the condition is true.

### Port 08h - drive select (OUT) / drive status (IN)

**OUT 08h:** bit 7 = 1 deselects all drives; otherwise bits 0-3 select
drive 0-3 (A:-D:).

**IN 08h:**

| Bit | Name | 0 means |
|---:|---|---|
| 0 | ENWD | Ready for the next write byte (head loaded and write enabled) |
| 1 | MOVEOK | Head may move (always, as head movement is instant) |
| 2 | HDSTAT | Head loaded |
| 3 | DSKEN | Drive selected |
| 5 | INTEN | Interrupts enabled (follows the last INTEN / INTDIS command) |
| 6 | TRACK0 | Head on track 0 |
| 7 | NRDA | Read data ready (whenever the head is loaded) |

With no drive selected the port reads FFh. A selected drive with no
disk reads 00h, so the BIOS reads garbage, fails its checksum and
reports a BDOS error instead of hanging. (A real Altair hangs here.)

### Port 09h - command (OUT) / sector position (IN)

**OUT 09h:** each set bit is a command; several can be sent at once.

| Bit | Command | Effect |
|---:|---|---|
| 0 | STEPI | Step in one track (up to the last track) |
| 1 | STEPO | Step out one track (down to track 0) |
| 2 | HDLOAD | Load the head |
| 3 | HDUNLD | Unload the head |
| 4 | INTEN | Set the INTEN status bit (no interrupt is ever raised) |
| 5 | INTDIS | Clear it |
| 6 | HCSON | Head current switch: ignored |
| 7 | WRTEN | Enable writing; stays on |

**IN 09h:** bit 0 is SECTOR TRUE (0 at a sector boundary), bits 1-5
the sector now under the head (0-31). With the head unloaded the port
reads FFh.

The platter isn't timed. Each read of port 09h moves it a quarter of a
sector: bit 0 reads 1 three times, then 0 once with the next sector
number. The BIOS waits for bit 0 to go high and then low, so it sees
the pulse it expects and finds its sector within one turn.

### Port 0Ah - data

**IN 0Ah** returns the next byte of the sector under the head, up to
137 bytes; after that, and with the head unloaded or no disk, FFh.

**OUT 0Ah** (with WRTEN given and the head loaded) writes the next byte
of the sector. The BIOS sends 138 bytes per sector; the 138th, a
trailing byte that the image doesn't store, is dropped. A full
137-byte sector is saved at once; a shorter one when the head moves
on.

## 5. Snapshots

`MON> SAVE` and `RESTORE` include the card: the selected drive, each
drive's track, head and sector position, and any sector being written.
Pending writes are saved to the image first.

## 6. What the card does not do

- **No disk timing.** Seeks, head loading and rotation take no time,
  so programs that measure disk speed see an infinitely fast disk.
- **No FDC+ track-buffer (burst) mode.** This is an FDC+ extension
  that some fast CP/M builds, such as `cpm22b23-56k.dsk`, use for
  writing. Writes from those builds don't work on this card.
- **No interrupts.** CP/M's BIOS doesn't use them.
- **No 5.25" Minidisk drives.**
- **No FDC+ Serial Drive Server.** That protocol lets a real FDC+ use
  disks kept on a PC. In the emulator the images are already on the
  PC, so it isn't needed.

## 7. References

- deramp.com's FDC+ pages and manual, and the Altair disk images:
  <https://deramp.com/fdc_plus.html>
- The FDC+ manual, BIOS and boot-loader sources (BIOS.ASM, BOOT.ASM,
  ALTMON.ASM, DBL.ASM and others) are kept in the `FDC+\` folder of the
  source tree, not in this package.
- [GUIDE.md](GUIDE.md): profiles, the 88-2SIO card and serial backends.
- [MONITOR.md](MONITOR.md): `MON>` commands.
