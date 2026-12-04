# CPMEMU Disk Activity Display + Disk Timing - Design Specification

Status: DESIGN (2026-12-04), all questions answered - ready to
implement. No code yet. Decisions marked **(Neil)** are settled; the
rest is the design as proposed. Decision log in section 15.

## Contents

1. Goals
2. Non-goals (v1)
3. What fdcServer's UI does (and why we can't reuse it)
4. Architecture
5. One activity model for three controllers
6. The window
7. Wire protocol
8. Disk timing: the model
9. Disk timing: per controller
10. Configuration
11. MON>, control port, snapshots, CPMEMUTK
12. Testing
13. Implementation order
14. Open questions
15. Decisions
16. References

---

## 1. Goals

- **A window that shows the disk at work**, like the graphical UI that
  sits on top of David McNaughton's fdcServer: a picture of the disk with
  sectors lighting up as they are read and written, 7-segment displays
  for the drive registers (track, sector, DMA, result), and the list of
  mounted disks.
- **Works with all three disk controllers** cpmemu emulates - IMSAI FIF
  with the built-in disk core (`FIF = internal`), MITS 88-DCDD (incl. the
  FDC+ 8 MB drive) and Cromemco 16FDC (plus the WDI-II hard disk that
  rides with it under Cromix).
- **Not with `FIF = fdcserver`** **(Neil)**. fdcServer has its own window
  and its own Timing switch; there, our display and our timing are off
  (section 10.1).
- **SDL3, a separate process, like the other displays** **(Neil)**:
  `disk-display.exe` listens, cpmemu connects. Same family as
  dazzler-display, sdi-display, frontpanel-display.
- **Disk timing** **(Neil)**: a Timing switch, like fdcServer's, that makes
  disk access take about as long as a real drive - seek (settle
  included), head load, rotational latency, sector transfer. Unlike
  fdcServer it works in emulated time (CPU cycles), so the CPU keeps
  running while the "drive" is busy, exactly as on the real machine.

## 2. Non-goals (v1)

