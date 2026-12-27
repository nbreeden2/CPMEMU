"""vio_picture.py - what vio-display draws for the IMSAI VIO card.

Each case runs cpmemu (VIO on, MPU-A boot ROM) streaming to vio-display at
a private port; vio-display uses SDL's offscreen video driver, so no window
appears. A small program calls the VIO firmware (INIT, then CHAROUT for some
text), the test pokes screen RAM and the command byte, reads screen RAM back,
then quits cpmemu. vio-display exits when cpmemu goes and writes the picture
it was showing (--dump, 560 x 240 BMP). The test draws the same RAM with its
own copy of the rules (vio_charset.h, VIO_CARD.md section 2) and compares
every dot.

    python tests\\vio\\vio_picture.py

Exit 0 = every case matches. Uses control port 13860 and display port
13858, so a cpmemu you have open is not touched. Dev-only, not shipped.
"""
import os
import re
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "boot"))
import boot_smoke as bs                                   # noqa: E402

REPO = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
VIO_EXE = os.path.join(REPO, "vio-display", "build",
                       "vio-display" + (".exe" if os.name == "nt" else ""))
CHARSET_H = os.path.join(REPO, "vio-display", "src", "vio_charset.h")
CTRL_PORT = 13860
DISP_PORT = 13858
OUT = os.path.join(HERE, "out")

FG, BG, BLANK = (255, 255, 255), (48, 48, 48), (0, 0, 0)   # vio-display "white"


def load_charset():
    rows = re.findall(r"\{ (0x[0-9A-F]{2}(?:, 0x[0-9A-F]{2}){9}) \}",
                      open(CHARSET_H).read())
    assert len(rows) == 256, len(rows)
    return [[int(v, 16) for v in r.split(", ")] for r in rows]


CS = load_charset()


def model(ram, latch):
    """The 560 x 240 picture as rows of (r, g, b)."""
    mode = (latch >> 2) & 3
    if mode == 0:
        return [[BLANK] * 560 for _ in range(240)]
    w40, l12, vidrev = latch & 1, (latch >> 1) & 1, (latch >> 4) & 1
    cols, rows = (40 if w40 else 80), (12 if l12 else 24)
    dw, dh = (2 if w40 else 1), (2 if l12 else 1)
    pic = [[None] * 560 for _ in range(240)]
    for r in range(rows):
        for c in range(cols):
            code = ram[r * cols + c]
            if mode == 1:
                glyph, rev = 0x80 | (code & 0x7F), code >> 7
            elif mode == 2:
                glyph, rev = code & 0x7F, code >> 7
            else:
                glyph, rev = code, 0
            rev ^= vidrev
            for gy in range(10):
                bits = CS[glyph][gy]
                for gx in range(7):
                    lit = ((bits >> (6 - gx)) & 1) ^ rev
                    for yy in range(dh):
                        for xx in range(dw):
                            pic[(r * 10 + gy) * dh + yy][(c * 7 + gx) * dw + xx] = \
                                FG if lit else BG
    return pic


def read_bmp(path):
    d = open(path, "rb").read()
    off, w, h = struct.unpack_from("<I", d, 10)[0], *struct.unpack_from("<ii", d, 18)
    rowb = (w * 3 + 3) & ~3
    pic = []
    for y in range(h):
        base = off + (h - 1 - y) * rowb
        pic.append([(d[base + x*3 + 2], d[base + x*3 + 1], d[base + x*3])
                    for x in range(w)])
    return w, h, pic


MSG = b"HELLO VIO\r\nIMSAI 8080\x00"
PROG = bytes([0x31, 0x00, 0x01, 0xCD, 0x00, 0xF8, 0x21, 0x16, 0x01,
              0x7E, 0xB7, 0xCA, 0x15, 0x01, 0xCD, 0x03, 0xF8, 0x23,
              0xC3, 0x09, 0x01, 0xC3, 0x15, 0x01]) + MSG

