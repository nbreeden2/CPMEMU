"""Check pxsconv (pxsconv/, PXS_TOOLS.md step 2) against pxs.py.

    python pxsconv_check.py [path/to/pxsconv]

1. Same codec as the reference: pxsconv --pack writes byte-identical
   files to pxs.encode for Cromemco's four pictures (when the local
   CDOS disks are there) and the synthetic pages; --unpack and -d agree
   with pxs.decode and pxs.render.
2. Conversions: test pictures made here, through each mode and option.
   Every file decodes, re-encodes identically (pxs.encode of the page),
   has the right control bytes, and does what its option says (borders,
   palettes, greys, bit mode slots, exact colours when nothing needs
   changing).
"""
import os
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import pxs                                                  # noqa: E402
import pxs_check                                            # noqa: E402

REPO = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
EXE = os.path.join(REPO, "pxsconv", "build",
                   "pxsconv" + (".exe" if os.name == "nt" else ""))

FAILS = []


def check(cond, what):
    print(("  ok    " if cond else "  FAIL  ") + what)
    if not cond:
        FAILS.append(what)


def run(*args):
    r = subprocess.run([EXE] + [str(a) for a in args], capture_output=True,
                       text=True)
    if r.returncode != 0:
        raise RuntimeError(f"pxsconv {' '.join(map(str, args))}: "
                           f"exit {r.returncode}: {r.stderr.strip()}")
    return r


def read_png(path):
    """8-bit RGB, non-interlaced PNG (what stb_image_write and
    pxs.write_png make) -> w, h, rgb."""
    d = open(path, "rb").read()
    assert d[:8] == b"\x89PNG\r\n\x1a\n"
    pos, idat = 8, b""
    while pos < len(d):
        n, t = struct.unpack(">I4s", d[pos:pos + 8])
        c = d[pos + 8:pos + 8 + n]
        if t == b"IHDR":
            w, h, depth, ctype, _, _, inter = struct.unpack(">IIBBBBB", c)
            assert (depth, ctype, inter) == (8, 2, 0), "only 8-bit RGB"
        elif t == b"IDAT":
            idat += c
        pos += 12 + n
    raw = zlib.decompress(idat)
    stride = w * 3
    out = bytearray()
    prev = bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - 3] if i >= 3 else 0
            b = prev[i]
            c = prev[i - 3] if i >= 3 else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 255
        out += line
        prev = line
    return w, h, bytes(out)


def picture(w, h, fn):
    rgb = bytearray()
    for y in range(h):
        for x in range(w):
            rgb += bytes(fn(x, y))
    return w, h, bytes(rgb)


def codec(tmp, cromemco):
    print("codec (pxsconv against pxs.py):")
    pages = dict(pxs_check.synthetic())
    pages.update({k: pxs.decode(v) for k, v in cromemco.items()})
    for name, page in pages.items():
        raw, out = os.path.join(tmp, name + ".raw"), os.path.join(tmp, name + ".PXS")
        open(raw, "wb").write(page)
        run("--pack", raw, out)
        check(open(out, "rb").read() == pxs.encode(page),
              f"{name}: --pack = pxs.encode")
    for name, data in cromemco.items():
        f = os.path.join(tmp, "C" + name + ".PXS")
        open(f, "wb").write(data)
        raw, png = os.path.join(tmp, name + ".unp"), os.path.join(tmp, name + ".png")
        run("--unpack", f, raw)
        check(open(raw, "rb").read() == pxs.decode(data), f"{name}: --unpack = pxs.decode")
        run("-d", f, png)
        check(read_png(png) == pxs.render(pxs.decode(data)), f"{name}: -d = pxs.render")
        r = run("-i", f)
        check(f"{len(data)} bytes" in r.stdout, f"{name}: -i reports the size")


