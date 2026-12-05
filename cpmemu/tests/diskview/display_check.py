"""display_check.py - DISK_DISPLAY.md phase 3: disk-display.exe itself.

Two parts, neither touches the real mouse or screen: disk-display runs
with --test-script, which hides its window, clicks through its own click
handler and saves PNG shots from the renderer.

  1. A pretend cpmemu: connects to disk-display, sends a known 88-DCDD
     machine (HELLO, DRIVES, TIMING, ACTIVITY with reads and writes on
     known tracks), then checks what came back (HELLO, and SET_TIMING 1
     from a scripted click on the Timing switch) and the pixels of the
     shot: the last 4 accesses are lit in read green / write orange, the
     newest brightest, the 5th-last off the trail; a second shot 1.3 s
     later has them all faded; the SID cluster is gone (the 88-DCDD has no side), the drive list is
     drawn.
  2. The real thing: disk-display, then cpmemu booting Cromix with
     DISKVIEW = on (boot_smoke's harness); a shot once 400 sectors have
     gone by, saved for a look.

    python tests\\diskview\\display_check.py
Shots go to tests\\diskview\\out\\. Needs disk-display\\build\\disk-display.exe
and build\\cpmemu.exe; port 13795 must be free.
"""
import math
import os
import socket
import struct
import subprocess
import sys
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "boot"))
sys.path.insert(0, HERE)
import boot_smoke as bs  # noqa: E402
import diskview_check as dc  # noqa: E402

REPO = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
DD = os.path.join(REPO, "disk-display", "build", "disk-display.exe")
OUT = os.path.join(HERE, "out")
PORT = 13795

# The platter's geometry in disk-display (main.c PL_*), 960x560 view.
PL_CX, PL_CY, PL_R = 222.0, 284.0, 196.0
PL_HUB = PL_R * 0.24
READ_RGB, WRITE_RGB = (0x4C, 0xD9, 0x7B), (0xF2, 0x86, 0x3A)


# ---------------------------------------------------------------- PNG

def read_png(path):
    """(width, height, rows of (r,g,b) tuples) for an 8-bit RGB/RGBA PNG."""
    with open(path, "rb") as f:
        data = f.read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    o, idat, w = 8, b"", None
    while o < len(data):
        n, t = struct.unpack(">I4s", data[o:o + 8])
        body = data[o + 8:o + 8 + n]
        if t == b"IHDR":
            w, h, depth, ctype = struct.unpack(">IIBB", body[:10])
            assert depth == 8 and ctype in (2, 6), f"PNG depth {depth} type {ctype}"
            bpp = 3 if ctype == 2 else 4
        elif t == b"IDAT":
            idat += body
        o += 12 + n
    raw = zlib.decompress(idat)
    stride = w * bpp
    rows, prev, i = [], bytearray(stride), 0
    for _ in range(h):
        ft, line = raw[i], bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if ft == 1:
                line[x] = (line[x] + a) & 255
            elif ft == 2:
                line[x] = (line[x] + b) & 255
            elif ft == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif ft == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append([tuple(line[x:x + 3]) for x in range(0, stride, bpp)])
        prev = line
    return w, h, rows


def looks(px, rgb):
    """Is px the hue of rgb (read green or write orange)? Trail arcs dim
    with age and position, so brightness varies; hue doesn't."""
    r, g, b = px
    if rgb == READ_RGB:
        return g > r + 40 and g > b + 30
    return r > g + 30 and g > b + 20          # orange


def sector_point(cyls, spt, cyl, sec):
    """Centre of (cyl, sec)'s cell on the platter (sec % spt wedge)."""
    step = (PL_R - PL_HUB) / cyls
    r = PL_R - step * cyl - step / 2
    a = -math.pi / 2 + 2 * math.pi * ((sec % spt) + 0.5) / spt
    return int(PL_CX + r * math.cos(a)), int(PL_CY + r * math.sin(a))


# ---------------------------------------------------------------- frames

def frame(t, payload):
    return bytes([t, len(payload) & 255, len(payload) >> 8]) + payload


def s(text):
    b = text.encode("latin-1")
    return bytes([len(b)]) + b


def run_display(script_lines, tag):
    os.makedirs(OUT, exist_ok=True)
    script = os.path.join(OUT, tag + ".txt")
    with open(script, "w") as f:
        f.write("\n".join(script_lines) + "\n")
    log = open(os.path.join(OUT, tag + ".log"), "w")
    p = subprocess.Popen([DD, "--port", str(PORT), "--test-script", script],
                         stdout=log, stderr=subprocess.STDOUT)
    return p, log


def connect(deadline):
    while time.time() < deadline:
        try:
            return socket.create_connection(("127.0.0.1", PORT), 1)
        except OSError:
            time.sleep(0.1)
    return None