# name: (pokes after the program ran [(addr, bytes)], latch written last or None)
CASES = {
    # firmware text, 80x24 lower 128; a reversed 'H' (C8) in row 2
    "text80":    ([(0xF000 + 160, b"\xC8\x41")], None),
    # 40 columns, all 256 characters, whole screen reverse
    "w40rev256": ([(0xF000 + 80, bytes(range(0x80, 0xA0)))], 0x1D),
    # 12 lines, upper 128 (block graphics), bit 7 reverses
    "l12upper":  ([(0xF000 + 80, bytes([0x01, 0x02, 0x83, 0x7F]))], 0x06),
    # screen blank
    "blank":     ([], 0x00),
}


def write_profile():
    path = os.path.join(bs.RT, "profiles", "_t_viopic.cnf")
    with open(path, "w", newline="\r\n") as f:
        f.write(f"ROM = ../rom/mpu-a-rom.hex\nCONTROL_PORT = {CTRL_PORT}\n"
                f"VIO = on\nVIO_HOST = 127.0.0.1\nVIO_PORT_TCP = {DISP_PORT}\n"
                "SIO2 = on\n[SIO2]\nCHA = cmd\n")
    return path


def run_case(name, pokes, latch):
    dump = os.path.join(OUT, f"vio_{name}.bmp")
    if os.path.exists(dump):
        os.remove(dump)
    env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen")
    disp = subprocess.Popen([VIO_EXE, str(DISP_PORT), "--dump", dump], env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 7                        # minimized, no focus
    emu = subprocess.Popen([bs.EXE, "--profile", "_t_viopic", "--no-autostart"],
                           cwd=bs.RT, creationflags=subprocess.CREATE_NEW_CONSOLE,
                           startupinfo=si)
    bs.PORT = CTRL_PORT
    c = bs.Ctl()
    ram = None
    try:
        if not c.connect(time.time() + 15):
            return "control port never opened"
        c.rpc("events.subscribe", {"topics": ["console.output", "monitor.output"]})
        time.sleep(0.5)
        c.rpc("memory.write", {"addr": 0x0100, "bytes": PROG.hex()})
        c.send("GO 0100\r")
        time.sleep(1.0)
        c.rpc("monitor.break")
        time.sleep(0.3)
        for addr, data in pokes:
            c.rpc("memory.write", {"addr": addr, "bytes": data.hex()})
        if latch is not None:
            c.rpc("memory.write", {"addr": 0xF7FF, "bytes": f"{latch:02x}"})
        else:
            latch = 0x08                      # what the firmware's INIT set
        time.sleep(1.5)                       # > the card's full-compare interval
        ram = bytes.fromhex(c.rpc("memory.read", {"addr": 0xF000, "len": 2048})["bytes"])
        c.send("QUIT\r")
    finally:
        try:
            emu.wait(10)
        except subprocess.TimeoutExpired:
            emu.kill()
        try:
            disp.wait(10)
        except subprocess.TimeoutExpired:
            disp.kill()
            return "vio-display did not exit when cpmemu quit"
    if not os.path.exists(dump):
        return "vio-display wrote no picture"
    w, h, got = read_bmp(dump)
    if (w, h) != (560, 240):
        return f"picture is {w}x{h}, want 560x240"
    want = model(ram, latch & 0x1F)
    bad = [(x, y) for y in range(240) for x in range(560) if got[y][x] != want[y][x]]
    if bad:
        x, y = bad[0]
        return (f"{len(bad)} dots differ; first at ({x},{y}): got {got[y][x]}, "
                f"want {want[y][x]}")
    return None


def main():
    if not os.path.exists(VIO_EXE):
        print("vio-display not built: run vio-display\\build.bat")
        return 1
    bs.stage_runtime()
    os.makedirs(OUT, exist_ok=True)
    prof = write_profile()
    fails = 0
    try:
        for name, (pokes, latch) in CASES.items():
            err = run_case(name, pokes, latch)
            print(f"[vio] {name:10s} {'PASS' if not err else 'FAIL  ' + err}")
            fails += bool(err)
    finally:
        os.remove(prof)
    print(f"[vio] {len(CASES) - fails} passed, {fails} failed; pictures in {OUT}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
