"""vdm_boot.py - the Tarbell 1011D and the VDM machines (VDM1_CARD.md phase 4).

Boots the two shipped VDM profiles, reading what CP/M puts on the VDM
screen straight from its memory at CC00 (no window: VDM_AUTOSTART = off).
Keys go in at the cpmemu console, which types into the VDM keyboard.

  altair-vdm    CUTER's > prompt at power-on; MON> RESET + GO runs the
                Tarbell boot ROM at 0000 and boots CP/M 2.2 to A>; DIR B:
                (the VDM games); PONG draws its court.
  altair-vdm14  no CUTER: power-on runs the boot ROM, CP/M 1.4 asks HOW
                MANY DISKS?, then A>, DIR B: and LIFE.

Also: MON> CARDS and TARBELL list the card and the drives; TARBELL MOUNT
rewrites the profile's TARBELL.disks.cnf; TARBELL_ROM = off leaves 0000
as RAM and RESET goes to AUTOSTART; a second disk controller is turned
off with a note; a missing image is refused by TARBELL MOUNT.

    python tests\\vdm\\vdm_boot.py

Exit 0 = all pass. Uses control port 13865. Dev-only, not shipped.
"""
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "boot"))
import boot_smoke as bs                                   # noqa: E402

CTRL_PORT = 13865
PROF = os.path.join(bs.RT, "profiles")

fails = []


def check(cond, what):
    print(("PASS " if cond else "FAIL ") + what)
    if not cond:
        fails.append(what)


def write_prof(name, base, extra=""):
    with open(os.path.join(PROF, name + ".cnf"), "w", newline="\r\n") as f:
        f.write(f"INCLUDE {base}.cnf\nCONTROL_PORT = {CTRL_PORT}\n"
                f"VDM_AUTOSTART = off\n" + extra)


def start(profile):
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
    return emu, c


def stop(emu, c):
    try:
        c.rpc("monitor.break")
        time.sleep(0.3)
        c.send("QUIT\r")
    except Exception:
        pass
    try:
        emu.wait(10)
    except subprocess.TimeoutExpired:
        emu.kill()


def screen(c):
    """The VDM's 16 x 64 screen, in memory order, as text."""
    ram = bytes.fromhex(c.rpc("memory.read", {"addr": 0xCC00, "len": 1024})["bytes"])
    return "\n".join("".join(chr(b & 0x7F) if 32 <= (b & 0x7F) < 127 else " "
                             for b in ram[i * 64:(i + 1) * 64]).rstrip()
                     for i in range(16))


def wait_screen(c, rx, secs):
    end = time.time() + secs
    while time.time() < end:
        s = screen(c)
        if re.search(rx, s):
            return s
        time.sleep(0.3)
    return screen(c)


def wait_prompt(c, prompt, secs):
    """Wait until the CCP prompt is on a line of its own and the screen has
    stopped changing (the command is done). The VDM scrolls by moving its
    start row, so memory order is not screen order: no "last line" test."""
    end = time.time() + secs
    last = None
    while time.time() < end:
        s = screen(c)
        if s == last and any(l.strip() == prompt for l in s.splitlines()):
            return True
        last = s
        time.sleep(1.0)
    return False


def type_keys(c, s):
    for ch in s:
        c.send(ch)
        time.sleep(0.05)


def mon(c, cmd):
    c.rpc("monitor.break")
    time.sleep(0.3)
    out = bs.mon_cmd(c, cmd)
    return out


def kscope(c):
    """Run KSCOPE (on drive A of both CP/M disks): it draws slowly into
    the Dazzler picture at 0200-09FF, so some samples over a few seconds
    differ; a key (CR) stops it back to the prompt."""
    type_keys(c, "KSCOPE\r")
    time.sleep(1)
    seen = set()
    for _ in range(8):
        seen.add(c.rpc("memory.read", {"addr": 0x0200, "len": 0x800})["bytes"])
        time.sleep(0.4)
    c.send("\r")
    return len(seen) > 1 and "DAZZLER KSCOPE" in screen(c)


def case_altair_vdm():
    write_prof("_t_vdmboot", "altair-vdm")
    emu, c = start("_t_vdmboot")
    try:
        s = wait_screen(c, r">", 5)
        check(">" in s, "power-on: CUTER's > prompt on the VDM screen")
        t = mon(c, "CARDS")
        check("Tarbell 1011D" in t and "F8-FC" in t, "CARDS lists the Tarbell at F8-FC")
        check("boot ROM off until reset" in t,
              "CARDS: CUTER running at C000 has switched the boot ROM off")
        check("DAZZLER" in t, "CARDS lists the Dazzler")
        t = bs.mon_cmd(c, "TARBELL")
        check("drive A: cpm22-vdm.dsk" in t and "drive B: vdm-stuff.dsk" in t,
              "MON> TARBELL lists drives A and B")
        bs.mon_cmd(c, "RESET")
        t = bs.mon_cmd(c, "CARDS")
        check("boot ROM showing at 0000" in t, "RESET: the boot ROM shows at 0000 again")
        c.send("GO\r")
        s = wait_screen(c, r"A>", 20)
        check("Tarbell 48K CPM 2.2" in s and "A>" in s,
              "RESET + GO: the boot ROM boots CP/M 2.2 to A>")
        t = mon(c, "CARDS")
        check("boot ROM off until reset" in t, "CARDS: the ROM is off once CP/M runs")
        c.send("GO\r")                        # resume CP/M where it stopped
        time.sleep(0.5)
        type_keys(c, "B:\r")
        time.sleep(1)
        type_keys(c, "DIR\r")
        done = wait_prompt(c, "B>", 20)
        s = screen(c)
        check(done and "LIFE" in s and "PONG" in s, "DIR B: lists the VDM games")
        type_keys(c, "PONG\r")
        s = wait_screen(c, r"ENTER OPTION \(S, W, P\)\?", 10)    # the whole line
        check("ENTER OPTION (S, W, P)?" in s, "PONG starts and asks for an option")
        type_keys(c, "S")
        s = wait_screen(c, r"-{64}", 5)
        check(s.count("-" * 64) == 2 and "I /" in s,
              "PONG option S draws the court and the paddle")
    finally:
        stop(emu, c)