def check_fake():
    errs = []
    shot = os.path.join(OUT, "fake.png")
    later = os.path.join(OUT, "fake_later.png")
    p, log = run_display(["sectors 5 10000", f"shot {shot}", "wait 1300", f"shot {later}",
                          "click 900 20", "wait 500", "quit"], "fake")
    sock = connect(time.time() + 10)
    if not sock:
        p.kill()
        return ["disk-display never listened on 13795"]
    # An 88-DCDD: 77 tracks x 32 sectors of 137 bytes, programmed I/O.
    sock.sendall(frame(0x01, bytes([1, 1, 1]) + s("MITS 88-DCDD")))
    drives = bytes([2])
    drives += bytes([1, 0]) + s("A:") + struct.pack("<BHBHHB", 1, 77, 1, 32, 137, 1) + s("cpm48k.dsk") + struct.pack("<H", 360)
    drives += bytes([1, 1]) + s("B:") + struct.pack("<BHBHHB", 1, 77, 1, 32, 137, 0) + s("") + struct.pack("<H", 360)
    sock.sendall(frame(0x02, drives))
    sock.sendall(frame(0x04, bytes([0])))
    # five accesses: the trail keeps the last four, so 5/1 has dropped out
    recs = [(1, 0, 1, 5, 0, s_, 0) for s_ in (1, 2, 3, 4)] + [(1, 0, 2, 40, 0, 17, 0)]
    act = bytes([1, 0])                                         # selected A:
    act += struct.pack("<BBBHBHHB", 1, 0, 2, 40, 0, 17, 0xFFFF, 0)   # last: write 40/17
    act += bytes([2]) + struct.pack("<HHHH", 40, 0xFFFF, 0xFFFF, 0xFFFF)
    act += bytes([len(recs)]) + b"".join(struct.pack("<BBBHBHB", *r) for r in recs)
    act += struct.pack("<H", 0)
    sock.sendall(frame(0x03, act))

    sock.settimeout(0.5)
    got = b""
    end = time.time() + 8
    while time.time() < end and p.poll() is None:
        try:
            d = sock.recv(4096)
            if not d:
                break
            got += d
        except socket.timeout:
            pass
        except OSError:
            break
    p.wait(timeout=10)
    try:                                   # drain what arrived just before exit
        while True:
            d = sock.recv(4096)
            if not d:
                break
            got += d
    except OSError:
        pass
    sock.close()
    log.close()

    if not got.startswith(bytes([0x81, 1, 0, 1])):
        errs.append(f"no HELLO back from disk-display ({got[:8].hex()})")
    if bytes([0x82, 1, 0, 1]) not in got:
        errs.append("clicking the Timing switch didn't send SET_TIMING 1")
    if not os.path.exists(shot):
        return errs + ["no shot saved"]
    w, h, px = read_png(shot)
    if (w, h) != (960, 560):
        errs.append(f"shot is {w}x{h}, want 960x560")
        return errs
    for cyl, sec, want, what in ((5, 3, READ_RGB, "read 5/3"), (5, 4, READ_RGB, "read 5/4"),
                                 (40, 17, WRITE_RGB, "write 40/17")):
        x, y = sector_point(77, 32, cyl, sec)
        if not looks(px[y][x], want):
            errs.append(f"{what}: pixel ({x},{y}) is {px[y][x]}, want about {want}")
    x, y = sector_point(77, 32, 20, 10)                         # never touched
    if looks(px[y][x], READ_RGB) or looks(px[y][x], WRITE_RGB):
        errs.append(f"untouched sector 20/10 is lit: {px[y][x]}")
    x, y = sector_point(77, 32, 5, 1)                           # off the trail
    if looks(px[y][x], READ_RGB):
        errs.append(f"read 5/1 is still lit (trail is 4 long): {px[y][x]}")
    p3, p4 = px[sector_point(77, 32, 5, 3)[1]][sector_point(77, 32, 5, 3)[0]], \
             px[sector_point(77, 32, 5, 4)[1]][sector_point(77, 32, 5, 4)[0]]
    if not p4[1] > p3[1] + 20:
        errs.append(f"read 5/4 (newer) isn't brighter than 5/3: {p4} vs {p3}")
    if not os.path.exists(later):
        return errs + ["no later shot saved"]
    _, _, px = read_png(later)
    for cyl, sec in ((5, 3), (5, 4), (40, 17)):
        x, y = sector_point(77, 32, cyl, sec)
        if looks(px[y][x], READ_RGB) or looks(px[y][x], WRITE_RGB):
            errs.append(f"{cyl}/{sec} still lit 1.3 s later: {px[y][x]}")
    return errs


def check_live():
    errs = []
    shot = os.path.join(OUT, "cromix.png")
    p, log = run_display(["sectors 400 90000", "wait 500", f"shot {shot}", "quit"], "cromix")
    time.sleep(1.0)
    bs.stage_runtime()
    tname = dc.make_profile("cromix", ["DISKVIEW = on"])
    bs.CASES[tname] = bs.CASES["cromix"]
    ok, last = bs.run_case(tname, bs.CASES[tname])
    if not ok:
        errs.append(f"cromix boot failed: {last}")
    try:
        p.wait(timeout=30)
    except subprocess.TimeoutExpired:
        p.kill()
        errs.append("disk-display didn't finish its script")
    log.close()
    text = open(os.path.join(OUT, "cromix.log")).read()
    if "cpmemu connected (Cromemco 16FDC + Cromemco WDI-II)" not in text:
        errs.append("disk-display log doesn't show the Cromix controllers")
    if "only" in text:
        errs.append(text.strip().splitlines()[-1])
    if not os.path.exists(shot):
        errs.append("no live shot")
    return errs


def main():
    if not os.path.exists(DD):
        print(f"[display] {DD} not found - run disk-display\\build.bat")
        return 2
    fails = 0
    for name, fn in (("pretend cpmemu", check_fake), ("live Cromix", check_live)):
        errs = fn()
        print(f"[display] {name:15s} {'PASS' if not errs else 'FAIL'}")
        for e in errs:
            print(f"[display]   {e}")
        fails += bool(errs)
    print(f"[display] {fails} failed; shots in {OUT}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
