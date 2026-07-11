# WDI-II sector-I/O self-test (Cromemco phase C8.3)

Bare-metal diagnostic that proves the emulated Cromemco WDI-II hard-disk
controller moves data end-to-end: CPU -> Z80-DMA -> host `dma_read`/`dma_write`
hooks -> `.hdd` image (and back). No CP/M, no floppy, no MEMON boot -- the
generated program **is** the ROM and `AUTOSTART` jumps straight to it, so it
only exercises the WDI ports (E0-EF) and RAM.

## What it does

`wdi-selftest.py` hand-assembles ~200 bytes of 8080 and emits an Intel HEX at
ORG 0100h. The program:

1. **Test 1 (disk write / `dma_read` path):** builds a 517-byte block in RAM
   `[sync, head=0, cyllo=0, cylhi=0, sector=0, <512 bytes 00,01,02,..>]`,
   programs the WDI's Z80-DMA (len=516, source = the buffer), sets `write_gate`
   (command bus register 2) and pulses `dma_rdy` -- the controller pulls the
   buffer via `dma_read` and writes 512 bytes at file offset `sector*512 = 0`.
2. **Test 2 (mem-to-mem / `dma_write` path):** builds a second block (pattern
   `80,81,82,..`, sector=1), does a WDI **mem-to-mem** DMA copy (which uses the
   `dma_write` host hook), then disk-writes the *copied* buffer to sector 1.
   Sector 1 only ends up correct if `dma_write` populated the copy buffer.

Initial WDI state after reset is `unit=0, head=0, cyl=0, online` (hd0), so no
seek / CTC rotational-sync is needed -- writes are deterministic because the
target sector comes from the DMA'd block header, not disk rotation.

## Run it

From `cpmemu/build/` (needs a built `cpmemu.exe` with `WDI=on` support):

```sh
mkdir -p wdi83
python ../tests/wdi-selftest/wdi-selftest.py wdi83/wditest.hex
cp ../tests/wdi-selftest/wdi-selftest.cnf profiles/
# a blank type-0 "H8-1" image (10,874,880 bytes) named hd0.hdd next to the hex:
cp <somewhere>/empty.hdd wdi83/hd0.hdd     # e.g. dist/.../disks/CFDC/empty.hdd
# edit the two absolute paths in profiles/wdi-selftest.cnf to match, then:
cpmemu.exe --profile wdi-selftest
```

Let it run ~2 s and stop it (a bare HLT does not exit the emulator). Then check
the image:

```python
d = open('wdi83/hd0.hdd','rb').read()
assert d[0:512]    == bytes(i & 0xff for i in range(512))          # sector 0
assert d[512:1024] == bytes((0x80+i) & 0xff for i in range(512))   # sector 1
assert d[1024:].count(0) == len(d) - 1024                          # rest untouched
print("PASS")
```

## Result (2026-07-11)

PASS on a clean build: sector 0 = `00,01,02,..`, sector 1 = `80,81,82,..`,
remainder zero. Confirms `dma_read`, `dma_write`, `start_bus_request`, the
Z80-DMA WR0-WR6 programming decode, the PIO command-bus protocol, `wdi_pos`
offset math, and the `.hdd` file write all work together.

## Notes

- `SOUND=off DAZZLER=off` in the profile: with sound enabled and no player
  running, `sound_init`'s connect attempt stalls startup for a few seconds.
  Unrelated to the WDI; just avoided here so the CPU starts promptly.
- The image must be a recognized geometry or the drive comes up offline. The
  bundled `empty.hdd` is a type-0 H8-1 (3 heads x 354 cyl x 20 sec x 512).
