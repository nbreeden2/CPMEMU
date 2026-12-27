"""vio_core.py - the IMSAI VIO card core (VIO_CARD.md phase 1).

Runs build\\cpmemu.exe in boot_smoke's runtime folder (tests\\boot\\rt) with
three scratch profiles and checks:
  - a boot ROM inside the VIO's block stops cpmemu with exit 2 and a banner;
  - the firmware loads (VI0 at FFFD) and is read-only;
  - a small program calls the firmware's INIT (F800) and CHAROUT (F803) and
    the text lands in screen RAM at F000;
  - the command byte at F7FF latches D0-D4 only (MON> CARDS shows it), the
    RAM byte reads back whole, and MON> RESET clears the latch;
  - VIO_ROM = none leaves F800-FFFF as RAM.

    python tests\\vio\\vio_core.py

Exit 0 = all pass. Opens cpmemu minimized without focus. Dev-only, not shipped.
"""
import os, subprocess, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "boot"))
import boot_smoke as bs

bs.stage_runtime()
PROF = os.path.join(bs.RT, "profiles")

def write_prof(name, body):
    with open(os.path.join(PROF, name + ".cnf"), "w", newline="\r\n") as f:
        f.write(body)

BASE = """ROM = ../rom/mpu-a-rom.hex
SIO2 = on
[SIO2]
CHA = cmd
"""
write_prof("_t_vio", "VIO = on\n" + BASE)
write_prof("_t_vionone", "VIO = on\nVIO_ROM = none\n" + BASE)
write_prof("_t_vioclash", "ROM = ../rom/memon80.hex\nVIO = on\n")

fails = []
def check(cond, what):
    print(("PASS " if cond else "FAIL ") + what)
    if not cond: fails.append(what)

# 1. clash: exit 2 with the banner
p = subprocess.run([bs.EXE, "--profile", "_t_vioclash", "--no-autostart"],
                   cwd=bs.RT, stdin=subprocess.DEVNULL, capture_output=True, timeout=20)
out = (p.stdout + p.stderr).decode("latin-1")
check(p.returncode == 2, f"clash exits 2 (got {p.returncode})")
check("VIO clash" in out and "mpu-a-rom.hex" in out, "clash banner names the fix")

def run(profile, fn):
    si = subprocess.STARTUPINFO(); si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 7
    proc = subprocess.Popen([bs.EXE, "--profile", profile, "--no-autostart"],
                            cwd=bs.RT, creationflags=subprocess.CREATE_NEW_CONSOLE,
                            startupinfo=si)
    c = bs.Ctl()
    try:
        assert c.connect(time.time() + 15), "control port"
        c.rpc("events.subscribe", {"topics": ["console.output", "monitor.output"]})
        time.sleep(0.5)
        fn(c)
    finally:
        try: c.send("QUIT\r"); time.sleep(0.5)
        except Exception: pass
        proc.kill()

def rd(c, a, n):
    return bytes.fromhex(c.rpc("memory.read", {"addr": a, "len": n})["bytes"])

msg = b"HELLO VIO\r\nLINE 2\x1bC\x00"
prog = bytes([0x31,0x00,0x01, 0xCD,0x00,0xF8, 0x21,0x16,0x01,
              0x7E, 0xB7, 0xCA,0x15,0x01, 0xCD,0x03,0xF8, 0x23, 0xC3,0x09,0x01,
              0xC3,0x15,0x01]) + msg

def main_case(c):
    check(rd(c, 0xFFFD, 3) == b"VI0", "VI0 signature at FFFD")
    r = c.rpc("memory.write", {"addr": 0xF800, "bytes": "00"})
    check(r["skipped"] == 1, "write to firmware is refused (ROM)")
    cards = bs.mon_cmd(c, "CARDS")
    vio_line = [l for l in cards.splitlines() if "VIO" in l]
    print("\n".join(vio_line))
    check(any("cmd=00" in l for l in vio_line), "latch 00 at start (blank)")
    c.rpc("memory.write", {"addr": 0x0100, "bytes": prog.hex()})
    c.send("GO 0100\r")
    time.sleep(1.5)
    c.rpc("monitor.break"); time.sleep(0.5)
    row0 = rd(c, 0xF000, 80); row1 = rd(c, 0xF000 + 80, 80)
    print("row0:", row0[:20], " row1:", row1[:20])
    check(row0.startswith(b"HELLO VIO"), "row 0 shows HELLO VIO")
    check(b"LINE 2" in rd(c, 0xF000, 0x780), "LINE 2 on screen")
    cards = bs.mon_cmd(c, "CARDS")
    vio_line = [l for l in cards.splitlines() if "VIO" in l]
    print("\n".join(vio_line))
    check(any("cmd=09" in l and "40x24" in l for l in vio_line),
          "ESC C latched 09 (40 columns)")
    r = c.rpc("memory.write", {"addr": 0xF7FF, "bytes": "ff"})
    cards = bs.mon_cmd(c, "CARDS")
    check(any("cmd=1F" in l for l in cards.splitlines() if "VIO" in l),
          "write FF to F7FF latches 1F only")
    check(rd(c, 0xF7FF, 1) == b"\xff", "F7FF reads back the RAM byte")
    bs.mon_cmd(c, "RESET")
    cards = bs.mon_cmd(c, "CARDS")
    check(any("cmd=00" in l for l in cards.splitlines() if "VIO" in l),
          "MON> RESET clears the latch")

def none_case(c):
    check(rd(c, 0xFFFD, 3) != b"VI0", "empty socket: no VI0")
    r = c.rpc("memory.write", {"addr": 0xF800, "bytes": "5a"})
    check(r["skipped"] == 0 and rd(c, 0xF800, 1) == b"\x5a", "empty socket: F800 is RAM")
    cards = bs.mon_cmd(c, "CARDS")
    check(any("empty socket" in l for l in cards.splitlines() if "VIO" in l),
          "CARDS says empty socket")

try:
    run("_t_vio", main_case)
    run("_t_vionone", none_case)
finally:
    for n in ("_t_vio", "_t_vionone", "_t_vioclash"):
        try: os.remove(os.path.join(PROF, n + ".cnf"))
        except OSError: pass
print("FAILS:", fails if fails else "none")
sys.exit(1 if fails else 0)