def conversions(tmp, cromemco):
    print("conversions:")
    pics = {
        # a colour sweep, wider than 4:3: --fit leaves bands top and bottom
        "sweep": picture(640, 360, lambda x, y: (x * 255 // 639, y * 255 // 359,
                                                 255 - x * 255 // 639)),
        # tall: --fit leaves bands left and right
        "tall": picture(200, 400, lambda x, y: (200, 120, 40)),
        # tiny: scaled up (bilinear)
        "tiny": picture(40, 30, lambda x, y: ((x * 6) & 255, (y * 8) & 255, 128)),
        # 16 exact SDI colours as bars, already 378 x 241
        "bars": picture(378, 241, lambda x, y: (((x * 16 // 378) * 17,) * 3)),
    }
    for name, (w, h, rgb) in pics.items():
        pxs.write_png(os.path.join(tmp, name + ".png"), w, h, rgb)

    def conv(src, out, *opts):
        raw = os.path.join(tmp, out + ".raw")
        o = os.path.join(tmp, out)
        run(*opts, "--raw", raw, os.path.join(tmp, src + ".png"), o)
        data, page = open(o, "rb").read(), open(raw, "rb").read()
        check(pxs.decode(data) == page and pxs.encode(page) == data,
              f"{out}: decodes to its page; pxs.encode(page) = the file")
        return page

    # defaults: nybble, fit, Floyd-Steinberg
    page = conv("sweep", "SWEEP.PXS")
    check((page[pxs.P82], page[pxs.P83]) == (0xC0, 0x01), "SWEEP: 82h C0, 83h 01")
    cm = pxs.colour_map(page)
    lum = [299 * r + 587 * g + 114 * b for r, g, b in cm]
    check(lum == sorted(lum), "SWEEP: Colour Map sorted dark to light")
    w, h, rgb = pxs.render(page)
    check(rgb[0:3] == b"\0\0\0" and rgb[(h - 1) * w * 3:][:3] == b"\0\0\0",
          "SWEEP: --fit borders top and bottom are black")
    mid = ((h // 2) * w + w // 2) * 3
    check(rgb[mid:mid + 3] != b"\0\0\0", "SWEEP: the middle is picture")

    page = conv("tall", "TALL.PXS", "--border", "0000FF")
    w, h, rgb = pxs.render(page)
    row = (h // 2) * w * 3
    check(rgb[row:row + 3] == bytes((0, 0, 255)), "TALL: --border 0000FF at the left")
    c = rgb[row + (w // 2) * 3:][:3]
    check(abs(c[0] - 204) <= 17 and abs(c[1] - 119) <= 17 and abs(c[2] - 34) <= 17,
          f"TALL: centre colour close to the picture's ({c.hex()})")

    page = conv("sweep", "SWEEPF.PXS", "--fill")
    w, h, rgb = pxs.render(page)
    check(rgb[0:3] != b"\0\0\0", "SWEEPF: --fill has no border")

    conv("tiny", "TINY.PXS")
    conv("sweep", "SWEEPS.PXS", "--stretch", "--dither", "ordered")
    conv("sweep", "SWEEPN.PXS", "--dither", "none")

    page = conv("sweep", "SWEEPG.PXS", "--grey")
    check(pxs.colour_map(page) == [(i, i, i) for i in range(16)], "SWEEPG: 16 greys")

    # exact: SDI colours at SDI size come through unchanged
    page = conv("bars", "BARS.PXS", "--stretch", "--dither", "none")
    w, h, rgb = pxs.render(page)
    check((w, h, rgb) == pics["bars"], "BARS: --stretch, no dither: pixel-exact")

    # palette given, and --save-palette gives the same file back
    palf = os.path.join(tmp, "warm.pal")
    warm = [(i, i // 2, 15 - i) for i in range(16)]
    open(palf, "w").write("# test\n" + "".join(f"{r:X}{g:X}{b:X}\n" for r, g, b in warm))
    saved = os.path.join(tmp, "saved.pal")
    page = conv("sweep", "SWEEPP.PXS", "--palette", palf, "--save-palette", saved)
    check(pxs.colour_map(page) == warm, "SWEEPP: --palette used as given")
    lines = [ln for ln in open(saved).read().split("\n") if ln and ln[0] != "#"]
    check(lines == [f"{r:X}{g:X}{b:X}" for r, g, b in warm], "SWEEPP: --save-palette")

    # bit mode
    page = conv("sweep", "SWEEPB.PXS", "-m", "bit")
    check((page[pxs.P82], page[pxs.P83]) == (0xC4, 0x01), "SWEEPB: 82h C4 (bit option)")
    check(all(page[c * 256 + r] == 0xFF for c in range(3) for r in range(241)),
          "SWEEPB: every segment hi-res (control area FF)")
    w, h, rgb = pxs.render(page)
    cols = {rgb[i:i + 3] for i in range(0, len(rgb), 3)}
    check((w, h) == (756, 482) and cols == {b"\0\0\0", b"\xff\xff\xff"},
          "SWEEPB: 756x482, black and white only")

    # preview = -d of the file
    prev, dpng = os.path.join(tmp, "prev.png"), os.path.join(tmp, "d.png")
    run("--preview", prev, os.path.join(tmp, "sweep.png"), os.path.join(tmp, "SWEEPV.PXS"))
    run("-d", os.path.join(tmp, "SWEEPV.PXS"), dpng)
    check(read_png(prev) == read_png(dpng), "--preview = -d of the file")

    # 8.3 note
    r = run(os.path.join(tmp, "sweep.png"), os.path.join(tmp, "toolongname.pxs"))
    check("8.3" in r.stderr, "a long output name gets the 8.3 note")

    # Cromemco's NORMAN back through pxsconv with its own Colour Map
    if "NORMAN" in cromemco:
        page0 = pxs.decode(cromemco["NORMAN"])
        w, h, rgb = pxs.render(page0)
        pxs.write_png(os.path.join(tmp, "norman.png"), w, h, rgb)
        open(palf, "w").write("".join(f"{r:X}{g:X}{b:X}\n"
                                      for r, g, b in pxs.colour_map(page0)))
        page = conv("norman", "NORMAN2.PXS", "--stretch", "--dither", "none",
                    "--palette", palf)
        check(pxs.render(page) == (w, h, rgb), "NORMAN: back through pxsconv, same picture")


def main():
    global EXE
    if len(sys.argv) > 1:
        EXE = sys.argv[1]
    if not os.path.exists(EXE):
        print(f"pxsconv not built: {EXE}")
        return 1
    sys.path.insert(0, os.path.join(HERE, "..", "boot"))
    import sdipic as sp
    gdisk = os.path.join(sp.CDOS_DISKS, sp.CDOS_B)
    cromemco = {}
    if os.path.exists(gdisk):
        img = open(gdisk, "rb").read()
        for n in ("NORMAN", "GULFBOWL", "LANDSCAP", "ZOM11"):
            cromemco[n] = pxs_check.read_file(img, n + ".PXS")
    else:
        print(f"note: {gdisk} missing - Cromemco's pictures skipped")
    with tempfile.TemporaryDirectory(prefix="pxsconv_") as tmp:
        codec(tmp, cromemco)
        conversions(tmp, cromemco)
    print("PASS" if not FAILS else f"FAIL ({len(FAILS)})")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
