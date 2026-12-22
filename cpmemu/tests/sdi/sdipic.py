"""SDI picture tests: run a program, capture what sdi-display shows, compare.

    python tests\\sdi\\sdipic.py              run every case
    python tests\\sdi\\sdipic.py WEATHER      run one case
    python tests\\sdi\\sdipic.py --update     store the new pictures as right

Each case boots a profile with cpmemu --no-autostart and an SDI pointed
at a private port, where sdi-display listens with SDL's offscreen video
driver (no window opens) and --dump. The case types its commands, waits,
then shuts cpmemu down; sdi-display writes the picture it was showing as
a BMP in tests\\sdi\\out\\ and exits. The picture is compared with the hash
stored in tests\\sdi\\sdipic.json (a PNG copy is written beside the BMP to
look at).

This tests the whole chain - the program, cpmemu's SDI card and memory,
the stream, and sdi-display's decoder - against Cromemco's manual.

Cases that need a disk not in the repo (the Cromemco SDI disks live in
the local-only dist\\Disks\\CFDC folder) are skipped when it's missing.
Uses tests\\boot's runtime folder (rt\\) and control-port client.
"""
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "boot"))
import boot_smoke as bs                                     # noqa: E402

REPO = bs.REPO
OUT = os.path.join(HERE, "out")
REF = os.path.join(HERE, "sdipic.json")
SDI_EXE = os.path.join(REPO, "sdi-display", "build",
                       "sdi-display" + (".exe" if os.name == "nt" else ""))
SDI_PORT = 13799                   # private: never the user's 13752 window

CDOS_BASE = """VERBOSE   = 0
ROM       = ../rom/rdos0308.hex
SWITCHES  = 10
CROMEMCO_BANK = on
CFDC      = on
TUART0A   = cmd
CFDC_DISKS_DIR = ../disks/CFDC
"""

# The shipped CDOS SDI disks (dist\\Disks\\CFDC, the cdos-sdi profile):
# A: CDOS 2.58 + Cromemco's 1980 SDI demos, B: SDI Graphics Software
# (SDIBAS, PIXLOAD 1.21) + pictures, C: more SDI tools (MCAL, PRESENT,
# FONT, ...). Built from Cromemco's own disks.
CDOS_DISKS = os.path.join(REPO, "dist", "Disks", "CFDC")
CDOS_A = "sdi_demo_cdos258_8.dsk"
CDOS_B = "sdi_graphics_cdos_8.dsk"
CDOS_C = "sdi_tools_cdos_8.dsk"


def cdos_case(steps, settle=2):
    """A CDOS 2.58 case with the three SDI disks and two 48KTP boards."""
    return {
        "profile": CDOS_BASE + "CFDC_DRIVE_A = " + CDOS_A + "\n"
                               "CFDC_DRIVE_B = " + CDOS_B + "\n"
                               "CFDC_DRIVE_C = " + CDOS_C + "\n"
                               "SDI_48KTP = 2\n",
        "disk": {os.path.join(CDOS_DISKS, d): os.path.join("CFDC", d)
                 for d in (CDOS_A, CDOS_B, CDOS_C)},
        "steps": [("GO C000\r", r"A\.", 60)] + steps,
        "settle": settle,
    }


# name: profile text (SDI lines added), disk to stage {src: dst under
# rt\disks}, steps (send, expect-regex, timeout) as in boot_smoke, then
# seconds to let the picture settle before shutdown.
CASES = {
    # Cromemco's own 1980 demos (SDI demo disk 256SDEMO). Each draws in a
    # 48K mode and returns to A. with the picture left on screen. WEATHER
    # draws "CROMEMCO" in 16 colours; HIROTL is 756x482 bit mode.
    "WEATHER": cdos_case([("WEATHER\r", r"A\.", 120)]),
    "MATH":    cdos_case([("MATH\r", r"A\.", 120)]),
    "HIROTL":  cdos_case([("HIROTL\r", r"A\.", 120)]),
    # PIXLOAD 1.21 (272CSDI) showing two of its pictures from B:
    # NORMAN is a 378x241 photo, LANDSCAP a 756x482 picture.
    "NORMAN":   cdos_case([("B:\r", r"B\.", 10),
                           ("PIXLOAD NORMAN.PXS\r", r"B\.", 120)]),
    "LANDSCAP": cdos_case([("B:\r", r"B\.", 10),
                           ("PIXLOAD LANDSCAP.PXS\r", r"B\.", 120)]),
    # MCAL 01.08 (272CSDI), Cromemco's monitor calibration program, on
    # drive C: mode 1 colour bars and mode 2 convergence grid.
    "MCAL":     cdos_case([("C:MCAL\r", r"\?", 60), ("1", r"\?", 60)], settle=3),
    "MCALGRID": cdos_case([("C:MCAL\r", r"\?", 60), ("2", r"\?", 60)], settle=3),
    # PRESENT 1.02 (272CSDI) running our SHOW.LST slide list on drive B;
    # it chains A:PIXLOAD for each slide. Captured on the first, NORMAN.
    "PRESENT":  cdos_case([("B:\r", r"B\.", 10),
                           ("C:PRESENT SHOW.LST\r", r"GULFBOWL\.PXS", 120)],
                          settle=3),
    # SDI BASIC (255SDIGR) running SDIDEMO.ASC, our short example that
    # uses Cromemco's library calls (Cromemco's own COLOUR.ASC calls a
    # USR function this SDIBAS version doesn't have, and never turns the
    # screen on, so it draws nothing - on real hardware too).
    "SDIBAS":  cdos_case([("B:\r", r"B\.", 10),
                          ("SDIBAS\r", r">>", 60),
                          ('ENTER "SDIDEMO.ASC"\r', r">>", 30),
                          ("RUN\r", r"\n>>", 120)], settle=3),
}

