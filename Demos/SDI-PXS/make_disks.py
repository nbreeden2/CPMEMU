"""Put PXSHOW, its pictures and its source on the shipped disks.

    python make_disks.py

Run after build.bat (PXSHOW.COM) and pictures/makepics.py (our own
pictures). It writes:

  hd-SDI.unpacked   the IMSAI hard disk (drive I: of the imsai-sdi
                    profile), with diskmap-sdi.json beside it, and
                    diskmap-christmas.json for the Christmas profile:
                      user 0: PXSHOW.COM, PXSHOW.DOC, the pictures, lists
                      user 15: the Christmas cards, XMAS.LST, PXSHOW.COM
                      user 1: PXSHOW.MAC, M80.COM, L80.COM
                      users 2-7: Cromemco's CDOS SDI software for CP/M,
                        with CDOSX and our PIXLOAD (Demos/SDI-CDOS,
                        cdos_users.py; run its build.bat first)
  sdi_pxs_cpm_8.dsk drive B: of the cromemco-sdi profile (8" SSSD):
                    PXSHOW.COM, PXSHOW.DOC, the pictures, lists
  sdi_tools_cdos_8.dsk  (cdos-sdi drive C:) gains PXSHOW.COM

into dist/Disks (the package's disks) and cpmemu/build/disks (the
developer runtime), and cpmemu/tests/boot/rt/disks when it exists. The
dist/Disks folders are not in git: this script is how they are made.
"""
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(REPO, "cpmemu", "tests", "sdi"))
import pxs_check as pc                                       # noqa: E402
sys.path.insert(0, os.path.join(REPO, "Demos", "SDI-CDOS"))
import cdos_users                                            # noqa: E402

TARGETS = [os.path.join(REPO, "dist", "Disks"),
           os.path.join(REPO, "cpmemu", "build", "disks"),
           os.path.join(REPO, "cpmemu", "tests", "boot", "rt", "disks")]
CROMEMCO = ("NORMAN", "GULFBOWL", "LANDSCAP", "ZOM11")       # on Cromemco's B:
OURS = ("XMASTREE", "SNOWFLAK", "MANDEL", "JULIA", "PLASMA", "HILLS",
        "SPIRO", "MOIRE", "COLOURS")                         # pictures/makepics.py
GRAPHICS = "sdi_graphics_cdos_8.dsk"
TOOLS = "sdi_tools_cdos_8.dsk"
CPMDISK = "sdi_pxs_cpm_8.dsk"
HD = "hd-SDI.unpacked"
DISKMAP = ('{ "A": "qpm22d01.unpacked", "B": "SDI-Tetris.unpacked", '
           '"D": "SDI-Mandel.unpacked", "I": "hd-SDI.unpacked" }\n')
# The Christmas profile: GameNight's drives, with hd-SDI as I:.
XMASMAP = ('{ "A": "qpm22d01.unpacked", "B": "SDI-Tetris.unpacked", '
           '"C": "music.unpacked", "D": "SDI-Mandel.unpacked", '
           '"I": "hd-SDI.unpacked" }\n')


def text(s):
    """CP/M text: CRLF lines, Ctrl-Z, whole records."""
    d = s.replace("\r\n", "\n").replace("\n", "\r\n").encode("ascii") + b"\x1a"
    return d + b"\x1a" * (-len(d) % 128)


def lst(names):
    return text("".join(n + "\n" for n in names))


DOC = """PXSHOW 1.0 - Cromemco SDI pictures (.PXS) under CP/M

PXSHOW shows the pictures Cromemco's PIXSAVE saved: the whole 48K of
a 48KTP page with its Colour Map. It needs a Z80, the SDI and a 48KTP
board (two for page 1 and instant slide changes).

  PXSHOW NORMAN             one picture (.PXS is assumed)
  PXSHOW *.PXS              a slide show of every picture, A to Z
  PXSHOW SHOW.LST           a slide show of the pictures a list names
  PXSHOW SHOW.LST /D5 /L    next every 5 seconds, round and round

Options: /0 /1 page 0 or 1 only, /K keep the Colour Map, /G grey
Colour Map, /Q quiet, /Dn next picture every n seconds, /L loop.

Slide show keys: SPACE or RETURN next, BACKSPACE back, ESC stop.
The picture on screen stays up when PXSHOW returns to CP/M.

A list (.LST) has one picture name a line, with or without .PXS and a
drive; Cromemco PRESENT's lists work too. On this disk:
  SHOW.LST      all the pictures
  CROMEMCO.LST  Cromemco's four (1980-82): NORMAN GULFBOWL LANDSCAP ZOM11
  OURS.LST      ours, drawn for CPMEMU: XMASTREE SNOWFLAK MANDEL JULIA
                PLASMA HILLS SPIRO MOIRE COLOURS

Make your own .PXS files from ordinary pictures (PNG, JPG, BMP, GIF)
with pxsconv, which comes with CPMEMU for Windows and Linux.
"""

DOC_SRC = DOC + """
Christmas: user area 15 holds vintage Christmas cards (XMAS01.PXS on,
public domain, from publicdomainpictures.net), with PXSHOW itself:
  USER 15
  PXSHOW XMAS.LST /D8 /L    a Christmas slide show, 8 seconds a card

The source is in user area 1: PXSHOW.MAC (Z80), with M80 and L80 to
build it. To build:
  USER 1
  M80 =PXSHOW
  L80 PXSHOW,PXSHOW/N/E
The new PXSHOW.COM is in user 1; USER 0 goes back to the pictures.

Users 2-7 hold Cromemco's CDOS SDI software, running under CP/M with
CDOSX (the CDOS system calls; user 6): 2 the FORTRAN demos (MATH,
HIROTL, WEATHER), 3 MCAL and CMAPGEN, 4 SDI BASIC, 5 PIXSAVE and
PIXLOAD, 7 the graphics libraries. Each has a READ.ME: TYPE READ.ME.
"""


