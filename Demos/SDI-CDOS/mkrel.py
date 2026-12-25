"""mkrel.py - make CDOSX.COM from the two builds of CDOSX.MAC.

    python mkrel.py CDOSX0.COM CDOSX1.COM CDOSX.COM

CDOSX0.COM has the resident part assembled at RBASE = 0, CDOSX1.COM at
RBASE = 100h. A 'CDXH' header near the start gives where the resident
image starts and how long it is. Inside the image the two builds differ
only in the high bytes of resident addresses, by exactly 1. Those bytes
get a bit in the relocation bitmap (MSB first), which is appended to
the RBASE = 0 build; the loader adds the resident's page to each.
"""
import sys


def main(a, b, out):
    c0 = open(a, "rb").read()
    c1 = open(b, "rb").read()
    h = c0.find(b"CDXH", 0, 32)
    if h < 0:
        sys.exit("mkrel: no CDXH header in the first 32 bytes")
    rimg = c0[h + 4] | c0[h + 5] << 8
    rlen = c0[h + 6] | c0[h + 7] << 8
    off = rimg - 0x100
    if c1[h:h + 8] != c0[h:h + 8]:
        sys.exit("mkrel: the two builds put the image in different places")
    if len(c0) < off + rlen or len(c1) < off + rlen:
        sys.exit(f"mkrel: file shorter than the image ({len(c0)} < {off + rlen})")
    i0, i1 = c0[off:off + rlen], c1[off:off + rlen]
    bits = bytearray((rlen + 7) // 8)
    n = 0
    for i, (x, y) in enumerate(zip(i0, i1)):
        if x == y:
            continue
        if (y - x) & 0xFF != 1:
            sys.exit(f"mkrel: image byte {i:04X} differs by {(y - x) & 0xFF:02X}, not 1")
        bits[i >> 3] |= 0x80 >> (i & 7)
        n += 1
    data = c0[:off + rlen] + bytes(bits)
    open(out, "wb").write(data)
    print(f"mkrel: image {rlen} bytes at {rimg:04X}, {n} relocations, {out} {len(data)} bytes")


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