IMSAI_BASE = """ROM       = ../rom/memon80.hex
CPU_SPEED = 4
FIF_DISKMAP = ../disks/FIF/diskmap.json
FIF       = internal
SIO2      = on
[SIO2]
CHA       = cmd
"""
IMSAI_BOOT = [("GO F800\r", r">", 10), ("BO\r", r"A>", 30)]



def edges(colour, right=None):
    """The /BX calibration box: every pixel of its outline has this
    colour (the 12K box lost its sides before the origin fix). The box
    runs from (0,0) to (right, bottom); right defaults to the picture's
    last column."""
    def check(w, h, rgb):
        r = w - 1 if right is None else right
        bad = [(x, y) for y in range(h) for x in range(r + 1)
               if (x in (0, r) or y in (0, h - 1))
               and rgb[(y * w + x) * 3: (y * w + x) * 3 + 3] != colour]
        return (f"{len(bad)} edge pixels not {colour.hex()}, first {bad[:4]}"
                if bad else None)
    return check


# Our 12K SDI Tetris (disk B:) with its /BX calibration box. The game is
# live (pieces fall), so the check is the box, not a stored picture.
CASES["TETRIS12K"] = {
    "profile": IMSAI_BASE,
    "steps": IMSAI_BOOT + [("B:\r", r"B>", 10),
                           ("TETRIS /BX\r", r"Press any key", 30),
                           (" ", r"", 5)],
    "settle": 3,
    "size": (184, 121),
    "check": edges(b"\xff\xff\xff"),             # white
}

# The 48KTP SDI Tetris (378 x 241, sister repo SDI-48KTP-Tetris), run as
# B:TET48.COM. Its /BX box is grey (slot 7 = R8 G8 B8) and ends at the
# layout's EDGEX = 374, not the picture's last column 377.
CASES["TETRIS48"] = {
    "profile": "SDI_48KTP = 2\n" + IMSAI_BASE,
    "disk": {os.path.join(REPO, "..", "SDI-48KTP-Tetris", "TETRIS.COM"):
             os.path.join("FIF", "SDI-Tetris.unpacked", "0", "TET48.COM")},
    "steps": IMSAI_BOOT + [("B:\r", r"B>", 10),
                           ("TET48 /BX\r", r"Press any key", 30),
                           (" ", r"", 5)],
    "settle": 3,
    "size": (378, 241),
    "check": edges(bytes((136, 136, 136)), right=374),
}

# SDIMAND (disk D:): the full Mandelbrot set, 378 x 241, 16 colours, on
# the APU and a 48KTP page. Unthrottled; it stops at its zoom/ESC pause.
CASES["SDIMAND"] = {
    "profile": "APU = on\nSDI_48KTP = 2\n"
               + IMSAI_BASE.replace("CPU_SPEED = 4", "CPU_SPEED = 0"),
    "steps": IMSAI_BOOT + [("D:\r", r"D>", 10),
                           ("SDIMAND\r", r"ESC = exit", 600)],
    "settle": 2,
}

# PXSHOW (Demos/SDI-PXS) on the imsai-sdi profile's hard disk I:
# (hd-SDI.unpacked, made by Demos/SDI-PXS/make_disks.py).
HD_SDI = os.path.join(REPO, "dist", "Disks", "FIF", "hd-SDI.unpacked", "0")
IMSAI_SDI = ("SDI_48KTP = 2\n"
             + IMSAI_BASE.replace("diskmap.json", "diskmap-sdi.json"))


