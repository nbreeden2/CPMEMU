"""vdm_picture.py - what vdm-display draws for the ProcTech VDM-1 card.

Each case runs cpmemu (VDM on, MEMON/80) streaming to vdm-display at a
private port. vdm-display uses SDL's offscreen video driver, so no window
appears. The test fills the screen RAM with memory.write and sets the
scroll byte with MON> OU C8. It reads the RAM back, then quits cpmemu.
vdm-display exits when cpmemu goes and writes the picture it was showing
(--dump, 576 x 208 BMP, blink drawn in its on-phase). The test draws the
same RAM with its own copy of the rules (vdm_charset.h, VDM1_CARD.md
section 2) and compares every dot.

    python tests\\vdm\\vdm_picture.py

Exit 0 = every case matches. Uses control port 13861 and display port
13859, so a cpmemu you have open is not touched. Dev-only, not shipped.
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
VDM_EXE = os.path.join(REPO, "vdm-display", "build",
                       "vdm-display" + (".exe" if os.name == "nt" else ""))
CHARSET_H = os.path.join(REPO, "vdm-display", "src", "vdm_charset.h")
CTRL_PORT = 13861
DISP_PORT = 13859
OUT = os.path.join(HERE, "out")
W, H = 576, 208                                           # 64 x 9, 16 x 13

FG, BG, OFF = (255, 255, 255), (48, 48, 48), (0, 0, 0)   # vdm-display "white"


def load_charset():
    rows = re.findall(r"\{ (0x[0-9A-F]{2}(?:, 0x[0-9A-F]{2}){11}) \}",
                      open(CHARSET_H).read())
    assert len(rows) == 384, len(rows)
    rows = [[int(v, 16) for v in r.split(", ")] for r in rows]
    return [rows[i * 128:(i + 1) * 128] for i in range(3)]


CS = load_charset()
VIDEO = {"normal": 0, "reverse": 1, "off": 2}
CURSOR = {"steady": 0, "blink": 1, "off": 2}
CONTROL = {"show": 0, "show-crvt": 1, "blank-crvt": 2, "cursor-only": 3}
ROM = {"6574": 0, "6575": 1, "6576": 2}


def model(ram, port, video, cursor, control, rom):
    """The 576 x 208 picture as rows of (r, g, b)."""
    if video == "off":
        return [[OFF] * W for _ in range(H)]
    ctl = CONTROL[control]
    inv_on = cursor in ("steady", "blink")                # blink: on-phase
    f, b = port >> 4, port & 15
    lit = [[False] * W for _ in range(H)]
    vt_seen = False
    for y in range(16):
        if y < f:
            continue                                      # window shade: dark
        line = (b + y - f) % 16
        blank = vt_seen
        for x in range(64):
            byte = ram[line * 64 + x]
            code = byte & 0x7F
            is_ctrl = (code & 0x60) == 0
            show_glyph = not (ctl == 3 or (ctl == 2 and is_ctrl))
            inv = bool(byte & 0x80) and inv_on
            for sy in range(13):
                bits = CS[ROM[rom]][code][sy - 1] if (show_glyph and sy) else 0
                for sx in range(9):
                    d = sx < 7 and (bits >> (6 - sx)) & 1 == 1
                    d ^= inv
                    lit[y * 13 + sy][x * 9 + sx] = d and not blank
            if ctl != 0 and is_ctrl:                      # blank from the next cell
                if code == 0x0D:
                    blank = True
                if code == 0x0B:
                    blank = vt_seen = True
    if video == "reverse":
        return [[BG if d else FG for d in row] for row in lit]
    return [[FG if d else BG for d in row] for row in lit]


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


def screen():
    """1K of screen RAM that exercises every rule."""
    lines = []
    for i in range(16):
        lines.append(bytearray(b"LINE %02d " % i + bytes(range(0x20, 0x20 + 56))))
    lines[1][8:64] = (b"lowercase gjpqy, ;  " + bytes(range(0x60, 0x80))
                      + b" " * 4)[:56]
    lines[2][20] = 0x0D                           # CR: rest of line 2 blanked
    lines[3][8:40] = bytes(range(0x00, 0x20))     # the control characters
    lines[4][10:14] = b"\xC3\xD5\xD2\xA0"         # bit 7: 'CUR' and a block
    lines[5][8:40] = bytes(range(0x80, 0xA0))     # control chars with bit 7
    lines[9][9] = 0x8D                            # CR with bit 7 is a CR too
    lines[12][40] = 0x0B                          # VT: rest of screen blanked
    lines[14][0:4] = b"\xC8\xC9\xA0\xA0"          # bit 7 after the VT
    return b"".join(bytes(l) for l in lines)


# name: (port byte, VDM_VIDEO, VDM_CURSOR, VDM_CONTROL, VDM_CHARSET)
CASES = {
    "plain":      (0x00, "normal",  "steady", "show",        "6574"),
    "scroll":     (0x35, "normal",  "steady", "show",        "6574"),
    "wrap":       (0x0A, "normal",  "steady", "show-crvt",   "6574"),
    "showcrvt":   (0x00, "normal",  "steady", "show-crvt",   "6574"),
    "blankcrvt":  (0x00, "normal",  "steady", "blank-crvt",  "6574"),
    "cursoronly": (0x00, "normal",  "steady", "cursor-only", "6574"),
    "blink":      (0x00, "normal",  "blink",  "show",        "6574"),
    "cursoroff":  (0x00, "normal",  "off",    "show",        "6574"),
    "reverse":    (0x21, "reverse", "steady", "show-crvt",   "6574"),
    "videooff":   (0x00, "off",     "steady", "show",        "6574"),
    "rom6575":    (0x00, "normal",  "steady", "show",        "6575"),
    "rom6576":    (0x00, "normal",  "steady", "show",        "6576"),
}

PROF = "_t_vdmpic"


def write_profile(video, cursor, control, rom):
    path = os.path.join(bs.RT, "profiles", PROF + ".cnf")
    with open(path, "w", newline="\r\n") as f:
        f.write(f"ROM = ../rom/memon80.hex\nCONTROL_PORT = {CTRL_PORT}\n"
                f"VDM = on\nVDM_KBD = off\nVDM_HOST = 127.0.0.1\nVDM_PORT_TCP = {DISP_PORT}\n"
                f"VDM_VIDEO = {video}\nVDM_CURSOR = {cursor}\n"
                f"VDM_CONTROL = {control}\nVDM_CHARSET = {rom}\n"
                "SIO2 = on\n[SIO2]\nCHA = cmd\n")
    return path


def run_case(name, port, video, cursor, control, rom):
    dump = os.path.join(OUT, f"vdm_{name}.bmp")
    if os.path.exists(dump):
        os.remove(dump)
    write_profile(video, cursor, control, rom)
    env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen")
    disp = subprocess.Popen([VDM_EXE, str(DISP_PORT), "--dump", dump], env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 7                        # minimized, no focus
    emu = subprocess.Popen([bs.EXE, "--profile", PROF, "--no-autostart"],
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
        c.rpc("memory.write", {"addr": 0xCC00, "bytes": screen().hex()})
        bs.mon_cmd(c, "OU C8 %02X" % port)
        time.sleep(1.5)                       # > the card's full-resend interval
        ram = bytes.fromhex(c.rpc("memory.read", {"addr": 0xCC00, "len": 1024})["bytes"])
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
            return "vdm-display did not exit when cpmemu quit"
    if ram != screen():
        return "screen RAM did not read back as written"
    if not os.path.exists(dump):
        return "vdm-display wrote no picture"
    w, h, got = read_bmp(dump)
    if (w, h) != (W, H):
        return f"picture is {w}x{h}, want {W}x{H}"
    want = model(ram, port, video, cursor, control, rom)
    bad = [(x, y) for y in range(H) for x in range(W) if got[y][x] != want[y][x]]
    if bad:
        x, y = bad[0]
        return (f"{len(bad)} dots differ; first at ({x},{y}) = row {y // 13} "
                f"col {x // 9}: got {got[y][x]}, want {want[y][x]}")
    return None


def main():
    if not os.path.exists(VDM_EXE):
        print("vdm-display not built: run vdm-display\\build.bat")
        return 1
    bs.stage_runtime()
    os.makedirs(OUT, exist_ok=True)
    fails = 0
    try:
        for name, args in CASES.items():
            err = run_case(name, *args)
            print(f"[vdm] {name:11s} {'PASS' if not err else 'FAIL  ' + err}")
            fails += bool(err)
    finally:
        p = os.path.join(bs.RT, "profiles", PROF + ".cnf")
        if os.path.exists(p):
            os.remove(p)
    print(f"[vdm] {len(CASES) - fails} passed, {fails} failed; pictures in {OUT}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
