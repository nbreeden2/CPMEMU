"""vdm_keys.py - the VDM card's parallel keyboard (VDM1_CARD.md phase 3).

cpmemu runs with VDM on and the keyboard at 04/05, streaming to vdm-display
at a private port (SDL offscreen driver, so no window appears). vdm-display
types keys through its own event handlers (--type) as soon as cpmemu
connects. A small program polls the keyboard (status bit 0 = 0: a key is
ready) and stores each key at 0200 on. The test then types at the cpmemu
console while the program runs, and checks both reach port 05 in order:
window keys first (the queue), then the console's.

The profile has no serial card, as the VDM machine has none: the
keyboard replaces cpmemu's default console (whose ports 02-05 would sit on
04/05), and the cpmemu console types into the keyboard.

Also: the status and data ports with nothing typed, MON> CARDS, RESET
empties the queue, VDM_KBD = off frees 04/05 and brings the default
console back, SIO_BACKEND keeps it, VDM_KBD_PORT moves the keyboard, and
an odd VDM_KBD_PORT is refused.

    python tests\\vdm\\vdm_keys.py

Exit 0 = all pass. Uses control port 13862 and display port 13863.
Dev-only, not shipped.
"""
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "boot"))
import boot_smoke as bs                                   # noqa: E402

REPO = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
VDM_EXE = os.path.join(REPO, "vdm-display", "build",
                       "vdm-display" + (".exe" if os.name == "nt" else ""))
CTRL_PORT = 13862
DISP_PORT = 13863

# 8080 at 0100: HL = 0200; loop: IN 04 / ANI 01 / JNZ loop / IN 05 /
# MOV M,A / INX H / JMP loop
PROG = bytes([0x21, 0x00, 0x02,
              0xDB, 0x04, 0xE6, 0x01, 0xC2, 0x03, 0x01,
              0xDB, 0x05, 0x77, 0x23, 0xC3, 0x03, 0x01])

TYPED = "Hi{enter}{up}{down}{left}{right}{home}{ctrl-c}{esc}{del}{tab}{bs}"
WANT_WINDOW = bytes([0x48, 0x69, 0x0D, 0x17, 0x1A, 0x01, 0x13, 0x0E,
                     0x03, 0x1B, 0x7F, 0x09, 0x08])
CONSOLE = b"abc"

PROF = os.path.join(bs.RT, "profiles")

fails = []


def check(cond, what):
    print(("PASS " if cond else "FAIL ") + what)
    if not cond:
        fails.append(what)


def write_prof(name, extra):
    with open(os.path.join(PROF, name + ".cnf"), "w", newline="\r\n") as f:
        f.write(f"ROM = ../rom/memon80.hex\nCONTROL_PORT = {CTRL_PORT}\n"
                f"VDM = on\nVDM_HOST = 127.0.0.1\nVDM_PORT_TCP = {DISP_PORT}\n"
                + extra)