- **No mounting from the window.** v1 is a viewer plus the Timing switch.
  Mount / unmount / reload stay where they are today (diskmap.json,
  `MON> FIF / DCDD / CFDC`, fdcServer's HTTP API). A later version can add
  buttons; the protocol leaves room (section 7).
- **No file-level view** (which file a sector belongs to) in v1. Colouring
  sectors as boot / directory / data needs each format's DPB; listed as a
  later phase (13, phase 9).
- **No byte-level timing.** Timing stops at the sector: we model when a
  sector arrives under the head, not the 32 microseconds between bytes.
  See 9.2 for why that is enough.
- **No sound** (head-step clicks, motor hum). A nice later idea; the
  front panel already has a sound path to borrow from.

## 3. What fdcServer's UI does (and why we can't reuse it)

Looked at in fdcServer 1.6.0 (`site-packages\fdc\ui\web\web_ui.py`):

- The UI is a FastHTML/htmx page that **runs inside the fdcServer
  process**. The "app" on the taskbar is just Chrome showing
  `http://localhost:8000/`.
- It draws from fdcServer's own in-memory `DiskEvent`s
  (`fdc\events.py`: DRIVE_LOADED, SECTOR_READ, SECTOR_WRITE, DIR_ACTION,
  CMD_STATUS_PRE/POST ...) and pushes HTML fragments over one
  server-sent-events stream (`/events`, event names `session`, `trace`,
  `update`). The DMA address on its 7-segment display is parsed out of
  log lines.
- The disk picture is a circle: tracks are rings (track 0 outermost),
  sectors are wedges, the last 5 accesses are arcs that fade over ~4 s
  (red-ish write, green-ish read). 7-segment clusters: TRK, SEC, DMA, RES.
- Timing (`fdc\disk\fif\drive.py`, `DiskTimer`): before answering a
  read or write it **sleeps in wall-clock time** for
  `seek + rotational latency + one sector`, with
  8" floppy = 360 rpm, 8 ms/track step; FIF hard disk = 3000 rpm,
  1 ms/track step. Head position and rotation are tracked per drive.

It can't watch `FIF = internal`: there is no fdcServer process doing the
disk work, and the UI has no "attach to someone else's events" mode. It
also only knows the FIF. Hence our own display.

What we keep from it: the circular platter with fading arcs, the
7-segment register clusters, the drive list, and the Timing switch. What
we change: SDL3 instead of a browser; events come from cpmemu, so the
internal FIF, the 88-DCDD and the 16FDC are all covered; timing in
emulated cycles instead of `sleep()`. When fdcServer serves the disks,
its own UI stays the tool for the job.

## 4. Architecture

```
 cpmemu.exe                                     disk-display.exe
 +------------------------------+   TCP         +---------------------------+
 | fif.c  (FIF = internal only) |  127.0.0.1    | SDL3 window               |
 | dcdd.c                       |  :13795       |   platter + fading arcs   |
 | cromemco_fdc / wdi           | ------------> |   7-segment clusters      |
 |   |  da_*() hooks            |  DRIVES       |   drive list              |
 |   v                          |  ACTIVITY 30Hz|   Timing switch           |
 | disk_activity.c  (ring)      |  TIMING       |                           |
 | disk_timing.c   (mech model) | <------------ |                           |
 | diskview.c  (TCP client)     |  SET_TIMING   |                           |
 +------------------------------+               +---------------------------+
```

- **Three new cpmemu modules.**
  - `disk_activity.c` - controller-neutral record of what the disks are
    doing: mounted drives, selected drive, head positions, last
    registers, and a ring of recent accesses. Controllers call small
    `da_*()` hooks; nothing else.
  - `disk_timing.c` - the mechanical model (section 8): head position,
    rotation, "when will this sector be under the head", in CPU cycles.
    Controllers ask it how long an operation takes; it never touches a
    controller's state.
  - `diskview.c` - the TCP client, a copy of the panel.c / dazzler
    pattern: non-blocking connect, reconnect every couple of seconds,
    one "disk-display not reachable" note per disconnection. When no
    display is connected the hooks still record (cheap), so
    `MON>` and the control port can show activity too.
- **disk-display.exe listens; cpmemu connects.** Port **13795** (free:
  in use or reserved are 13740, 13750-53, 13760, 13770, 13785, 13790).
- **cpmemu owns all the logic**, the display only draws, and sends back
  one thing: the Timing switch. Same split as the front panel, so a
  future client (web page, MCP tool) can speak the same protocol.
- **The hooks cost nothing when unused.** Timing off and no display =
  each hook is a couple of stores into a ring; no allocation, no I/O.

## 5. One activity model for three controllers

The three controllers work very differently, but they all have drives,
a head on a cylinder, and sectors that get read or written.

| | IMSAI FIF | MITS 88-DCDD / FDC+ | Cromemco 16FDC | Cromemco WDI-II |
|---|---|---|---|---|
| CPU sees | a 7-byte DD in RAM; `OUT FDh` runs it | ports 08-0A, byte stream | WD-style FDC at 30-34h | ports + on-board Z80-DMA |
| Data moves by | **DMA** (DD gives the address) | programmed I/O | programmed I/O (autowait) | **DMA** |
| Seek | implicit in the DD (track) | STEPI / STEPO, one track each | SEEK / STEP commands | implicit in command |
| Sector choice | in the DD | wait for the sector counter | sector register | in command |
| Drives | A-D floppies, I: 4 MB HDD | 8" floppies; 8 MB FDC+ drive | 5.25" / 8", SD/DD, 1-2 sides | up to 3 HDDs |
| Who knows mounts | fifc drivemap | dcdd.c | cromemco_fdc_card.c | cromemco_wdi_card.c |

### 5.1 The hooks

Drives are **pulled**, activity is **pushed**. Each controller registers
once, at init, with a lister that describes its drives as they are right
now; the record asks for the list when it needs it (`MON> DISK`, a wire
frame). So a mount, an unmount or a fdcServer-style `/reload` is never
missed and needs no hook, and the controller stays the single owner of
its drive table. The hot path (once per sector) only pushes:

```c
/* Fill out[] with the controller's drives (label "A:" / "hd0", unit,
 * kind DA_KIND_8IN / 525 / HARD, cyls, heads, spt, secsize, mounted,
 * ro, image or folder name); return the count. */
typedef int (*da_list_fn)(da_drive_t *out, int max);
void da_register(int ctrl, const char *title, da_list_fn list);

void da_select (int ctrl, int unit);              /* drive select / motor */
void da_seek   (int ctrl, int unit, int cyl);     /* head arrived at cyl  */

/* One sector transfer. op = DA_READ | DA_WRITE | DA_FORMAT.
 * dma = host address, or -1 for programmed-I/O controllers.
 * result = controller's own status code (FIF result byte, WD status...). */
void da_access (int ctrl, int unit, int op, int cyl, int head, int sec,
                int dma, int result);
```

Where each controller calls them:

- **FIF** (`fif.c`, `FIF = internal` path only): `da_access` when a DD
  completes, with track, sector, DMA and the result byte straight from
  the DD. Drives listed from the fifc drivemap. The `fdcserver` socket
  path gets no hooks (10.1).
- **88-DCDD** (`dcdd.c`): `da_seek` on each STEPI/STEPO, `da_select` on
  drive select, `da_access` when a sector's 137 bytes have been read
  (or a write sector is flushed). dma = -1.
- **16FDC** (vendored `cromemco-fdc.c`): `da_seek` when a Type I command
  finishes, `da_access` at the end of a READ / WRITE SECTOR (and per
  sector of a multi-sector command), `da_select` on the disk-flags
  register. The vendored file gets the fewest possible edits - one hook
  call per site, like the existing `T` snapshot for the WDI.
- **WDI-II**: `da_access` when the DMA transfer of a sector completes,
  with the DMA address from the Z80-DMA registers.

### 5.2 What the record keeps

- Per drive: letter, geometry, name, read-only, head cylinder, last
  access time.
- Latest registers for the 7-segment clusters: drive, cylinder, head,
  sector, DMA (or none), result/status.
- A ring of the last 256 accesses (unit, op, cyl, head, sec, result,
  cycle stamp). The display only needs the last few per frame; the ring
  is for bursts (see 7) and for `MON>` / the control port.

## 6. The window

```
 +-----------------------------------------------------------------+
 |  DISK ACTIVITY - IMSAI FIF                     [ Timing   off ] |
 |                                                                 |
 |        .-''''-.            DRV   TRK   SID  SEC    DMA   RES    |
 |      /  .--.   \           [A]   [02]  [0]  [13]  [0080] [01]   |
 |     |  (    )   |                                               |
 |      \  '--'   /           A: cpm2260k.unpacked     8" SSSD     |
 |        '-....-'            B: SDI-Tetris.unpacked   8" SSSD     |
 |     A: track 2  sec 13     C: (empty)                           |
 |                            I: hd-mbasic.unpacked    4 MB HDD  R/O|
 +-----------------------------------------------------------------+
```

- **Platter.** Track 0 is the outer ring; sectors are wedges in physical
  order (after skew, so a skewed read pattern looks the way the disk
  really turns). Each access is an arc that fades over about 4 s; reads
  and writes have different colours. Floppies and hard disks get
  different looks (as fdcServer does).
- **Which platter.** The most recently accessed drive. A small strip of
  per-drive "activity LEDs" next to the list shows the others at a
  glance (lit on access, fade like the arcs).
- **Big disks.** The 8 MB FDC+ drive has 2048 tracks and Cromix hard
  disks have thousands of sectors; rings that thin can't be drawn one by
  one. Above ~200 cylinders the platter draws bands (each ring covers N
  cylinders) and the label shows the exact cylinder.
- **7-segment clusters.** DRV, TRK, SID, SEC, DMA, RES. DMA shows `----`
  on the programmed-I/O controllers (88-DCDD, 16FDC); RES shows the
  controller's own status byte (FIF result, WD status register, DCDD
  status). Labels follow the controller: the 88-DCDD has no SID.
