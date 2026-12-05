# disk-display

SDL3 window that shows what cpmemu's disks are doing: which drive is in
use, where its head is, and every sector read or written. A companion
program like `frontpanel-display` and `sdi-display`: it listens, cpmemu
connects. See [`DISK_DISPLAY.md`](../DISK_DISPLAY.md) for the design.

It works with the disk controllers whose disk work happens inside
cpmemu: the IMSAI FIF with `FIF = internal`, the MITS 88-DCDD (including
the 8 MB FDC+ drive) and the Cromemco 16FDC with the WDI-II hard disks.
With `FIF = fdcserver`, fdcServer has its own window and cpmemu won't
use this one.

## What it shows

- **Platter** - the drive in use (or the one you pinned). It doesn't
  turn: track 0 is the outer ring and sectors are fixed wedges, the
  first sector just right of the line at 12 o'clock and the last just
  left of it (sector 1 on the FIF and 16FDC, sector 0 on the 88-DCDD
  and WDI). The last 4 accesses are lit as a trail: the newest
  brightest, each older one dimmer, all gone within a second once the
  disk is quiet. Green = read, orange = write, blue = format. Disks
  with more than 200 cylinders are drawn in bands. The yellow marker is
  the head's cylinder.
- **DRV TRK SID SEC DMA RES** - the last access, on 7-segment displays.
  DMA reads `----` on the programmed-I/O controllers (88-DCDD, 16FDC);
  the 88-DCDD has no SID. RES is the controller's own status byte.
- **Drive list** - every drive with its image and format. The square
  lights on each access. Click a drive to keep it on the platter; click
  it again to follow the drive in use.
- **Timing** switch - asks cpmemu to slow the IMSAI FIF's disks down to
  real-drive speed (`FIF = internal` only; the same as `MON> TIMING`).
  The switch shows what cpmemu reports back. With timing on, sectors
  light at the real drive's pace; nothing on the platter shows the disk
  turning (at 360 rpm it only blinked and jumped).

## Build

Requires an SDL3 dev package; by default the build reuses the sibling
`dazzler-display\SDL3-3.4.4` copy (override with `SDL2_DIR`).

```
build.bat
```

Produces `build\disk-display.exe` (+ `build\SDL3.dll` copied beside it).

## Run

```
disk-display.exe                 listens on 127.0.0.1:13795
disk-display.exe --port N        another port (the profile's DISKVIEW_DISPLAY)
disk-display.exe --demo          a made-up FIF and disk traffic, no cpmemu
```

In the profile:

```
DISKVIEW           = on
DISKVIEW_AUTOSTART = on          ; cpmemu starts disk-display itself
#> disk-display.exe --port 13795
```

## Tests

`--test-script FILE` runs the window hidden and drives it without the
real mouse or screen: `click X Y`, `wait MS`, `sectors N MS` (wait for N
accesses), `shot FILE.png`, `quit`. `cpmemu\tests\diskview\display_check.py`
uses it against a pretend cpmemu and a live Cromix boot.