def need(path):
    if not os.path.exists(path):
        raise SystemExit(f"missing: {path}")
    return open(path, "rb").read()


def add_file(img, name, data):
    """Add a user-0 file to an ibm-3740 image (replacing one of that name)."""
    img = bytearray(img)
    want = pc._fcb_name(name)
    used, free = set(), []
    for i in range(pc.DRM + 1):
        o = pc._rec_offset(i // 4) + (i % 4) * 32
        e = img[o:o + 32]
        if e[0] == 0 and bytes(c & 0x7F for c in e[1:12]) == want:
            img[o] = 0xE5                                    # replace
            free.append(o)
        elif e[0] == 0xE5:
            free.append(o)
        else:
            used.update(b for b in e[16:32] if b)
    blocks = [b for b in range(2, pc.DSM + 1) if b not in used]
    nrec = (len(data) + 127) // 128
    data = data + b"\x1a" * (nrec * 128 - len(data))
    for ext, first in enumerate(range(0, nrec, 128)):
        recs = min(128, nrec - first)
        mine = [blocks.pop(0) for _ in range((recs + 7) // 8)]
        for k, blk in enumerate(mine):
            for r in range(min(8, recs - k * 8)):
                src = (first + k * 8 + r) * 128
                o = pc._rec_offset(blk * 8 + r)
                img[o:o + 128] = data[src:src + 128]
        o = free.pop(0)
        img[o:o + 32] = (bytes([0]) + want + bytes([ext, 0, 0, recs])
                         + bytes(mine + [0] * (16 - len(mine))))
    return bytes(img)


def main():
    com = need(os.path.join(HERE, "PXSHOW.COM"))
    mac = need(os.path.join(HERE, "PXSHOW.MAC"))
    tools = os.path.join(HERE, "tk", "src.unpacked", "0")
    m80, l80 = need(os.path.join(tools, "M80.COM")), need(os.path.join(tools, "L80.COM"))
    if len(m80) != 20096:
        raise SystemExit("M80.COM is not the 20096-byte build (macros broken)")
    cfdc_src = os.path.join(REPO, "dist", "Disks", "CFDC")
    gimg = need(os.path.join(cfdc_src, GRAPHICS))
    pics = {n + ".PXS": pc.read_file(gimg, n + ".PXS") for n in CROMEMCO}
    for n in OURS:
        pics[n + ".PXS"] = need(os.path.join(HERE, "pictures", "out", n + ".PXS"))
    lists = {"SHOW.LST": lst(CROMEMCO + OURS), "CROMEMCO.LST": lst(CROMEMCO),
             "OURS.LST": lst(OURS)}
    # The Christmas cards (pictures/makexmas.py): the hard disk only, user 15
    out = os.path.join(HERE, "pictures", "xmas")
    cards = sorted(f[:-4] for f in (os.listdir(out) if os.path.isdir(out) else [])
                   if len(f) == 10 and f.startswith("XMAS") and f[4:6].isdigit()
                   and f.endswith(".PXS"))
    if not cards:
        raise SystemExit("no XMASnn.PXS in pictures/xmas (pictures/makexmas.py)")
    xmas = {n + ".PXS": need(os.path.join(out, n + ".PXS")) for n in cards}

    user0 = {"PXSHOW.COM": com, "PXSHOW.DOC": text(DOC_SRC)}
    user0.update(pics)
    user0.update(lists)
    user1 = {"PXSHOW.MAC": mac, "M80.COM": m80, "L80.COM": l80}
    user15 = {"PXSHOW.COM": com, "XMAS.LST": lst(cards)}
    user15.update(xmas)
    floppy = {"PXSHOW.COM": com, "PXSHOW.DOC": text(DOC)}
    floppy.update(pics)
    floppy.update(lists)
    cpmdisk = pc.make_disk(floppy)
    tools_img = add_file(need(os.path.join(cfdc_src, TOOLS)), "PXSHOW.COM", com)
    cdos = cdos_users.users()                                # users 2-7

    for root in TARGETS:
        if not os.path.isdir(root):
            continue
        fif = os.path.join(root, "FIF")
        hd = os.path.join(fif, HD)
        shutil.rmtree(hd, ignore_errors=True)
        for u in range(16):
            os.makedirs(os.path.join(hd, str(u)))
        for u, files in ((0, user0), (1, user1), (15, user15)):
            for n, d in files.items():
                open(os.path.join(hd, str(u), n), "wb").write(d)
        cdos_users.write(hd, cdos)
        open(os.path.join(fif, "diskmap-sdi.json"), "w").write(DISKMAP)
        open(os.path.join(fif, "diskmap-christmas.json"), "w").write(XMASMAP)
        cfdc = os.path.join(root, "CFDC")
        os.makedirs(cfdc, exist_ok=True)
        open(os.path.join(cfdc, CPMDISK), "wb").write(cpmdisk)
        open(os.path.join(cfdc, TOOLS), "wb").write(tools_img)
        print(f"{root}: {HD} (users 0/1/15: {len(user0)}/{len(user1)}/{len(user15)}"
              f" files, 2-7: {sum(len(f) for f in cdos.values())}), {CPMDISK}, {TOOLS}")
    print(f"{CPMDISK}: {sum((len(d) + 1023) // 1024 for d in floppy.values())}K of 241K")


if __name__ == "__main__":
    main()
