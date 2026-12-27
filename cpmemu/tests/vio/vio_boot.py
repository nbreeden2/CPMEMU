"""vio_boot.py - the imsai-vio profile boots CP/M onto the VIO screen.

Runs the shipped imsai-vio profile (from the boot test's runtime folder,
laid out like the package) with a private control port and display port,
and vio-display on SDL's offscreen driver. Each step types through the
cpmemu console (CP/M reads the keyboard on SIO-2 channel B, the vio:
backend, which takes console keys too) and waits for text on the VIO
screen, read from screen RAM at F000.

    python tests\\vio\\vio_boot.py          (all steps)
    python tests\\vio\\vio_boot.py -v       (print the screen at the end)

Exit 0 = every step saw its text. Uses control port 13860 and display
port 13858. Needs disks\\FIF\\VIO\\*.dsk and diskmap-vio.json in
tests\\boot\\rt (copied from dist\\Disks if missing). Dev-only, not shipped.
"""
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "boot"))
import boot_smoke as bs                                   # noqa: E402

REPO = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
VIO_EXE = os.path.join(REPO, "vio-display", "build",
                       "vio-display" + (".exe" if os.name == "nt" else ""))
CTRL_PORT = 13860
DISP_PORT = 13858
OUT = os.path.join(HERE, "out")
DUMP = os.path.join(OUT, "vio_boot.bmp")      # the last picture, to look at

# (text to type or None, regex the screen must then show or None to just
# wait, seconds)
STEPS = [
    (None, r"54K CP/M 2\.2", 20),
    (None, r"A>\s*$", 20),                       # PROFILE.SUB has run
    ("DIR B:\r", r"PACMAN   COM[\s\S]*A>\s*$", 20),
    ("DIR C:\r", r"VBASIC   COM[\s\S]*A>\s*$", 20),
    ("DIR D:\r", r"SHAKDOWN COM[\s\S]*A>\s*$", 20),
    # VMODE (on A:) sets the VIO mode through the firmware's ESC codes; a
    # pattern starting "latch=" checks the byte at F7FF instead of the text.
    ("VMODE C\r", "latch=09", 10),              # 40 columns
    ("VMODE C\r", "latch=08", 10),              # back to 80
    ("VMODE L\r", "latch=0a", 10),              # 12 lines
    ("VMODE L\r", "latch=08", 10),
    ("VMODE V\r", "latch=18", 10),              # whole-screen reverse
    ("VMODE V\r", "latch=08", 10),
    ("CLSV\r", r"A>\s*$", 10),
    ("C:VBASIC\r", r"KEEP EDITOR \(Y/N\)\?\s*$", 20),
    ("Y\r", r"ADDRESS OF VIDEO DISPLAY\?\s*$", 10),
    ("61440\r", r"L - OTHER 24 X 40\s+\?\s*$", 10),
    ("A\r", r"FILES TO SUPPORT \(0-15\)\?\s*$", 10),
    ("\r", r"END OF MEMORY ADDRESS\?\s*$", 10),
    ("\r", r"FREE BYTES\s+OK> ?$", 10),
    # LOAD prints no new prompt when it is done; give it time.
    ('LOAD "C:VDEMO.ASC"\r', None, 5),
    ("RUN\r", r"RUN CONTINUOUSLY \(Y/N\)\?", 20),
    ("N", None, 1),
    ("\r", r"EPSON PRINTER", 10),
    ("N\r", None, 20),                          # the demo draws
]


def stage_disks():
    src = os.path.join(REPO, "dist", "Disks", "FIF")
    dst = os.path.join(bs.RT, "disks", "FIF")
    os.makedirs(os.path.join(dst, "VIO"), exist_ok=True)
    for name in ("diskmap-vio.json",) + tuple(
            os.path.join("VIO", f) for f in os.listdir(os.path.join(src, "VIO"))):
        if not os.path.exists(os.path.join(dst, name)):
            shutil.copy2(os.path.join(src, name), os.path.join(dst, name))


