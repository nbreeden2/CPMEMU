"""Check pxs.py (the PXS reference code) - offline and against Cromemco.

    python pxs_check.py            offline checks, then Cromemco's PIXLOAD
    python pxs_check.py --offline  offline checks only

Offline:
  - Cromemco's four pictures (dist\\Disks\\CFDC sdi_graphics_cdos_8.dsk,
    read with a small CP/M reader below) decode to 48K; re-encoding
    them decodes back to the same 48K.
  - Synthetic pages (blank, bars, noise, gradient, bit mode) round-trip,
    with the encoder's automatic settings and with forced narrow run
    widths (long runs split up).
  - No run of length 1 is ever written (PIXLOAD would copy 64K).

Against Cromemco (the real test of the encoder): every file we encode
goes on a fresh 8" CDOS disk as drive C:, and Cromemco's PIXLOAD 1.21
(drive B) loads it under CDOS 2.58 in cpmemu. The 48K page and the
Colour Map PIXLOAD leaves behind (taken from an emulator snapshot) must
match what we encoded. Cromemco's own four files are loaded too, as the
control. Skipped when the CDOS disks (local-only) are missing.
"""
import os
import random
import shutil
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import pxs                                                  # noqa: E402

# ------------------------------------------------- 8" SSSD (ibm-3740) disks
# 77 tracks x 26 x 128, 2 system tracks, skew 6, 1K blocks, 243 blocks,
# 64 directory entries in blocks 0-1. The .dsk holds physical sectors in
# order, as cpmtools' ibm-3740 format reads it.
SPT, TRACKS, OFF, BLK, DSM, DRM = 26, 77, 2, 1024, 242, 63
DISK_SIZE = TRACKS * SPT * 128
SKEW = [1, 7, 13, 19, 25, 5, 11, 17, 23, 3, 9, 15, 21,
        2, 8, 14, 20, 26, 6, 12, 18, 24, 4, 10, 16, 22]


def _rec_offset(rec):
    """Logical 128-byte record (from track OFF) -> byte offset."""
    track, s = OFF + rec // SPT, rec % SPT
    return (track * SPT + SKEW[s] - 1) * 128


def _fcb_name(name):
    base, _, ext = name.upper().partition(".")
    if not (1 <= len(base) <= 8 and len(ext) <= 3):
        raise ValueError(f"{name}: not a CP/M 8.3 name")
    return (base.ljust(8) + ext.ljust(3)).encode("ascii")


