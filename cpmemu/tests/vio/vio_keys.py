"""vio_keys.py - the IMSAI VIO keyboard (VIO_CARD.md phase 3).

cpmemu runs with SIO2 channel B on the vio: backend, streaming to
vio-display at a private port (SDL offscreen driver, no window). vio-display
is started with --type, which feeds synthetic key events through the same
handlers a real keyboard uses as soon as cpmemu connects. A small program
polls channel B (status 05 bit 1, data 04) and stores each byte at 0200.
The test then types more through the cpmemu console (console.input), which
must reach channel B too, since the program polls only that channel.

    python tests\\vio\\vio_keys.py

Exit 0 = the bytes match. Uses control port 13860 and display port 13858.
Dev-only, not shipped.
"""
import os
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

TYPED = "Ab 1{enter}{bs}{tab}{esc}{del}{ctrl-c}{ctrl-[}{ctrl-6}" \
        "{up}{down}{left}{right}{home}"
WANT_DISPLAY = b"Ab 1\x0D\x08\x09\x1B\x7F\x03\x1B\x1E\x0B\x0A\x08\x0C\x1E"
CONSOLE = b"xyz\r"

# 0100 LXI H,0200 / loop: IN 05 / ANI 02 / JZ loop / IN 04 / MOV M,A /
#      INX H / SHLD 01FE / JMP loop
PROG = bytes([0x21, 0x00, 0x02, 0xDB, 0x05, 0xE6, 0x02, 0xCA, 0x03, 0x01,
              0xDB, 0x04, 0x77, 0x23, 0x22, 0xFE, 0x01, 0xC3, 0x03, 0x01])


def write_profile():
    path = os.path.join(bs.RT, "profiles", "_t_viokey.cnf")
    with open(path, "w", newline="\r\n") as f:
        f.write(f"ROM = ../rom/mpu-a-rom.hex\nCONTROL_PORT = {CTRL_PORT}\n"
                f"VIO = on\nVIO_HOST = 127.0.0.1\nVIO_PORT_TCP = {DISP_PORT}\n"
                "SIO2 = on\n[SIO2]\nCHA = cmd\nCHB = vio:\n")
    return path


def got_bytes(c):
    end = c.rpc("memory.read", {"addr": 0x01FE, "len": 2})["bytes"]
    n = int(end[2:4] + end[0:2], 16) - 0x0200
    if n <= 0:
        return b""
    return bytes.fromhex(c.rpc("memory.read", {"addr": 0x0200, "len": n})["bytes"])


def main():
    if not os.path.exists(VIO_EXE):
        print("vio-display not built: run vio-display\\build.bat")
        return 1
    bs.stage_runtime()
    prof = write_profile()
    env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen")
    disp = emu = None
    fails = 0
    try:
        si = subprocess.STARTUPINFO()
        si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        si.wShowWindow = 7                    # minimized, no focus
        emu = subprocess.Popen([bs.EXE, "--profile", "_t_viokey", "--no-autostart"],
                               cwd=bs.RT, creationflags=subprocess.CREATE_NEW_CONSOLE,
                               startupinfo=si)
        bs.PORT = CTRL_PORT
        c = bs.Ctl()
        if not c.connect(time.time() + 15):
            print("[vio] control port never opened")
            return 1
        c.rpc("events.subscribe", {"topics": ["console.output", "monitor.output"]})
        time.sleep(0.5)
        c.rpc("memory.write", {"addr": 0x01FE, "bytes": "0002"})
        c.rpc("memory.write", {"addr": 0x0100, "bytes": PROG.hex()})
        c.send("GO 0100\r")
        time.sleep(0.5)
        # The program is polling channel B; now let vio-display connect and type.
        disp = subprocess.Popen([VIO_EXE, str(DISP_PORT), "--type", TYPED], env=env,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        deadline = time.time() + 8
        while time.time() < deadline and len(got_bytes(c)) < len(WANT_DISPLAY):
            time.sleep(0.2)
        got = got_bytes(c)
        ok = got == WANT_DISPLAY
        print(f"[vio] display keys  {'PASS' if ok else 'FAIL  got ' + got.hex(' ')}")
        fails += not ok

        c.rpc("console.input", {"bytes": CONSOLE.hex()})
        want = WANT_DISPLAY + CONSOLE
        deadline = time.time() + 5
        while time.time() < deadline and len(got_bytes(c)) < len(want):
            time.sleep(0.2)
        got = got_bytes(c)[len(WANT_DISPLAY):]
        ok = got == CONSOLE
        print(f"[vio] console keys  {'PASS' if ok else 'FAIL  got ' + got.hex(' ')}")
        fails += not ok

        c.rpc("monitor.break")
        time.sleep(0.3)
        c.send("QUIT\r")
    finally:
        for p in (emu, disp):
            if p is None:
                continue
            try:
                p.wait(10)
            except subprocess.TimeoutExpired:
                p.kill()
        os.remove(prof)
    print(f"[vio] {2 - fails} passed, {fails} failed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