- **Drive list.** Letter, name, format (8" SSSD, 5.25" DD, 4 MB HDD,
  8 MB ...), R/O. Empty drives shown as `(empty)`.
- **Timing switch** - top right. Per the literal-labels rule it reads
  `Timing [switch] off/on`: fixed label, the switch, the state. Changes
  take effect at once and are reported back (another client or `MON>`
  may change it too).
- **When timing is on** the head is drawn as a marker on its ring, and
  it visibly steps across tracks; an index mark turns with the platter
  at the modelled rpm (both from the ACTIVITY frame, section 7).
- **Not connected** - the window says "waiting for cpmemu on port 13795"
  and keeps the last picture greyed out, like the other displays.

## 7. Wire protocol

Framed like the front panel: `[type u8][length u16 LE][payload]`,
little-endian throughout.

cpmemu to display:

A `str` is a length u8 then that many bytes. Controller ids: 0 IMSAI
FIF, 1 MITS 88-DCDD, 2 Cromemco 16FDC, 3 Cromemco WDI-II. One profile
can have two at once (Cromix: 16FDC + WDI), so every drive and record
carries its controller.

| Type | Name | Payload |
|---|---|---|
| 0x01 | HELLO | protocol version u8 (1); controllers u8; per controller: id u8, title str ("IMSAI FIF (internal)") |
| 0x02 | DRIVES | count u8; per drive: ctrl u8, unit u8, label str ("A:", "hd0"), kind u8 (1 8", 2 5.25", 3 hard disk), cylinders u16, heads u8, sectors u16, sector bytes u16, flags u8 (bit0 mounted, bit1 R/O, bit2 DMA), name str, rpm u16 (the timing model's speed for the drive, so the window can carry a floppy round between frames). Sent on connect and whenever the list changes (cpmemu re-reads the controllers' listers twice a second). The order is the drive index ACTIVITY uses. |
| 0x03 | ACTIVITY | up to 30 times a second, only when something changed (every frame while any timing is on, as the disks turn): selected ctrl u8 + unit u8 (FF FF none); last access (ctrl u8, FF = none yet; unit u8, op u8, cyl u16, head u8, sec u16, dma u16 or FFFF, result u8); drives u8 + per drive head cylinder u16 (FFFF unknown) + rotation angle u16 (0-65535, timing on only, else FFFF); records u8 (at most 64) + each (ctrl u8, unit u8, op u8, cyl u16, head u8, sec u16, result u8); dropped u16 (accesses since the last frame that didn't fit, saturating) |
| 0x04 | TIMING | u8 0/1 (timing on for any controller), sent on connect and whenever it changes |

No skew table: every controller reports the physical sector (the BIOS
has already translated it), so the platter draws sectors in the order
they pass the head.

Only accesses after the connection is made are sent; a window opened
mid-session starts with the current drive list and head positions.
`tests\diskview\wire.py` decodes the protocol and, run on its own,
stands in for disk-display and prints every frame.

Display to cpmemu:

| Type | Name | Payload |
|---|---|---|
| 0x81 | HELLO | protocol version u8 |
| 0x82 | SET_TIMING | u8 0/1: every fitted controller |
| 0x83-0x8F | reserved | mount/unmount/reload buttons (later) |

With timing off, CP/M reads thousands of sectors a second; one ACTIVITY
frame carries at most 64 records and counts the rest as dropped, so the
wire stays under ~25 KB/s even then, and the arcs still show the burst.
With timing on, real-drive rates are ~50 sectors/s and nothing drops.

## 8. Disk timing: the model

### 8.1 Busy, not asleep

fdcServer sleeps the server thread. In cpmemu that would freeze the
whole emulator (the CPU, the console, every display) for the length of
each access. Instead each controller works out *when* the operation
finishes and simply reports "not done yet" until then. The CPU keeps
running its own wait loop, exactly as on the real machine:

```
DOIO:   XRA  A
        STA  FIF+DDRES     ; reset result
        OUT  FDC           ; start the DD
IO1:    LDA  FIF+DDRES     ; wait for the FIF   <- spins here while "busy"
        ORA  A
        JZ   IO1
```

(IMSAI CP/M 2.2 BIOS, `cpm2260k.unpacked\0\BIOS.ASM`.)

Consequences, all wanted:

- The console, displays, front panel lights and interrupts carry on
  during a seek. The front panel shows the real "BIOS spinning on the
  result byte" pattern.
- Software that was timing-sensitive on real hardware (a BIOS too slow to
  catch its sector, a missing skew) behaves roughly as it really did; the
  period-correct-responsibility rule says we don't paper over it.

### 8.2 Which clock: independent of CPU_SPEED **(Neil)**

Disk timing and `CPU_SPEED` are independent: every combination works,
and a timed disk feels slow in wall-clock terms either way.

| `CPU_SPEED` | Disk clock | Why |
|---|---|---|
| set (e.g. 4) | CPU cycles (`cpu.cycles`, converted at the set MHz) | emulated time = wall time already; time at `MON>` doesn't count, so a seek doesn't "finish" while the machine is stopped |
| 0 (flat out) | host wall clock (monotonic ms) | cycles fly past, so a cycle-timed seek would vanish; the wall clock keeps it at ~real length while the CPU spins its wait loop at full speed |

`disk_timing.c` hides the choice behind `dt_now()` / `dt_ms()`, so the
controllers never know which clock is in use. Changing `CPU_SPEED` or
timing at run time just restarts the model's clock (heads stay where
they are).