def make_disk(files):
    """{name: bytes} -> a fresh data disk image (no system tracks)."""
    img = bytearray(b"\xe5" * DISK_SIZE)
    dirents = []
    block = 2                                  # 0-1 = directory
    for name, data in files.items():
        nrec = (len(data) + 127) // 128
        data = data + b"\x1a" * (nrec * 128 - len(data))
        extent = 0
        for first in range(0, max(nrec, 1), 128):        # 16K extents
            recs = min(128, nrec - first)
            blocks = []
            for b in range(0, recs, 8):
                if block > DSM:
                    raise ValueError("disk full")
                blocks.append(block)
                for r in range(min(8, recs - b)):
                    src = (first + b + r) * 128
                    o = _rec_offset(block * 8 + r)
                    img[o:o + 128] = data[src:src + 128]
                block += 1
            dirents.append(bytes([0]) + _fcb_name(name)
                           + bytes([extent, 0, 0, recs])
                           + bytes(blocks + [0] * (16 - len(blocks))))
            extent += 1
    if len(dirents) > DRM + 1:
        raise ValueError("directory full")
    for i, e in enumerate(dirents):
        o = _rec_offset(i // 4) + (i % 4) * 32
        img[o:o + 32] = e
    return bytes(img)


def read_file(img, name):
    """Read a user-0 file from an ibm-3740 image (enough for our disks)."""
    want = _fcb_name(name)
    exts = []
    for i in range(DRM + 1):
        o = _rec_offset(i // 4) + (i % 4) * 32
        e = img[o:o + 32]
        if e[0] == 0 and bytes(c & 0x7F for c in e[1:12]) == want:
            exts.append((e[12] + 32 * e[14], e[15], e[16:32]))
    if not exts:
        raise FileNotFoundError(name)
    out = bytearray()
    for _, rc, blocks in sorted(exts):
        recs = []
        for b in blocks:
            if b:
                recs += [b * 8 + r for r in range(8)]
        for r in recs[:rc]:
            o = _rec_offset(r)
            out += img[o:o + 128]
    return bytes(out)


# ------------------------------------------------------- test pictures

GREYS = [(i, i, i) for i in range(16)]


def blank_page(c82=0xC0, c83=0x01, cm=GREYS):
    page = bytearray(pxs.PAGE)
    page[pxs.P82], page[pxs.P83] = c82, c83
    pxs.set_colour_map(page, cm)
    return page


def synthetic():
    rnd = random.Random(1980)
    pages = {}
    pages["BLANK"] = blank_page()
    p = blank_page(cm=[(i, 15 - i, (i * 7) & 15) for i in range(16)])
    for col in range(3, 192):
        p[col * 256:col * 256 + 241] = bytes([((col - 3) * 16 // 189) * 0x11]) * 241
    pages["BARS"] = p
    p = blank_page()
    for col in range(3, 192):
        for row in range(241):
            p[col * 256 + row] = rnd.randrange(256)
    pages["NOISE"] = p
    p = blank_page()
    for col in range(3, 192):
        for row in range(241):
            a, b = ((col * 2 + row) // 24) & 15, ((col * 2 + 1 + row) // 24) & 15
            p[col * 256 + row] = a | (b << 4)
    pages["GRAD"] = p
    p = blank_page(c82=0xC4)                    # bit option, all hi-res
    for col in range(3):
        p[col * 256:col * 256 + 241] = b"\xff" * 241
    for col in range(3, 192):
        for row in range(241):
            p[col * 256 + row] = 0x99 if (col + row // 8) & 1 else 0x00
    pages["BITS"] = p
    return {k: bytes(v) for k, v in pages.items()}


# ------------------------------------------------------------ checks

def check_runs(data):
    st = {}
    pxs.decode(data, st)          # raises on a run of 1
    return st


def offline(cromemco):
    fails = 0
    tests = dict(synthetic())
    tests.update({k: pxs.decode(v) for k, v in cromemco.items()})
    for name, page in tests.items():
        for rb in (None, 4, 14):
            try:
                enc = pxs.encode(page, run_bits=rb)
                check_runs(enc)
                ok = pxs.decode(enc) == page
            except pxs.PXSError as e:
                ok, enc = False, str(e)
            label = f"{name} run width {rb or 'auto'}"
            if ok:
                print(f"  ok    {label}: {len(enc)} bytes")
            else:
                fails += 1
                print(f"  FAIL  {label}: {enc if isinstance(enc, str) else 'round trip differs'}")
    return fails


def against_pixload(cromemco, ours):
    """Load every file with Cromemco's PIXLOAD in cpmemu; compare."""
    import sdipic as sp
    bs = sp.bs
    disks = {d: os.path.join(sp.CDOS_DISKS, d) for d in (sp.CDOS_A, sp.CDOS_B)}
    files = dict(cromemco)
    files.update(ours)
    want = {n: pxs.decode(d) for n, d in files.items()}
    bs.stage_runtime()
    ddir = os.path.join(bs.RT, "disks", "CFDC")
    os.makedirs(ddir, exist_ok=True)
    for d, src in disks.items():
        shutil.copy2(src, os.path.join(ddir, d))
    cdisk = "_t_pxs_c.dsk"
    with open(os.path.join(ddir, cdisk), "wb") as f:
        f.write(make_disk({n + ".PXS": d for n, d in files.items()}))
    prof = "_t_pxs_check"
    with open(os.path.join(bs.RT, "profiles", prof + ".cnf"), "w") as f:
        f.write("SDI = on\nSDI_HOST = 127.0.0.1\n"
                f"SDI_PORT_TCP = {sp.SDI_PORT}\n" + sp.CDOS_BASE
                + f"CFDC_DRIVE_A = {sp.CDOS_A}\nCFDC_DRIVE_B = {sp.CDOS_B}\n"
                  f"CFDC_DRIVE_C = {cdisk}\nSDI_48KTP = 2\n")
    import subprocess
    env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen")
    disp = subprocess.Popen([sp.SDI_EXE, str(sp.SDI_PORT)], env=env,
                            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    time.sleep(1.0)
    emu = subprocess.Popen([bs.EXE, "--profile", prof, "--no-autostart"],
                           cwd=bs.RT, stdin=subprocess.DEVNULL,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    c = bs.Ctl()
    fails = 0
    tmp = tempfile.mkdtemp(prefix="pxs_")
    try:
        if not c.connect(time.time() + 15):
            print("  FAIL  no control port")
            return 1
        c.rpc("events.subscribe", {"topics": ["console.output"]})
        for send, expect, tmo in [("GO C000\r", r"A\.", 60), ("B:\r", r"B\.", 10)]:
            m = c.mark()
            time.sleep(0.3)
            c.send(send)
            if not c.wait_for(expect, m, tmo):
                print(f"  FAIL  no {expect!r} after {send!r}")
                return 1
        for name in files:
            m = c.mark()
            time.sleep(0.3)
            c.send(f"PIXLOAD C:{name}.PXS\r")
            if not c.wait_for(r"loaded[^\n]*\n[\s\S]*B\.", m, 120):
                print(f"  FAIL  {name}: PIXLOAD did not say 'loaded'")
                fails += 1
                continue
            snap = os.path.join(tmp, name)
            c.rpc("emulator.save", {"path": snap})
            d = open(os.path.join(snap, "card-Cromemco SDI.bin"), "rb").read()
            # v2: version(2) 82h 83h R[16] G[16] B[16] flag, page 0, page 1
            page = d[53:53 + pxs.PAGE]
            cm = list(zip(d[4:20], d[20:36], d[36:52]))
            why = []
            if page != want[name]:
                n = sum(1 for a, b in zip(page, want[name]) if a != b)
                why.append(f"{n} bytes of the page differ")
            if cm != pxs.colour_map(want[name]):
                why.append("Colour Map differs")
            if (d[2], d[3]) != (want[name][pxs.P82], want[name][pxs.P83]):
                why.append(f"82h/83h = {d[2]:02X}/{d[3]:02X}")
            if why:
                fails += 1
                print(f"  FAIL  PIXLOAD {name}: {'; '.join(why)}")
            else:
                print(f"  ok    PIXLOAD {name} ({len(files[name])} bytes)")
    finally:
        try:
            c.rpc("emulator.shutdown", timeout=3)
        except Exception:
            pass
        for p in (emu, disp):
            try:
                p.wait(15)
            except subprocess.TimeoutExpired:
                p.kill()
        shutil.rmtree(tmp, ignore_errors=True)
    return fails


def main():
    sys.path.insert(0, os.path.join(HERE, "..", "boot"))
    import sdipic as sp
    gdisk = os.path.join(sp.CDOS_DISKS, sp.CDOS_B)
    cromemco = {}
    if os.path.exists(gdisk):
        img = open(gdisk, "rb").read()
        for n in ("NORMAN", "GULFBOWL", "LANDSCAP", "ZOM11"):
            cromemco[n] = read_file(img, n + ".PXS")
    else:
        print(f"note: {gdisk} missing - Cromemco's pictures skipped")
    print("offline:")
    fails = offline(cromemco)
    if "--offline" not in sys.argv:
        if not cromemco:
            print("Cromemco's PIXLOAD: SKIP (CDOS disks missing)")
        else:
            print("Cromemco's PIXLOAD:")
            ours = {"P" + k[:7]: pxs.encode(v) for k, v in synthetic().items()}
            ours.update({"R" + k[:7]: pxs.encode(pxs.decode(v))
                         for k, v in cromemco.items()})
            ours["R4BARS"] = pxs.encode(synthetic()["BARS"], run_bits=4)
            fails += against_pixload(cromemco, ours)
    print("PASS" if not fails else f"FAIL ({fails})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
