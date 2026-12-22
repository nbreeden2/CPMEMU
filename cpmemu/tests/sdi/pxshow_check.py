"""Check PXSHOW.COM (Demos/SDI-PXS, PXS_TOOLS.md step 3) in cpmemu.

    python pxshow_check.py [path/to/PXSHOW.COM]

PXSHOW shows a .PXS picture under CP/M. After each run an emulator
snapshot gives the SDI's two 48KTP pages, Colour Map and 82h/83h,
which must be what pxs.py says the file holds. Three sessions:

  IMSAI CP/M 2.2 (FIF disks, two 48KTP boards, 4 MHz): Cromemco's four
    pictures, pxs.py's synthetic ones (noise, bit mode, short runs),
    /1 /G /K /Q, and the errors (missing file, cut-short file, not a
    PXS, bad name, no name) - CP/M must carry on after each.
  IMSAI CP/M with one 48KTP board: /1 must refuse (no page 1) rather
    than decode over CP/M; page 0 still works.
  CDOS 2.58 (Cromemco's disks, drive C made here): PXSHOW runs under
    CDOS too. Skipped without the local CDOS disks.

PXSHOW.COM comes from Demos/SDI-PXS/build.bat (CPMEMUTK); skipped if
it isn't built.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "boot"))
import pxs                                                  # noqa: E402
import pxs_check                                            # noqa: E402
import sdipic as sp                                         # noqa: E402

bs = sp.bs
REPO = sp.REPO
COM = os.path.join(REPO, "Demos", "SDI-PXS", "PXSHOW.COM")
FAILS = []
PAGE = pxs.PAGE


def check(cond, what):
    print(("  ok    " if cond else "  FAIL  ") + what)
    if not cond:
        FAILS.append(what)


def card(snapdir):
    d = open(os.path.join(snapdir, "card-Cromemco SDI.bin"), "rb").read()
    # v2: version(2) 82h 83h R[16] G[16] B[16] pages-flag page0 page1
    st = {"c82": d[2], "c83": d[3],
          "cm": list(zip(d[4:20], d[20:36], d[36:52])),
          "p0": bytes(PAGE), "p1": bytes(PAGE)}
    if d[52]:
        st["p0"] = d[53:53 + PAGE]
        st["p1"] = d[53 + PAGE:53 + 2 * PAGE]
    return st


class Session:
    """One cpmemu boot with the SDI on sdipic's private port."""

    def __init__(self, profile):
        self.profile = profile

    def __enter__(self):
        prof = "_t_pxshow"
        with open(os.path.join(bs.RT, "profiles", prof + ".cnf"), "w") as f:
            f.write("SDI = on\nSDI_HOST = 127.0.0.1\n"
                    f"SDI_PORT_TCP = {sp.SDI_PORT}\n" + self.profile)
        env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen")
        self.disp = subprocess.Popen([sp.SDI_EXE, str(sp.SDI_PORT)], env=env,
                                     stdin=subprocess.DEVNULL,
                                     stdout=subprocess.DEVNULL,
                                     stderr=subprocess.DEVNULL)
        time.sleep(1.0)
        self.emu = subprocess.Popen([bs.EXE, "--profile", prof, "--no-autostart"],
                                    cwd=bs.RT, stdin=subprocess.DEVNULL,
                                    stdout=subprocess.DEVNULL,
                                    stderr=subprocess.DEVNULL)
        self.c = bs.Ctl()
        self.tmp = tempfile.mkdtemp(prefix="pxshow_")
        self.n = 0
        if not self.c.connect(time.time() + 15):
            raise RuntimeError("no control port")
        self.c.rpc("events.subscribe", {"topics": ["console.output"]})
        return self

    def __exit__(self, *exc):
        try:
            self.c.rpc("emulator.shutdown", timeout=3)
        except Exception:
            pass
        for p in (self.emu, self.disp):
            try:
                p.wait(15)
            except subprocess.TimeoutExpired:
                p.kill()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def cmd(self, text, expect, timeout=120):
        """Type a command; True when `expect` (regex) shows up."""
        m = self.c.mark()
        time.sleep(0.3)
        self.c.send(text + "\r")
        return self.c.wait_for(expect, m, timeout)

    def snap(self):
        self.n += 1
        d = os.path.join(self.tmp, f"s{self.n}")
        self.c.rpc("emulator.save", {"path": d})
        return card(d)