Controllers check pending work in their existing `tick()` (called once
per batch of 4096 instructions, ~7 ms of emulated time at 4 MHz) and on
their port reads. So a FIF result can land up to one batch late - noise
next to a 167 ms revolution, and fine for the goal (8.5).

### 8.3 Mechanics

Per drive, `disk_timing.c` keeps:

- `cyl` - where the head is.
- `epoch` - cycle stamp of the index pulse (rotation starts when the
  drive is first used; drives spin independently).
- `head_loaded`, `loaded_at` - for drives with a head-load solenoid.
- Parameters (8.4).

One call does the work:

```c
/* Cycles from `now` until sector `sec` (physical, 0-based) on `cyl`
 * has passed under the head, including step, settle and (if needed)
 * head load. Moves the modelled head to `cyl`. */
uint64_t dt_access(int ctrl, int unit, int cyl, int sec, uint64_t now);
```

```
t_step   = |cyl - head_cyl| * step_ms               (step includes settle)
t_load   = head_load_ms if the head was unloaded
arrive   = now + t_step + t_load
angle    = ((arrive - epoch) mod rev) / rev         0.0 .. 1.0
target   = sec / sectors_per_track
t_rot    = ((target - angle) mod 1.0) * rev
total    = t_step + t_load + t_rot + rev / sectors_per_track
```

