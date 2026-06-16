#!/usr/bin/env python3
# f2_golden.py - dump the full-disk sector image the PYTHON fifDirSrv core
# serves for a .unpacked tree, as the F2 differential-harness reference.
#
# Reads every (track, 1-based wire sector) of the geometry through the same
# DirDisk.read_sector the real server uses (watch_dir=False -> no sentinel,
# matching the embedded C core), and writes the concatenated 128-byte sectors
# to a golden .bin. The C harness (f2_diff.c) reproduces this and diffs.
#
#   python f2_golden.py <wheel_dir> <root.unpacked> <out.bin> [dsk|hdd]
#
# LOCAL USE ONLY - drives David McNaughton's proprietary fifDirSrv (with
# permission) purely as a test oracle; not redistributed.

import sys

def main():
    if len(sys.argv) < 4:
        print("usage: f2_golden.py <wheel_dir> <root> <out.bin> [dsk|hdd]", file=sys.stderr)
        return 2
    wheel, root, out_path = sys.argv[1], sys.argv[2], sys.argv[3]
    kind = (sys.argv[4] if len(sys.argv) > 4 else "dsk").lower()

    sys.path.insert(0, wheel)
    from fdc.disk.filesystem.dirfs import DirDisk
    from fdc.disk.geometry import GEOM_DSK, GEOM_HDD
    geom = GEOM_HDD if kind == "hdd" else GEOM_DSK

    dd = DirDisk(root, geom, watch_dir=False)

    buf = bytearray()
    for trk in range(geom.tracks):
        for sec in range(1, geom.sectors + 1):
            data, *_ = dd.read_sector(trk, sec)
            b = bytes(data)
            if len(b) < 128:
                b = b + b"\x00" * (128 - len(b))
            buf += b[:128]

    with open(out_path, "wb") as f:
        f.write(buf)
    print(f"golden: {len(buf)} bytes ({geom.tracks}x{geom.sectors} sectors) -> {out_path}")
    return 0

if __name__ == "__main__":
    sys.exit(main())