def is_pxs(name, user=0):
    """The picture must be exactly what pxs.py draws for NAME.PXS in HD_SDI."""
    def check(w, h, rgb):
        import pxs
        path = os.path.join(os.path.dirname(HD_SDI), str(user), name + ".PXS")
        want = pxs.render(pxs.decode(open(path, "rb").read()))
        if (w, h) != want[:2]:
            return f"picture is {w}x{h}, want {want[0]}x{want[1]}"
        bad = sum(1 for i in range(0, len(rgb), 3) if rgb[i:i + 3] != want[2][i:i + 3])
        return f"{bad} pixels differ from {name}.PXS" if bad else None
    return check


# PXSHOW NORMAN must leave the same picture as Cromemco's PIXLOAD does
# (the NORMAN case above): "same" compares with that case's stored digest.
CASES["PXNORMAN"] = {
    "profile": IMSAI_SDI,
    "steps": IMSAI_BOOT + [("I:\r", r"I>", 10),
                           ("PXSHOW NORMAN\r", r"shown on page 0[\s\S]*I>", 120)],
    "settle": 2,
    "same": "NORMAN",
}
# One of our own pictures, drawn by pictures/makepics.py, through pxsconv.
CASES["PXXMAS"] = {
    "profile": IMSAI_SDI,
    "steps": IMSAI_BOOT + [("I:\r", r"I>", 10),
                           ("PXSHOW XMASTREE\r", r"shown on page 0[\s\S]*I>", 120)],
    "settle": 2,
    "check": is_pxs("XMASTREE"),
}
# The slide show's two-page flip: NORMAN on page 0, GULFBOWL loaded
# ahead into page 1, SPACE shows it. Captured on GULFBOWL (page 1).
CASES["PXSLIDES"] = {
    "profile": IMSAI_SDI,
    "steps": IMSAI_BOOT + [("I:\r", r"I>", 10),
                           ("PXSHOW CROMEMCO.LST\r", r"1/4  NORMAN\.PXS", 120),
                           (None, r"", 15),
                           (" ", r"2/4  GULFBOWL\.PXS", 30)],
    "settle": 2,
    "check": is_pxs("GULFBOWL"),
}
# The Christmas cards (pictures/makexmas.py, photos through pxsconv):
# XMAS.LST (user 15) and its second card, after a flip.
CASES["PXCARDS"] = {
    "profile": IMSAI_SDI,
    "steps": IMSAI_BOOT + [("I:\r", r"I>", 10), ("USER 15\r", r"I15>", 10),
                           ("PXSHOW XMAS.LST\r", r"1/52  XMAS01\.PXS", 120),
                           (None, r"", 20),
                           (" ", r"2/52  XMAS02\.PXS", 30)],
    "settle": 2,
    "check": is_pxs("XMAS02", user=15),
}

# The bare-metal rigs (tests\sdi\<name>.py -> Intel HEX run from ROM=),
# one per SDI mode. Each draws its picture and spins.
for _rig, _extra in (("sdibars", ""), ("sdi12k", ""), ("sdihires", ""),
                     ("sdifill", ""), ("sdidual", ""), ("sdiwin", ""),
                     ("sdi48ktp", "SDI_48KTP = 2\n")):
    CASES[_rig] = {"rig": _rig, "settle": 3,
                   "profile": f"ROM = ../rom/{_rig}.hex\nAUTOSTART = 0100\n"
                              + _extra,
                   "steps": []}
# sdi48ktp also checks itself: 2000h = A5 when video RAM and main memory
# kept apart (read while a 48KTP page is in: the low 16K stays main).
CASES["sdi48ktp"]["memory"] = (0x2000, 0xA5)


def png(path, w, h, rgb):
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(t, c):
        return (struct.pack(">I", len(c)) + t + c
                + struct.pack(">I", zlib.crc32(t + c)))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n"
                + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def read_bmp(path):
    """24-bit bottom-up BMP as written by sdi-display --dump -> w, h, RGB."""
    d = open(path, "rb").read()
    off, w, h = struct.unpack_from("<I", d, 10)[0], *struct.unpack_from("<ii", d, 18)
    rowb = (w * 3 + 3) & ~3
    rgb = bytearray()
    for y in range(h - 1, -1, -1):
        row = d[off + y * rowb: off + y * rowb + w * 3]
        for x in range(w):
            b, g, r = row[x * 3: x * 3 + 3]
            rgb += bytes((r, g, b))
    return w, h, bytes(rgb)