That is fdcServer's formula plus head load. Settle is not a separate
term: it is part of the step time **(Neil)**. Helpers for the
controllers that need finer pieces: `dt_step_done()` (88-DCDD MOVEOK),
`dt_sector_under_head()` (88-DCDD sector counter, 16FDC index pulse),
`dt_angle()` (the display's index mark).

### 8.4 Drive parameters

**One generic 8" floppy** **(Neil)**, from recall of the Shugart 800/801:
**360 rpm, 10 ms per track step (settle included), 25 ms head load.**
Every 8" floppy on every controller uses it - FIF A-D, 88-DCDD, 16FDC
8". There are no original controllers or drives to measure against
(the hardware at hand is emulated FDCs too), so these numbers are the
reference; they live in one table in `disk_timing.c`, easy to change.

| Drive | Used by | rpm | Step | Head load | Notes |
|---|---|---|---|---|---|
| **8" floppy (generic)** | FIF A-D, 88-DCDD, 16FDC 8" | 360 | 10 ms | 25 ms | **(Neil)** |
| 5.25" floppy | 16FDC 5.25" | 300 | 10 ms | 25 ms | generic step / load, 5.25" speed **(Neil)** |
| FIF 4 MB hard disk | FIF I: | 3000 | 1 ms | - | not a real drive; fdcServer's numbers **(Neil)** |
| FDC+ 8 MB drive | 88-DCDD 8 MB | 3000 | 1 ms | - | not a real drive; same as the FIF hard disk **(Neil)** |
| WDI-II hard disk | Cromix | 3600 | 3 ms | - | **(Neil)** |

The 16FDC's WD controller chip times its own steps from the command
(`r1 r0` rate bits) and adds its own 15 ms delay when the command asks
for it (E/V flags). The generic 10 ms is the floor - a step
is never faster than the drive allows, but software that asks the chip
for a slower rate gets it **(Neil)**.

### 8.5 Near enough is the goal **(Neil)**

Disk timing is there to show *how slow it was* - switch it on, watch a
`DIR` crawl and the head step across the platter, switch it off again.
It is not a faithful drive simulation. So:

- One generic drive per kind (8.4), not per-model tuning.
- Simplest model that looks and feels right: seek + head load +
  rotation + one sector. No byte pacing, no motor spin-up, no head
  unload timer.
- Timing errors of a few milliseconds (batch granularity, clock
  switches) don't matter.
- Switching it on and off at any moment must be safe (11): the main
  design constraint is that toggling never hangs or corrupts anything.

## 9. Disk timing: per controller

With its timing key off (`FIF_TIMING`, `DCDD_TIMING`, `CFDC_TIMING`,
`WDI_TIMING` - section 10) a controller behaves exactly as today - same
code path, no extra cycles. All changes below apply only when it is on.

**Switching at any moment is safe** (from `MON> TIMING`, the window's
switch, or the control port):

- **On -> off** with an operation pending: it completes at once (data
  moved, result / status posted), as if the drive had been instant all
  along. Nothing is left half done.
- **Off -> on**: applies from the next operation. The modelled heads start
  on the cylinder each controller already has; rotation starts now.
- The 88-DCDD's status bits and the 16FDC's BUSY/DRQ are re-derived from
  the current mode on every port read, so a switch between two status
  polls is seen at once.

### 9.1 IMSAI FIF

- `OUT FDh` with a DD: read the DD, ask `dt_access()` for the delay,
  remember the DD and `done_at`, and return **without** touching memory.
  DD_RES stays 0 (the BIOS zeroed it), so the BIOS spins.
- `tick()` / next FIF event after `done_at`: run the DD through fifc,
  move the data (READ: disk to RAM; WRITE: RAM is read *now*, as a real
  DMA would) and write the result byte.
- **A second `OUT FDh` while one is pending is a new command** **(Neil)**:
  the pending DD is dropped - no data moved, no result written - and the
  new one starts with its own delay. Software that does this will most
  likely break, as it would have on the real board.
- `FIF = internal` only; with `fdcserver` the timing model is off and
  fdcServer's own Timing switch applies (10.1).

### 9.2 MITS 88-DCDD (and the FDC+ 8 MB drive)

Today the sector counter advances one sector per status poll - SimH's
shortcut, documented in `dcdd.c`. With timing on:

- **Sector counter from rotation.** Port 09h IN reports the sector under
  the head from `dt_sector_under_head()`, and "sector true" for the
  first part of each sector's window. The BIOS's "wait for sector N"
  loop now waits real time.
- **MOVEOK** (ok to move head) goes false for `step_ms` (10 ms, settle
  included) after each STEPI/STEPO; the BIOS's step loop waits on it, as
  with a real drive.
- **Head load** (HDSTAT) becomes true `head_load_ms` after HDLOAD.
- **Bytes stay unpaced.** NRDA (new read data available) stays ready as
  today. On a real disk the 137 bytes of a sector take ~4.4 ms
  (250 kbit/s), close to one sector's slice of a turn, and the BIOS read
  loop is written to keep up; modelling it would only matter for software
  that is too slow for the real drive. Possible later refinement.

### 9.3 Cromemco 16FDC

The vendored z80pack code (`cromemco-fdc.c`) runs each command at once
and fakes the index pulse. With timing on:

- **Type I (restore, seek, step):** BUSY stays set for
  `tracks * max(10 ms, step_rate(r1 r0))`, plus the chip's 15 ms if the
  command sets V (8.4); the track register and `da_seek` update when it
  finishes.
- **Type II (read/write sector):** BUSY with DRQ low until
  `dt_access()` says the sector has arrived; then DRQ as today.
  Multi-sector commands wait for each following sector in turn.
- **Autowait.** With autowait enabled the board holds the CPU in WAIT
  until DRQ. If the CPU reads the data port before DRQ, the CPU really is
  stopped for the rest of the wait: with `CPU_SPEED` set we charge the
  remaining time to `cpu.cycles` (the throttle then sleeps it off); with
  `CPU_SPEED = 0` cpmemu sleeps for the remaining wall time (at most a
  seek plus one turn). Either way the console stays quiet for that long,
  as on the real machine.
- **Index pulse** from rotation instead of the fake counter.
- Edits to the vendored file are kept to hook calls and one "busy until"
  check per site, each marked `/* cpmemu: disk timing */`.

### 9.4 Cromemco WDI-II

Hard-disk timing (seek + rotation) delays the DMA completion and the
status the Cromix driver polls (or the interrupt, if it uses one -
check). Last phase; Cromix is the only user.

## 10. Configuration

```ini
# The window (a companion, like FRONTPANEL)
DISKVIEW           = on                ; connect to disk-display
DISKVIEW_DISPLAY   = 127.0.0.1:13795   ; default
DISKVIEW_AUTOSTART = on                ; cpmemu starts disk-display.exe
#> disk-display.exe --port 13795

# Disk timing - one key per disk-controller card, with or without the window
FIF_TIMING         = off               ; IMSAI FIF (FIF = internal only)
DCDD_TIMING        = off               ; MITS 88-DCDD / FDC+
CFDC_TIMING        = off               ; Cromemco 16FDC
WDI_TIMING         = off               ; Cromemco WDI-II hard disk
```

- **Timing is a setting of each disk-controller card** **(Neil)**, not
  of the display: you can run timed with no window. In the profile
  editor each controller card gets its own "Real drive timing" switch.
  (Only one floppy controller can be fitted at a time; the WDI sits
  beside the 16FDC, so a Cromix profile can time floppies and hard disk
  separately.)
- **Everything defaults off** **(Neil)** - today's behaviour. A profile
  turns the keys on itself; no profile changes until someone sets them.
- New card descriptor "Disk activity display" (maker `emulator`) for the
  `DISKVIEW*` keys, so the profile editor shows it with the usual
  "Fit this card" and "Start disk-display.exe with cpmemu" switches.
- Companions: add disk-display to `companions.c` (program, args, port),
  `--show-companions`, the `#>` line, autostart, logs\ - per
  COMPANIONS.md 4.4.
- Every new key: `config.c`, card descriptor, `tests\config\keys.py`,
  GUIDE Appendix A regeneration, `default.cnf` regeneration.

### 10.1 Only with FIF = internal, 88-DCDD or 16FDC **(Neil)**

The display and the timing model work with the disk controllers whose
disk work happens inside cpmemu: `FIF = internal`, `DCDD = on`,
`CFDC = on` (the WDI comes with CFDC). With `FIF = fdcserver` fdcServer
does the disk work, and has its own window and Timing switch, so ours
are disabled:

- **cpmemu:** a new config rule. With `FIF = fdcserver`, `DISKVIEW` and
  `FIF_TIMING` are treated as off, and startup / `--dry-run` give one
  warning naming the keys ("FIF = fdcserver: use fdcServer's own window
  and Timing switch"). `DISKVIEW` with no disk controller at all gets
  the same treatment. No companion is started, and `--show-companions`
  says why.
- **Profile editor:** the "Disk activity display" card and the FIF's
  timing switch are greyed out, with that reason shown, while the profile
  has `FIF = fdcserver` (the display card also with no disk controller). The rule comes from
  `--dump-schema`, like the existing controller-exclusivity rules, so
  the editor carries no special case.
- **fif.c:** hooks and timing live only on the internal path; the
  socket path is untouched.

## 11. MON>, control port, snapshots, CPMEMUTK

- **`MON> TIMING [ON|OFF]`** **(Neil)** - with no argument, shows
  timing for each fitted disk controller (`FIF timing off`,
  `WDI timing on`...). `TIMING ON` / `TIMING OFF` sets every fitted
  controller at once; `TIMING <card> ON|OFF` (FIF, DCDD, CFDC, WDI) sets
  one. Takes effect immediately, safe at any moment (9); it changes the
  running machine, not the profile file. `TI` is a unique prefix (`TR`
  is TRACE). The window's Timing switch does the same as
  `TIMING ON|OFF`.
- **`MON> DISK [n]`** - drive list per controller, head positions, the
  last n (default 16, up to 256) accesses from the ring, then totals
  (reads, writes, formats, head moves) on the last line. Useful with no
  window, and for tests. (`DI` clashes with DISASS, so the minimum prefix
  is `DISK`.) The control port queues at most 256 output events, one
  per byte, so a long report seen there loses its top; that's why the
  totals come last.
- **Control port / MCP:** `disk.timing.get` returns
  `{"controllers":[{"card":"FIF","timing":false},...]}` (fitted ones);
  `disk.timing.set {"on":true|false, "card":"WDI"?}` switches one or all
  and returns the same; `disk.activity {"n":16}` returns the totals and
  the newest n accesses (the same data as `MON> DISK`). MCP tools
  `disk_timing` and `disk_activity`. The `disk.access` event topic is
  not built (nothing has needed it).
- **Snapshots:** a pending timed operation is completed immediately
  before a save (its result is what the next instruction would have
  seen anyway, just early); rotation and head positions aren't saved -
  after restore the heads start where the snapshot's controller state
  says. The timing keys are config settings, so they aren't in the
  snapshot.
- **CPMEMUTK** ignores the timing keys (always off): it exists to build
  fast. A note in the log if a profile sets one.

## 12. Testing

- **Timing off must change nothing.** Phase 5 boot baseline, ZEXALL,
  `boot_smoke.py`, `companions_check.py`, `dryrun_check.py`, the
  profile-editor round-trip: all identical with the hooks in.
- **Timing on must still boot** every profile: `boot_smoke.py` gains a
  `--timing` pass with longer timeouts (FIF, altair, altair8mb, cromemco,
  cdos, cromix, z1).
- **Check against the arithmetic, not hardware.** No original drives or
  controllers are available to time **(Neil)**, so the reference is
  the generic drive (8.4). A test drives each controller through known
  patterns and checks the cycle counts against the formula, at
  `CPU_SPEED = 4`:
  - one revolution at 360 rpm = 166.7 ms; a full 26-sector FIF track
    read with skew 6 should take about 6 revolutions (~1 s);
  - a seek from track 0 to 76 = 760 ms (+ 25 ms if the head was
    unloaded);
  - 88-DCDD: the sector counter wraps 32 sectors in 166.7 ms.
  Then the feel test: boot each profile timed and compare with
  memory of the real thing.
- **Display tests** use the internal test hooks, never OS mouse clicks or
  screen grabs (Neil uses the PC at the same time): a `--test-script`
  in disk-display that feeds recorded frames and dumps a PNG, like
  frontpanel-display.
- **Benchmark:** wire bytes/s with timing off during a big `PIP` (target
  under 25 KB/s, section 7) and CPU cost of the hooks (target: lost in
  the noise of `BENCHMARKS.md`).

## 13. Implementation order

Each phase ends in something checkable, and the first three are useful
without any timing.

1. **Activity record.** `disk_activity.c` + `da_*` hooks in fif.c
   (internal path), dcdd.c, the 16FDC and the WDI; `MON> DISK`. Check:
   mounts and a `DIR` show up correctly for every controller; timing-off
   tests identical.
2. **Wire + cpmemu client.** `diskview.c`, the `DISKVIEW*` keys, card
   descriptor, companions entry, the fdcserver rule (10.1) in cpmemu and
   the schema. Check with a tiny Python listener that dumps frames, and
   `--dry-run` on an fdcserver profile. *Done:* `diskview.c`; the
   `--dry-run` JSON has a `blocked` list (card + reason) that the profile
   editor uses to grey out "Fit this card"; `tests\diskview\diskview_check.py`
   checks the wire against `MON> DISK` for FIF, 88-DCDD, 8 MB FDC+, 16FDC
   and Cromix (16FDC + WDI), and the 10.1 rule.
3. **disk-display.exe.** SDL3 window: platter with fading arcs, bands for
   big disks, 7-segment clusters, drive list, the Timing switch (sending
   SET_TIMING, but nothing listens yet). `--test-script` PNG checks.
   *Done:* `disk-display\` (README), packaged. Two small departures from
   section 6: the head marker shows whenever cpmemu reports a head
   position, not only with timing on (it is useful either way; the
   rotating index mark still waits for timing), and a drive can be
   pinned to the platter by clicking it in the list. Text uses SDL3's
   built-in 8x8 font, so no font library. `--test-script` runs hidden;
   `cpmemu\tests\diskview\display_check.py` checks it against a pretend
   cpmemu (pixels + SET_TIMING) and a live Cromix boot.
4. **Timing core.** `disk_timing.c` (both clocks, 8.2), the four
   `*_TIMING` keys, `MON> TIMING`, control-port methods, safe on/off
   switching (9); head marker and index mark in the window.
   *Done:* `cpmemu\src\disk_timing.c`. The model only answers questions
   (time to a sector, angle, sector under the head); no controller uses
   it yet, so a timing key changes nothing but the window until phases
   5-8. The window draws the index hole and a line sweeping round the
   platter where the head is in the turn (a floppy is carried on at its
   rpm between frames, at most one frame gap; a hard disk is drawn where
   cpmemu last saw it). Under MON> the CPU stands still, so with
   CPU_SPEED set the disks stop too. boot_smoke checks MON> TIMING and
   the control-port methods in every case; diskview_check checks the
   TIMING frames, rpm and angles, and three profiles with a `*_TIMING`
   key set. The profile editor greys FIF_TIMING under FIF = fdcserver
   (and now redraws a card when the dry run's blocked list changes).
5. **FIF timing** (9.1), `FIF = internal`. Boot + the arithmetic
   checks (12).
6. **88-DCDD timing** (9.2). Boot altair / altair63k / altair8mb.
7. **16FDC timing** (9.3). Boot cromemco / cdos / z1.
8. **WDI timing** (9.4). Boot cromix.
9. **Later:** sector colouring by CP/M structure (boot / directory /
   data / free) from each format's DPB; mount buttons; drive sounds;
   byte-paced 88-DCDD reads.
10. **Packaging + docs** (alongside each phase as it lands): manifest,
    LICENSES (SDL3 already there), GUIDE section, CHANGELOG, profiles
    that turn it on.

## 14. Open questions

None at the moment - all answered (section 15).

## 15. Decisions

- 2026-12-04 **(Neil)**: design doc first; SDL3 window, consistent with
  the other displays; include a Timing switch that makes disk access
  take about as long as a real drive.
- 2026-12-04 **(Neil)**, answers to the first round:
  - **Q1** A second `OUT FDh` while a DD is pending is a new command:
    the pending one is dropped (9.1). It will most likely break the
    software, as on the real board.
  - **Q2/Q3** With `FIF = fdcserver` our display and timing are not
    used: disabled by a cpmemu config rule and greyed out in the
    profile editor (10.1). Only `FIF = internal`, the 88-DCDD and the
    16FDC (+ WDI) use them.
  - **Q4 (part)** Generic 8" drive: 360 rpm, 10 ms step with settle
    included, 25 ms head load (8.4), from recall of the Shugart 800/801.
  - **Q6** `DISKVIEW` and disk timing off by default; each profile
    turns them on.
  - **Q9** No original drives or controllers to time; checks are
    against the model's arithmetic (12).

## 16. References

- fdcServer 1.6.0: `fdc\ui\web\web_ui.py` (UI), `disk_svg.py` (platter),
  `seg7_svg.py` (7-segment), `fdc\disk\fif\drive.py` (`DiskTimer`),
  `fdc\disk\geometry.py` (rpm / step per geometry), `fdc\events.py`.
- [FRONT_PANEL.md](FRONT_PANEL.md) - the display-companion pattern and
  wire framing this copies.
- [COMPANIONS.md](COMPANIONS.md) - autostart, `#>` lines, what each
  companion key needs.
- [ALTAIR_FDC.md](ALTAIR_FDC.md) - 88-DCDD port behaviour and the
  sector-counter shortcut.
- `cpmemu\src\fif.c`, `dcdd.c`, `cromemco_fdc_card.c`,
  `cromemco_fdc\cromemco-fdc.c`, `cromemco_wdi_card.c`.
- IMSAI CP/M 2.2 BIOS (`DOIO`), `disks\FIF\cpm2260k.unpacked\0\BIOS.ASM`.
- 2026-12-04 **(Neil)**, second round:
  - **Q4** The proposed numbers for the other drives are fine: 5.25"
    300 rpm with generic step / head load; FIF 4 MB and FDC+ 8 MB
    3000 rpm / 1 ms; WDI-II 3600 rpm / 3 ms; the 16FDC honours slower WD
    step rates and the chip's 15 ms delay (8.4, 9.3).
  - **Q5** Disk timing independent of `CPU_SPEED`; any combination
    works. Cycles when `CPU_SPEED` is set, wall clock when it is 0 (8.2).
  - **Q7** One timing key per disk-controller card: `FIF_TIMING`,
    `DCDD_TIMING`, `CFDC_TIMING`, `WDI_TIMING` (10).
  - **Q8** Names agreed: `disk-display.exe`, `DISKVIEW*`, `MON> DISK`,
    `MON> TIMING` - and timing can be switched on and off from `MON>`
    (11).
  - Purpose: timing is for "look how slow it was" - people switch it on
    for a minute and off again. Near enough is fine; switching must be
    safe at any moment (8.5, 9).