def start(profile, typed=None):
    disp = None
    if typed is not None:
        env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen")
        disp = subprocess.Popen([VDM_EXE, str(DISP_PORT), "--type", typed], env=env,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 7                        # minimized, no focus
    emu = subprocess.Popen([bs.EXE, "--profile", profile, "--no-autostart"],
                           cwd=bs.RT, creationflags=subprocess.CREATE_NEW_CONSOLE,
                           startupinfo=si)
    bs.PORT = CTRL_PORT
    c = bs.Ctl()
    assert c.connect(time.time() + 15), "control port never opened"
    c.rpc("events.subscribe", {"topics": ["console.output", "monitor.output"]})
    time.sleep(0.5)
    return emu, disp, c


def stop(emu, disp, c):
    try:
        c.send("QUIT\r")
    except Exception:
        pass
    for p in (emu, disp):
        if p is None:
            continue
        try:
            p.wait(10)
        except subprocess.TimeoutExpired:
            p.kill()


def inp(c, port):
    out = bs.mon_cmd(c, "IN %02X" % port)
    m = re.search(r"port %02X -> ([0-9A-F]{2})" % port, out.upper().replace("PORT", "port"))
    return int(m.group(1), 16) if m else None


def kbd_line(c):
    return "\n".join(l for l in bs.mon_cmd(c, "CARDS").splitlines()
                     if "keyboard" in l)


def case_typing():
    write_prof("_t_vdmkey", "")
    emu, disp, c = start("_t_vdmkey", TYPED)
    try:
        time.sleep(2.0)                       # display connects, keys arrive
        line = kbd_line(c)
        print("   " + line.strip())
        check("04-05" in line or "status 04, data 05" in line,
              "CARDS lists the keyboard at 04/05")
        check("%d keys" % len(WANT_WINDOW) in line,
              "the window's keys wait in the queue (%d)" % len(WANT_WINDOW))
        check(inp(c, 0x04) == 0x00, "status 04 reads 00 with a key ready")
        c.rpc("memory.write", {"addr": 0x0100, "bytes": PROG.hex()})
        c.rpc("memory.write", {"addr": 0x0200, "bytes": "ee" * 64})
        c.send("GO 0100\r")
        time.sleep(1.0)
        c.send(CONSOLE.decode())              # console keys, program running
        time.sleep(1.0)
        c.rpc("monitor.break")
        time.sleep(0.3)
        got = bytes.fromhex(c.rpc("memory.read", {"addr": 0x0200, "len": 32})["bytes"])
        n = len(WANT_WINDOW) + len(CONSOLE)
        print("   0200: " + got[:n + 2].hex(" "))
        check(got[:len(WANT_WINDOW)] == WANT_WINDOW,
              "window keys reach port 05 as typed (text, Enter, CUTER cursor "
              "codes, Ctrl, Esc, Del, Tab, Backspace)")
        check(got[len(WANT_WINDOW):n] == CONSOLE,
              "console keys reach port 05 after the window's")
        check(got[n] == 0xEE, "nothing else arrived")
        check(inp(c, 0x04) == 0x01, "status 04 reads 01 with no key")
        check(inp(c, 0x05) == 0x00, "data 05 reads 00 with no key")
    finally:
        stop(emu, disp, c)


def case_reset():
    write_prof("_t_vdmkey", "")
    emu, disp, c = start("_t_vdmkey", "xyz")
    try:
        time.sleep(2.0)
        check("3 keys" in kbd_line(c), "three keys queued before RESET")
        c.rpc("cpu.reset")
        time.sleep(0.3)
        check("0 keys" in kbd_line(c), "RESET empties the keyboard queue")
        check(inp(c, 0x04) == 0x01, "status reads 01 after RESET")
    finally:
        stop(emu, disp, c)


def cards(c):
    return bs.mon_cmd(c, "CARDS")


def case_off_and_moved():
    write_prof("_t_vdmkoff", "VDM_KBD = off\n")
    emu, disp, c = start("_t_vdmkoff")
    try:
        check(kbd_line(c) == "", "VDM_KBD = off: no keyboard in CARDS")
        check("cpmemu SIO" in cards(c),
              "VDM_KBD = off: the default console is fitted again")
    finally:
        stop(emu, disp, c)
    write_prof("_t_vdmkdef", "")
    emu, disp, c = start("_t_vdmkdef")
    try:
        t = cards(c)
        check("cpmemu SIO" not in t and "OVERLAP" not in t,
              "keyboard on: no default console, no overlap at 04/05")
    finally:
        stop(emu, disp, c)
    write_prof("_t_vdmksio", "SIO_BACKEND = cmd\n")
    emu, disp, c = start("_t_vdmksio")
    try:
        t = cards(c)
        check("cpmemu SIO" in t and "OVERLAP" in t,
              "SIO_BACKEND = cmd keeps the default console (overlap reported)")
    finally:
        stop(emu, disp, c)
    write_prof("_t_vdmkmov", "VDM_KBD_PORT = 10\n")
    emu, disp, c = start("_t_vdmkmov")
    try:
        check("status 10, data 11" in kbd_line(c), "VDM_KBD_PORT = 10: CARDS 10/11")
        check(inp(c, 0x10) == 0x01 and inp(c, 0x04) == 0xFF,
              "VDM_KBD_PORT = 10: status at 10, 04 free")
    finally:
        stop(emu, disp, c)


def case_refused():
    write_prof("_t_vdmkbad", "VDM_KBD_PORT = 05\n")
    p = subprocess.run([bs.EXE, "--profile", "_t_vdmkbad", "--no-autostart"],
                       cwd=bs.RT, stdin=subprocess.DEVNULL, capture_output=True,
                       timeout=20)
    out = (p.stdout + p.stderr).decode("latin-1")
    check(p.returncode != 0 and "VDM_KBD_PORT" in out,
          "an odd VDM_KBD_PORT is refused (exit %d)" % p.returncode)


def main():
    if not os.path.exists(VDM_EXE):
        print("vdm-display not built: run vdm-display\\build.bat")
        return 1
    bs.stage_runtime()
    try:
        for f in (case_refused, case_off_and_moved, case_typing, case_reset):
            try:
                f()
            except Exception as e:            # one case failing keeps the rest
                check(False, f"{f.__name__} raised {e!r}")
    finally:
        for n in ("_t_vdmkey", "_t_vdmkoff", "_t_vdmkmov", "_t_vdmkbad",
                  "_t_vdmkdef", "_t_vdmksio"):
            p = os.path.join(PROF, n + ".cnf")
            if os.path.exists(p):
                os.remove(p)
    print("FAILS: " + (", ".join(fails) if fails else "none"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