def shown(st, page, want, pageno, cm=None):
    """The SDI shows `want` (a 48K page) from page `pageno`."""
    why = []
    got = st["p1" if pageno else "p0"]
    if got != page:
        why.append(f"{sum(1 for a, b in zip(got, page) if a != b)} page bytes differ")
    if st["cm"] != (cm or pxs.colour_map(page)):
        why.append("Colour Map differs")
    w82, w83 = page[pxs.P82], (page[pxs.P83] & 0xFD) | (pageno << 1)
    if (st["c82"], st["c83"]) != (w82, w83):
        why.append(f"82h/83h {st['c82']:02X}/{st['c83']:02X}, want {w82:02X}/{w83:02X}")
    return why


def pictures():
    """name -> pxs bytes: Cromemco's (if present) and pxs.py's own."""
    pics = {}
    gdisk = os.path.join(sp.CDOS_DISKS, sp.CDOS_B)
    if os.path.exists(gdisk):
        img = open(gdisk, "rb").read()
        for n in ("NORMAN", "GULFBOWL", "LANDSCAP", "ZOM11"):
            pics[n] = pxs_check.read_file(img, n + ".PXS")
    syn = pxs_check.synthetic()
    pics["NOISE"] = pxs.encode(syn["NOISE"])         # literal escapes
    pics["BITS"] = pxs.encode(syn["BITS"])           # bit mode
    pics["BARS4"] = pxs.encode(syn["BARS"], run_bits=4)   # split runs
    pics["GRAD"] = pxs.encode(syn["GRAD"])
    return pics


def bad_files(pics):
    big = pics.get("GULFBOWL") or pics["NOISE"]
    bad = {"CUT.PXS": big[:10 * 128],                  # ends mid-picture
           "ALG2.PXS": b"\x02" + big[1:7 * 128],        # not algorithm 3
           "TINY.PXS": big[:3 * 128]}                   # shorter than a header
    return bad


def run_all(s, pics, prompt, drive=""):
    """The common checks, at a prompt like B> or C. ."""
    last = None
    for name, data in pics.items():
        t0 = time.time()
        ok = s.cmd(f"{drive}PXSHOW {name}", rf"{name}\.PXS: shown on page 0[\s\S]*{prompt}")
        secs = time.time() - t0
        if not ok:
            check(False, f"PXSHOW {name}: no 'shown on page 0'")
            continue
        page = pxs.decode(data)
        why = shown(s.snap(), page, page, 0)
        check(not why, f"PXSHOW {name} ({len(data)} bytes, {secs:.1f} s)"
              + (": " + "; ".join(why) if why else ""))
        last = page

    n = next(iter(pics))
    page = pxs.decode(pics[n])
    if s.cmd(f"{drive}PXSHOW {n} /1", rf"shown on page 1[\s\S]*{prompt}"):
        st = s.snap()
        why = shown(st, page, page, 1)
        if st["p0"] != last:
            why.append("page 0 changed")
        check(not why, f"PXSHOW {n} /1: page 1, 83h PI set" + (": " + "; ".join(why) if why else ""))
    else:
        check(False, f"PXSHOW {n} /1: no 'shown on page 1'")

    grey = [(i, i, i) for i in range(16)]
    n2 = list(pics)[1]
    page2 = pxs.decode(pics[n2])
    if s.cmd(f"{drive}PXSHOW {n2} /G", prompt):
        why = shown(s.snap(), page2, page2, 0, cm=grey)
        check(not why, f"PXSHOW {n2} /G: grey Colour Map" + (": " + "; ".join(why) if why else ""))
    n3 = list(pics)[2]
    page3 = pxs.decode(pics[n3])
    if s.cmd(f"{drive}PXSHOW {n3}/K/Q", prompt):
        st = s.snap()
        why = shown(st, page3, page3, 0, cm=grey)
        check(not why, f"PXSHOW {n3}/K/Q: Colour Map kept (no space before options)"
              + (": " + "; ".join(why) if why else ""))

    for cmdline, expect, what in (
            (f"{drive}PXSHOW MISSING", r"MISSING\.PXS: file not found", "missing file"),
            (f"{drive}PXSHOW CUT", r"ends inside the picture", "file cut short"),
            (f"{drive}PXSHOW ALG2", r"unknown algorithm", "not algorithm 3"),
            (f"{drive}PXSHOW TINY", r"too short", "shorter than a header"),
            (f"{drive}PXSHOW TOOLONGNAME", r"not a file name", "a 9-letter name"),
            (f"{drive}PXSHOW *.PXS", r"not a file name", "a wildcard"),
            (f"{drive}PXSHOW NORMAN /X", r"Usage:", "unknown option"),
            (f"{drive}PXSHOW", r"Usage:", "no name")):
        ok = s.cmd(cmdline, expect + rf"[\s\S]*{prompt}")
        # CP/M (or CDOS) must still be there: the page was switched out
        ok = ok and s.cmd("DIR", prompt, 30)
        check(ok, f"{what}: says so, and the system carries on")