def write_profile():
    src = open(os.path.join(bs.RT, "profiles", "imsai-vio.cnf")).read()
    src = re.sub(r"(?m)^VIO_PORT_TCP\s*=.*$", f"VIO_PORT_TCP  = {DISP_PORT}", src)
    src = re.sub(r"(?m)^VIO_AUTOSTART\s*=.*$", "VIO_AUTOSTART = off", src)
    path = os.path.join(bs.RT, "profiles", "_t_vioboot.cnf")
    with open(path, "w", newline="\r\n") as f:
        f.write(f"CONTROL_PORT = {CTRL_PORT}\n" + src)
    return path


def screen(c):
    """The VIO screen as text, in the format the latch at F7FF sets."""
    latch = int(c.rpc("memory.read", {"addr": 0xF7FF, "len": 1})["bytes"], 16)
    cols, rows = (40 if latch & 1 else 80), (12 if latch & 2 else 24)
    ram = bytes.fromhex(c.rpc("memory.read", {"addr": 0xF000,
                                              "len": cols * rows})["bytes"])
    # The firmware's cursor is a reversed character; bit 7 is dropped here.
    text = ["".join(chr(b & 0x7F) if 32 <= (b & 0x7F) < 127 else " "
                    for b in ram[r * cols:r * cols + cols]).rstrip()
            for r in range(rows)]
    return "\n".join(text).rstrip()


def wait_screen(c, pattern, secs):
    if pattern.startswith("latch="):
        end = time.time() + secs
        got = ""
        while time.time() < end:
            c._pump()
            got = c.rpc("memory.read", {"addr": 0xF7FF, "len": 1})["bytes"]
            if got == pattern[6:] and re.search(r"A>\s*$", screen(c)):
                return True, screen(c)
            time.sleep(0.2)
        return False, screen(c) + f"\n(byte at F7FF = {got})"
    rx = re.compile(pattern)
    end = time.time() + secs
    while time.time() < end:
        c._pump()
        s = screen(c)
        if rx.search(s):
            return True, s
        time.sleep(0.2)
    return False, screen(c)


def main():
    verbose = "-v" in sys.argv
    if not os.path.exists(VIO_EXE):
        print("vio-display not built: run vio-display\\build.bat")
        return 1
    bs.stage_runtime()
    stage_disks()
    prof = write_profile()
    env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen")
    os.makedirs(OUT, exist_ok=True)
    disp = subprocess.Popen([VIO_EXE, str(DISP_PORT), "--dump", DUMP], env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 7                        # minimized, no focus
    emu = subprocess.Popen([bs.EXE, "--profile", "_t_vioboot", "--no-autostart"],
                           cwd=bs.RT, creationflags=subprocess.CREATE_NEW_CONSOLE,
                           startupinfo=si)
    bs.PORT = CTRL_PORT
    c = bs.Ctl()
    fails = 0
    last = ""
    try:
        if not c.connect(time.time() + 15):
            print("[vio] control port never opened")
            return 1
        c.rpc("events.subscribe", {"topics": ["console.output", "monitor.output"]})
        for send, pattern, secs in STEPS:
            if send:
                c.send(send)
            if pattern is None:
                end = time.time() + secs
                while time.time() < end:
                    c._pump()
                    time.sleep(0.1)
                ok, last = True, screen(c)
            else:
                ok, last = wait_screen(c, pattern, secs)
            label = repr(send) if send else "(wait)"
            print(f"[vio] {label:24s} {'PASS' if ok else 'FAIL  no /' + pattern + '/'}")
            if not ok:
                fails += 1
                break
        if verbose or fails:
            latch = c.rpc("memory.read", {"addr": 0xF7FF, "len": 1})["bytes"]
            print(f"---- VIO screen (byte at F7FF = {latch}) ----\n" + last +
                  "\n--------------------")
        c.rpc("monitor.break")
        time.sleep(0.3)
        c.send("QUIT\r")
    finally:
        for p in (emu, disp):
            try:
                p.wait(10)
            except subprocess.TimeoutExpired:
                p.kill()
        os.remove(prof)
    print(f"[vio] {'all steps passed' if not fails else 'FAILED'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