def case_altair_vdm14():
    write_prof("_t_vdmboot", "altair-vdm14")
    emu, c = start("_t_vdmboot")
    try:
        s = wait_screen(c, r"HOW MANY DISKS\?", 15)
        check("CPM V1.4" in s and "HOW MANY DISKS?" in s,
              "power-on: the boot ROM boots CP/M 1.4 (HOW MANY DISKS?)")
        type_keys(c, "2\r")
        s = wait_screen(c, r"A>", 10)
        check("A>" in s, "CP/M 1.4 reaches A>")
        check(kscope(c), "CP/M 1.4: KSCOPE draws in the Dazzler's memory at 0200")
        wait_prompt(c, "A>", 10)
        type_keys(c, "DIX\bR B:\r")             # Backspace = DEL here
        done = wait_prompt(c, "A>", 20)
        check(done and screen(c).count("B: ") >= 10 and "COM" in screen(c),
              "CP/M 1.4: Backspace erases (VDM_KBD_BACKSPACE = del); DIR B: lists the games")
        type_keys(c, "B:\r")
        wait_prompt(c, "B>", 5)
        type_keys(c, "LIFE\r")
        time.sleep(3)
        check(screen(c).strip() == "", "CP/M 1.4: LIFE on B: clears the screen for its cells")
    finally:
        stop(emu, c)


def case_mount():
    cnf = os.path.join(PROF, "TARBELL.disks.cnf")
    keep = open(cnf, "rb").read()
    write_prof("_t_vdmboot", "altair-vdm")
    emu, c = start("_t_vdmboot")
    try:
        t = mon(c, "TARBELL MOUNT B cpm14-vdm.dsk")
        check("drive B: cpm14-vdm.dsk" in t, "TARBELL MOUNT B mounts an image")
        txt = open(cnf).read()
        check(re.search(r"TARBELL_DRIVE_B\s*=\s*cpm14-vdm\.dsk", txt) is not None,
              "TARBELL MOUNT rewrites TARBELL.disks.cnf")
        t = bs.mon_cmd(c, "TARBELL MOUNT C nosuch.dsk")
        check("MOUNT failed" in t and "no such image" in t,
              "TARBELL MOUNT refuses a missing image")
        t = bs.mon_cmd(c, "TARBELL UNMOUNT B")
        check("drive B: <unmounted>" in t, "TARBELL UNMOUNT B")
        t = bs.mon_cmd(c, "TARBELL DIR")
        check("vdm-stuff.dsk" in t and "cpm14-vdm.dsk" in t, "TARBELL DIR lists the images")
    finally:
        stop(emu, c)
        open(cnf, "wb").write(keep)


def case_rom_off():
    write_prof("_t_vdmboot", "altair-vdm", "TARBELL_ROM = off\n")
    emu, c = start("_t_vdmboot")
    try:
        t = mon(c, "CARDS")
        check("boot ROM off" in t and "showing" not in t, "TARBELL_ROM = off: CARDS says off")
        c.rpc("memory.write", {"addr": 0x0000, "bytes": "a5"})
        b = c.rpc("memory.read", {"addr": 0x0000, "len": 1})["bytes"]
        check(b.lower() == "a5", "TARBELL_ROM = off: 0000 is RAM")
        bs.mon_cmd(c, "RESET")
        t = bs.mon_cmd(c, "REG")
        check(re.search(r"PC\s*[=:]?\s*C000", t.upper()) is not None,
              "TARBELL_ROM = off: RESET goes to AUTOSTART (C000)")
    finally:
        stop(emu, c)


def case_exclusive():
    write_prof("_t_vdmboot", "altair-vdm", "DCDD = on\n")
    emu, c = start("_t_vdmboot")
    try:
        t = mon(c, "CARDS")
        check("Tarbell" not in t, "DCDD after TARBELL: the Tarbell is turned off")
    finally:
        stop(emu, c)


def main():
    bs.stage_runtime()
    try:
        for case in (case_altair_vdm, case_altair_vdm14, case_mount,
                     case_rom_off, case_exclusive):
            print("--- " + case.__name__)
            case()
    finally:
        try:
            os.remove(os.path.join(PROF, "_t_vdmboot.cnf"))
        except OSError:
            pass
    print("%d failure(s)" % len(fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