def imsai(pics, two_boards=True):
    fif = os.path.join(bs.RT, "disks", "FIF")
    disk = os.path.join(fif, "_t_pxshow.unpacked")
    shutil.rmtree(disk, ignore_errors=True)
    os.makedirs(os.path.join(disk, "0"))
    shutil.copy2(COM, os.path.join(disk, "0", "PXSHOW.COM"))
    for n, d in list(pics.items()) + list(bad_files(pics).items()):
        fn = n if "." in n else n + ".PXS"
        open(os.path.join(disk, "0", fn), "wb").write(d)
    with open(os.path.join(fif, "_t_pxshow.json"), "w") as f:
        f.write('{ "A": "qpm22d01.unpacked", "B": "_t_pxshow.unpacked" }\n')
    prof = sp.IMSAI_BASE.replace("diskmap.json", "_t_pxshow.json")
    prof = f"SDI_48KTP = {2 if two_boards else 1}\n" + prof
    with Session(prof) as s:
        for send, expect, tmo in sp.IMSAI_BOOT + [("B:\r", r"B>", 10)]:
            if not s.cmd(send.rstrip("\r"), expect, tmo):
                check(False, f"IMSAI CP/M: no {expect!r} after {send!r}")
                return
        if two_boards:
            run_all(s, pics, r"B>")
        else:
            ok = s.cmd("PXSHOW NORMAN /1" if "NORMAN" in pics else "PXSHOW GRAD /1",
                       r"no 48KTP page 1[\s\S]*B>") and s.cmd("DIR", r"B>", 30)
            check(ok, "one board: /1 refuses (no page 1), CP/M carries on")
            n = "GRAD"
            page = pxs.decode(pics[n])
            if s.cmd(f"PXSHOW {n}", r"shown on page 0[\s\S]*B>"):
                why = shown(s.snap(), page, page, 0)
                check(not why, "one board: page 0 still works" + (": " + "; ".join(why) if why else ""))
            else:
                check(False, "one board: page 0 still works")
    shutil.rmtree(disk, ignore_errors=True)


def cdos(pics):
    disks = {d: os.path.join(sp.CDOS_DISKS, d) for d in (sp.CDOS_A, sp.CDOS_B)}
    ddir = os.path.join(bs.RT, "disks", "CFDC")
    os.makedirs(ddir, exist_ok=True)
    for d, src in disks.items():
        shutil.copy2(src, os.path.join(ddir, d))
    files = {"PXSHOW.COM": open(COM, "rb").read()}
    files.update({n + ".PXS": d for n, d in pics.items()})
    files.update(bad_files(pics))
    cdisk = "_t_pxshow_c.dsk"
    open(os.path.join(ddir, cdisk), "wb").write(pxs_check.make_disk(files))
    prof = (sp.CDOS_BASE + f"CFDC_DRIVE_A = {sp.CDOS_A}\nCFDC_DRIVE_B = {sp.CDOS_B}\n"
            f"CFDC_DRIVE_C = {cdisk}\nSDI_48KTP = 2\n")
    with Session(prof) as s:
        if not (s.cmd("GO C000", r"A\.", 60) and s.cmd("C:", r"C\.", 10)):
            check(False, "CDOS: no C. prompt")
            return
        run_all(s, pics, r"C\.")


def main():
    global COM
    if len(sys.argv) > 1:
        COM = sys.argv[1]
    if not os.path.exists(COM):
        print(f"SKIP: {COM} not built (Demos\\SDI-PXS\\build.bat)")
        return 0
    bs.stage_runtime()
    pics = pictures()
    print("IMSAI CP/M 2.2, two 48KTP boards:")
    imsai(pics)
    print("IMSAI CP/M 2.2, one 48KTP board:")
    imsai(pics, two_boards=False)
    if os.path.exists(os.path.join(sp.CDOS_DISKS, sp.CDOS_A)):
        print("CDOS 2.58:")
        cdos(pics)
    else:
        print("CDOS 2.58: SKIP (CDOS disks missing)")
    print("PASS" if not FAILS else f"FAIL ({len(FAILS)})")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