def run_case(name, case):
    for src in case.get("disk", {}):
        if not os.path.exists(src):
            return "SKIP", f"needs {src}"
    for src, dst in case.get("disk", {}).items():
        dst = os.path.join(bs.RT, "disks", dst)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy2(src, dst)                  # fresh copy: demos may write
    if case.get("rig"):
        rig = case["rig"]
        subprocess.run([sys.executable, os.path.join(HERE, rig + ".py"),
                        os.path.join(bs.RT, "rom", rig + ".hex")],
                       check=True, stdout=subprocess.DEVNULL)
    prof = "_t_sdipic_" + name
    with open(os.path.join(bs.RT, "profiles", prof + ".cnf"), "w") as f:
        # SDI lines first: a profile may end inside a [card] section
        f.write("SDI = on\nSDI_HOST = 127.0.0.1\n"
                f"SDI_PORT_TCP = {SDI_PORT}\n" + case["profile"])
    os.makedirs(OUT, exist_ok=True)
    bmp = os.path.join(OUT, name + ".bmp")
    if os.path.exists(bmp):
        os.remove(bmp)
    env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen")
    disp = subprocess.Popen([SDI_EXE, "--dump", bmp, str(SDI_PORT)], env=env,
                            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    time.sleep(1.0)                             # listening before cpmemu dials
    emu = subprocess.Popen([bs.EXE, "--profile", prof, "--no-autostart"],
                           cwd=bs.RT, stdin=subprocess.DEVNULL,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    c = bs.Ctl()
    why = None
    try:
        if not c.connect(time.time() + 15):
            why = "no control port"
        elif case["steps"]:
            c.rpc("events.subscribe", {"topics": ["console.output"]})
            for send, expect, tmo in case["steps"]:
                if send is None:                # just wait (tmo seconds)
                    time.sleep(tmo)
                    continue
                m = c.mark()
                time.sleep(0.3)
                c.send(send)
                if not c.wait_for(expect, m, tmo):
                    why = f"no {expect!r} after {send!r}"
                    break
        if not why:
            time.sleep(case.get("settle", 1))
            if case.get("memory"):
                addr, want = case["memory"]
                r = c.rpc("memory.read", {"addr": addr, "len": 1})
                got = r["bytes"]
                got = bytes.fromhex(got)[0] if isinstance(got, str) else got[0]
                if got != want:
                    why = f"memory {addr:04X} = {got:02X}, want {want:02X}"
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
    if why:
        return "FAIL", why
    if not os.path.exists(bmp):
        return "FAIL", "sdi-display wrote no picture"
    w, h, rgb = read_bmp(bmp)
    png(os.path.join(OUT, name + ".png"), w, h, rgb)
    if case.get("size") and (w, h) != case["size"]:
        return "FAIL", f"picture is {w}x{h}, want {case['size']}"
    if case.get("check"):
        err = case["check"](w, h, rgb)
        return ("FAIL", err) if err else ("CHECKED", f"{w}x{h}")
    digest = hashlib.sha256(struct.pack("<II", w, h) + rgb).hexdigest()
    return "OK", (w, h, digest)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    update = "--update" in sys.argv
    names = args or list(CASES)
    refs = json.load(open(REF)) if os.path.exists(REF) else {}
    bs.stage_runtime()
    failed = 0
    for name in names:
        st, info = run_case(name, CASES[name])
        if st == "OK":
            w, h, digest = info
            same = CASES[name].get("same")
            want = refs.get(same or name)
            if same:                            # never stored for itself
                st, info = (("PASS", f"{w}x{h}, the same as {same}")
                            if want == digest else
                            ("FAIL", f"picture differs from {same}: see out\\{name}.png"))
                failed += st == "FAIL"
                print(f"[sdipic] {name:10s} {st}  {info}")
                continue
            if update:
                refs[name] = digest
                st, info = "STORED", f"{w}x{h} {digest[:16]}"
            elif want is None:
                st, info = "NEW", f"{w}x{h} no stored picture (--update)"
                failed += 1
            elif want == digest:
                st, info = "PASS", f"{w}x{h}"
            else:
                st, info = "FAIL", f"picture differs: see out\\{name}.png"
                failed += 1
        elif st == "FAIL":
            failed += 1
        elif st == "CHECKED":
            st = "PASS"
        print(f"[sdipic] {name:10s} {st}  {info}")
    if update:
        with open(REF, "w") as f:
            json.dump(refs, f, indent=2, sort_keys=True)
            f.write("\n")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
