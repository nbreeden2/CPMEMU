# CPMEMU Disk Activity Display + Disk Timing

`disk-display.exe` is a window that shows the disks at work: a picture of
the platter with sectors lighting up as they are read and written,
7-segment readouts of the last access (drive, track, side, sector, DMA,
result), and the list of mounted drives. It is a separate SDL3 program,
like the front panel and the other displays: disk-display listens on a
TCP port, cpmemu connects to it.

**Disk timing** is a separate switch for the IMSAI FIF. With it on, disk
access takes about as long as on a real 8" drive (seek, head load,
rotation, one sector), so you can watch a `DIR` crawl and the head step
across the platter. Timing is for the IMSAI FIF only.

New to it? Start with the [Quick start](#quick-start). The numbered
sections after it are the reference.

---

## Quick start

### Turn the window on

No shipped profile turns the display on. Add these lines to a profile (or
switch on the "Disk activity display" card in the profile editor):

```ini
DISKVIEW           = on                ; connect to disk-display
DISKVIEW_AUTOSTART = on                ; cpmemu starts disk-display.exe
#> disk-display.exe --port 13795
```

With `DISKVIEW_AUTOSTART = on`, cpmemu starts `disk-display.exe` itself
(only when the display's host is this machine). Without it, start the
window yourself, before or after cpmemu; cpmemu keeps trying to connect
every couple of seconds:

```
disk-display.exe --port 13795
```

| Key | Values | Default | What it does |
|---|---|---|---|
| `DISKVIEW` | on / off | `off` | Connect to disk-display and show what the disks are doing. |
| `DISKVIEW_DISPLAY` | host:port | `127.0.0.1:13795` | disk-display address. |
| `DISKVIEW_AUTOSTART` | on / off | `off` | Start disk-display with cpmemu (only when its host is this machine). |
| `FIF_TIMING` | on / off | `off` | Real-drive timing for the IMSAI FIF (`FIF = internal` only). |

### What it works with

The display needs a disk controller whose disk work happens inside
cpmemu: `FIF = internal`, the MITS 88-DCDD (`DCDD`, including the 8 MB
FDC+ drive) or the Cromemco 16FDC (`CFDC`, with the WDI-II hard disk when
it is fitted).

With `FIF = fdcserver`, fdcServer does the disk work and has its own
window and Timing switch; use those. cpmemu then leaves `DISKVIEW` and
`FIF_TIMING` unused, starts no window, and `--dry-run` says why:

```
DISKVIEW is on but not used: FIF = fdcserver: use fdcServer's own window and Timing switch
FIF_TIMING is on but not used: FIF = fdcserver: use fdcServer's own Timing switch
```

The profile editor greys the card and the `FIF_TIMING` switch out in that
case.

### disk-display.exe options

```
disk-display.exe [--port N] [--demo] [--test-script FILE]
```

| Option | What it does |
|---|---|
| `--port N` | TCP port to listen on for cpmemu (default 13795; match the profile's `DISKVIEW_DISPLAY`). |
| `--demo` | A made-up FIF with three drives and CP/M-like disk traffic. No cpmemu needed: a quick way to see the window. |
| `--test-script FILE` | Scripted clicks and PNG shots, for automated tests. Runs with the window hidden. |
| `-h`, `--help` | Print the usage and exit. |

### Mouse

- **Click a drive** in the list to keep it on the platter (it shows
  "(pinned)"). **Click it again** to go back to following the drive in
  use.
- **Click the Timing switch** (top right) to switch FIF disk timing on or
  off. The switch shows what cpmemu reports back, so it also follows
  `MON> TIMING` and the control port.

There are no keyboard shortcuts. Close the window to quit it. The window
reopens at the size and place it was last left (see
[COMPANIONS.md](COMPANIONS.md)).

### From MON>

```
MON> DISK            drives, head positions, the last 16 accesses, totals
MON> DISK 100        the same with the last 100 accesses (1-256)
MON> TIMING          show FIF disk timing: "FIF timing on" / "FIF timing off"
MON> TIMING ON       switch it on (live; the profile file is not changed)
MON> TIMING OFF      switch it off
```

`MON> DISK` works without the window. The shortest accepted forms are
`DISK` (`DI` is DISASS) and `TI` (`TR` is TRACE); see
[MONITOR.md](MONITOR.md).

### Try disk timing

```ini
FIF_TIMING = on
```

or `MON> TIMING ON` at any moment. Booting CP/M then takes about 10
seconds instead of a fraction of one. It is for seeing how slow it was;
switch it off again for real work.

---

## 1. Architecture

```
 cpmemu.exe                                     disk-display.exe
 +------------------------------+   TCP         +---------------------------+
 | fif.c  (FIF = internal only) |  127.0.0.1    | SDL3 window               |
 | dcdd.c                       |  :13795       |   platter + fading trail  |
 | 16FDC / WDI-II               | ------------> |   7-segment clusters      |
 |   |  da_*() hooks            |  DRIVES       |   drive list              |
 |   v                          |  ACTIVITY 30Hz|   Timing switch           |
 | disk_activity.c  (record)    |  TIMING       |                           |
 | disk_timing.c   (FIF model)  | <------------ |                           |
 | diskview.c  (TCP client)     |  SET_TIMING   |                           |
 +------------------------------+               +---------------------------+
```

- `disk_activity.c` keeps a controller-neutral record: the drives of
  each controller, the selected drive, head positions, the last access,
  a ring of the last 256 accesses and running totals. The controllers
  report to it through small hooks; it is always on (cheap) so `MON> DISK`
  and the control port work with no window.
- `disk_timing.c` is the FIF's mechanical model (section 4).
- `diskview.c` is the TCP client. It connects without blocking, retries
  every 2 seconds, and notes each lost connection once, so the CPU is
  never held up by the display.
- cpmemu owns all the logic; the display only draws, and sends back one
  thing: the Timing switch.

fdcServer has a browser-based disk UI of its own, but it runs inside the
fdcServer process and only sees fdcServer's disk work, so it can't watch
`FIF = internal`, the 88-DCDD or the 16FDC. Hence this window.

## 2. What each controller reports

| | IMSAI FIF | MITS 88-DCDD / FDC+ | Cromemco 16FDC | Cromemco WDI-II |
|---|---|---|---|---|
| Data moves by | DMA (the DD gives the address) | programmed I/O | programmed I/O | DMA |
| Reported | each completed read / write DD | step in / out, drive select, each sector read (at its first byte) or written | drive select, seeks, each sector read / written / formatted | seeks, each sector read or written |
| DMA readout | DD address | `----` | `----` | Z80-DMA address |
| RES readout | FIF result byte | 00 | WD status (writes, formats); 00 on reads | 01 OK / 00 fault on writes; 00 on reads |
| Sectors count from | 1 | 0 | 1 | 0 |
| Disk timing | yes (`FIF_TIMING`) | no | no | no |

Only accesses on the `FIF = internal` path are seen; the `fdcserver`
path reports nothing.

## 3. The window

```
 +-----------------------------------------------------------------+
 |  DISK ACTIVITY - IMSAI FIF (internal)       Timing [switch] off |
 |                                                                 |
 |        .-''''-.            DRV   TRK   SID  SEC    DMA   RES    |
 |      /  .--.   \           [A]   [02]  [0]  [13]  [0080] [01]   |
 |     |  (    )   |                                               |
 |      \  '--'   /           Drive Image                Format    |
 |        '-....-'            A: cpm2260k.unpacked       8" SSSD   |
 |       A:  TRK   2          B: SDI-Tetris.unpacked     8" SSSD   |
 |                            C: (empty)                 -         |
 |                            I: hd-mbasic.unpacked      4 MB HDD  |
 |                            read  write  format     1234 sectors |
 +-----------------------------------------------------------------+
```

- **Title.** The disk controllers cpmemu reported, joined with `+` when
  there are two (Cromix: 16FDC + WDI-II). The window title says
  "waiting for cpmemu on 127.0.0.1:13795" until cpmemu connects.
- **Platter.** The drive in use (or the pinned one). Track 0 is the
  outer ring; sectors are wedges in the order they pass the head. The
  platter doesn't turn: the first sector is the wedge just right of
  12 o'clock, the last just left of it, with a slightly brighter
  start-of-track line between them. Floppies and hard disks are drawn in
  different colours. Disks with more than 200 cylinders (the 8 MB FDC+
  drive, Cromix hard disks) are drawn in bands, each ring covering
  several cylinders.
- **Trail.** The last 4 accesses on the shown drive are lit, the newest
  brightest and each older one dimmer, so you can follow the sectors at
  any disk speed. The trail fades out within a second once the disk goes
  quiet. Reads are green, writes orange, formats blue.
- **Head.** The head's cylinder is outlined, with a marker and an arm
  from the right, whenever cpmemu knows where the head is. The caption
  below the platter gives the drive and its track (`TRK`, or `CYL` on a
  hard disk). There is no index mark or turning platter.
- **7-segment clusters.** DRV, TRK, SID, SEC, DMA, RES of the last
  access (section 2 for what DMA and RES mean per controller). The
  88-DCDD has no SID cluster. WDI drives show as `h0`, `h1` ...
- **Drive list.** Label, image or folder name, format (8" SSSD,
  5.25" DSDD, 4 MB HDD ...), R/O. Empty drives show `(empty)`. Each row
  has an activity light that flashes in the access colour. A list too
  long for the window ends with "...and N more".
- **Footer.** The colour legend and the count of sectors seen since the
  window connected.
- **Not connected.** The last picture stays, greyed out, with "waiting
  for cpmemu on port 13795" over it.

## 4. FIF disk timing

### 4.1 Busy, not asleep

With timing on, an `OUT FDh` that starts a read or write DD does not run
at once. cpmemu works out when a real drive would have finished, and
until then leaves the DD's result byte at 0. The BIOS spins on the
result byte exactly as on the real machine:

```
DOIO:   XRA  A
        STA  FIF+DDRES     ; reset result
        OUT  FDC           ; start the DD
IO1:    LDA  FIF+DDRES     ; wait for the FIF   <- spins here while "busy"
        ORA  A
        JZ   IO1
```

(IMSAI CP/M 2.2 BIOS, `BIOS.ASM` on the `cpm2260k.unpacked` disk.)

When the time is up, the DD runs: data moves (a write takes the RAM
contents at that moment, as a real DMA would) and the result byte is
written. Meanwhile the console, the displays, the front panel lights and
interrupts carry on. Other FIF commands run at once.

A second `OUT FDh` while a DD is still pending is a new command: the
pending DD is dropped (no data moved, no result written) and the new one
starts with its own delay. Software that does this will most likely
break, as it would have on the real board.

### 4.2 The model

Per drive: the head's cylinder, whether the head is loaded, and the
disk's rotation (each drive starts spinning when timing first sees it).
For each read or write DD:

```
t_step   = |cyl - head_cyl| * step          (settle included)
t_load   = head load, if the head was not loaded yet
t_rot    = wait for the start of the sector to come round
total    = t_step + t_load + t_rot + one sector (revolution / sectors per track)
```

| Drive | rpm | Step (settle included) | Head load |
|---|---|---|---|
| 8" floppy (FIF A: - D:) | 360 | 10 ms | 25 ms |
| FIF 4 MB hard disk (I:) | 3000 | 1 ms | - |

The floppy figures are a generic 8" drive (recalled Shugart 800/801
numbers); the hard disk's are fdcServer's. The head loads on the first
access after timing is switched on and then stays loaded. There is no
byte pacing, motor spin-up or head-unload timer: near enough to show how
slow it was, not a drive simulation.

Measured at `CPU_SPEED = 4`: a seek from track 0 to 76 plus one sector
is about 0.84 s; reading a whole 26-sector track with skew 6 takes about
6 revolutions (about 1 s); booting to `A>` takes about 10 s against 0.1 s
untimed (the boot loader reads consecutive sectors, so nearly every one
waits most of a turn - as on the real board).

### 4.3 Which clock

Timing works with any `CPU_SPEED`:

| `CPU_SPEED` | Disk clock |
|---|---|
| set (e.g. 4) | CPU cycles at the set MHz. Time spent at `MON>` doesn't count. |
| 0 (flat out) | the host's wall clock, so a seek still takes about real time while the CPU spins its wait loop at full speed. |

A finished DD is noticed on the FIF's next tick (once per batch of
instructions, a few milliseconds of emulated time) - noise next to a
167 ms revolution. Changing `CPU_SPEED` at run time restarts the disks'
rotation; heads stay where they are.

### 4.4 Switching it on and off

Safe at any moment, from `MON> TIMING`, the window's switch or the
control port:

- **On to off** with a DD pending: it completes at once, as if the drive
  had been instant all along.
- **Off to on**: applies from the next DD. Heads start on the cylinder
  the FIF already has; the disks start turning now.

With timing off the FIF runs exactly as without it: the same code path,
no extra cycles.

## 5. Control port, snapshots, CPMEMUTK

- **Control port / MCP.** `disk.timing.get` returns
  `{"available":bool,"timing":bool}` (available = `FIF = internal`).
  `disk.timing.set {"on":true|false}` switches it and returns the same
  (an error without the FIF). `disk.activity {"n":16}` returns the totals
  and the newest n (1-256) accesses, the same data as `MON> DISK`. MCP
  tools: `disk_timing`, `disk_activity`.
- **Snapshots.** A pending timed DD completes before a save (its result
  is what the next instruction would have seen anyway, just early).
  Restore and reset drop a DD in flight. Rotation and head positions
  aren't saved; `FIF_TIMING` is a config setting, so it isn't either.
- **CPMEMUTK** ignores `FIF_TIMING` (disks always at full speed) and says
  so on stderr: it exists to build fast.

## 6. Wire protocol

Frames are `[type u8][length u16 LE][payload]`, little-endian
throughout, as for the front panel ([FRONT_PANEL.md](FRONT_PANEL.md)). A
`str` is a length u8 followed by that many bytes. Controller ids: 0 IMSAI
FIF, 1 MITS 88-DCDD, 2 Cromemco 16FDC, 3 Cromemco WDI-II.

cpmemu to display:

| Type | Name | Payload |
|---|---|---|
| 0x01 | HELLO | protocol version u8 (1); controllers u8; per controller: id u8, title str |
| 0x02 | DRIVES | count u8; per drive: ctrl u8, unit u8, label str ("A:", "hd0"), kind u8 (1 8", 2 5.25", 3 hard disk), cylinders u16, heads u8, sectors u16, sector bytes u16, flags u8 (bit0 mounted, bit1 R/O, bit2 DMA), name str, rpm u16 (the timing model's speed, 0 if none). Sent on connect and whenever the list changes (cpmemu re-reads it twice a second). The order is the drive index ACTIVITY uses. |
| 0x03 | ACTIVITY | At most 30 a second, only when something changed (every frame while timing is on). Selected ctrl u8 + unit u8 (FF FF none); last access: ctrl u8 (FF none yet), unit u8, op u8, cyl u16, head u8, sec u16, dma u16 (FFFF none), result u8; drives u8 + per drive head cylinder u16 (FFFF unknown) + rotation angle u16 (0-65535 with timing on, else FFFF); records u8 (at most 64) + each (ctrl u8, unit u8, op u8, cyl u16, head u8, sec u16, result u8); dropped u16 (accesses since the last frame that didn't fit, saturating). |
| 0x04 | TIMING | u8 0/1: timing on. Sent on connect and whenever it changes. |

Display to cpmemu:

| Type | Name | Payload |
|---|---|---|
| 0x81 | HELLO | protocol version u8 |
| 0x82 | SET_TIMING | u8 0/1: switch the IMSAI FIF's disk timing |

Op codes: 1 read, 2 write, 3 format. Sectors are physical (the BIOS has
already applied any skew), so no skew table is needed. Only accesses
after the connection are sent; a window opened mid-session starts with
the current drive list and head positions. With timing off, CP/M reads
thousands of sectors a second; one frame carries at most 64 records and
counts the rest as dropped, which keeps the wire under about 25 KB/s.
The window ignores the rotation angle.

## 7. See also

- [GUIDE.md](GUIDE.md) - the disk activity display section, the port
  table and the full key list (Appendix A).
- [MONITOR.md](MONITOR.md) - `MON> DISK` and `MON> TIMING`.
- [COMPANIONS.md](COMPANIONS.md) - autostart, `#>` lines, window places.
- [FRONT_PANEL.md](FRONT_PANEL.md) - the display-companion pattern this
  window follows.
- [ALTAIR_FDC.md](ALTAIR_FDC.md) - the 88-DCDD and FDC+ drives.
- Source tree: `cpmemu\src\disk_activity.c`, `disk_timing.c`,
  `diskview.c`, `fif.c`; `disk-display\src\main.c`.
