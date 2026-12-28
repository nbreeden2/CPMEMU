"""vdm_core.py - the Processor Technology VDM-1 card core (VDM1_CARD.md phase 1).

Runs build\\cpmemu.exe in boot_smoke's runtime folder (tests\\boot\\rt) with
scratch profiles and checks:
  - bad VDM_BASE / VDM_PORT / VDM_CHARSET values stop cpmemu with an error;
  - MON> CARDS shows the card on C8-CB with the CNF switch settings;
  - screen RAM at CC00 takes writes from MON> DE and the control port;
  - OU C8 latches the scroll byte, and C9-CB are the same port;
  - IN C8 reads FC | SCAN ADVANCE | STATUS; MON> RESET clears STATUS but
    keeps the scroll byte;
  - at CPU_SPEED = 2 a program sees STATUS high for 0.375 s of emulated
    time after an OUT, and SCAN ADVANCE high for about 38/102 of reads;
  - a snapshot keeps the scroll byte.

    python tests\\vdm\\vdm_core.py

Exit 0 = all pass. Opens cpmemu minimized without focus. Dev-only, not shipped.
"""
import os, shutil, subprocess, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "boot"))
import boot_smoke as bs

bs.stage_runtime()
PROF = os.path.join(bs.RT, "profiles")
SNAP = os.path.join(bs.RT, "_t_vdm_snap")

def write_prof(name, body):
    with open(os.path.join(PROF, name + ".cnf"), "w", newline="\r\n") as f:
        f.write(body)

BASE = """ROM = ../rom/memon80.hex
VDM_KBD = off
CPU_SPEED = 2
SIO2 = on
[SIO2]
CHA = cmd
"""
write_prof("_t_vdm", "VDM = on\nVDM_CURSOR = blink\nVDM_CHARSET = 6575\n" + BASE)
BAD = {"_t_vdmb1": ("VDM_BASE = CC10", "VDM_BASE"),
       "_t_vdmb2": ("VDM_PORT = C9", "VDM_PORT"),
       "_t_vdmb3": ("VDM_CHARSET = 6577", "VDM_CHARSET")}
for n, (line, _) in BAD.items():
    write_prof(n, "VDM = on\n" + line + "\n" + BASE)

fails = []
def check(cond, what):
    print(("PASS " if cond else "FAIL ") + what)
    if not cond: fails.append(what)

# 1. bad values refuse to start
for n, (line, key) in BAD.items():
    p = subprocess.run([bs.EXE, "--profile", n, "--no-autostart"], cwd=bs.RT,
                       stdin=subprocess.DEVNULL, capture_output=True, timeout=20)
    out = (p.stdout + p.stderr).decode("latin-1")
    check(p.returncode != 0 and ("bad " + key) in out,
          f"'{line}' is refused (exit {p.returncode})")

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

def vdm_line(c):
    lines = [l for l in bs.mon_cmd(c, "CARDS").splitlines() if "VDM" in l]
    print("   " + "\n   ".join(lines))
    return "\n".join(lines)

def inp(c, port):
    import re
    out = bs.mon_cmd(c, "IN %02X" % port)
    m = re.search(r"port %02X -> ([0-9A-F]{2})" % port, out.upper().replace("PORT", "port"))
    return int(m.group(1), 16) if m else None

# Program A (Z80, 0100): OUT C8, then count IN C8 reads until STATUS drops;
# the count goes to 0200. 34 T-states a pass: INC HL 6, IN 11, AND 7, JP 10.
PROG_A = bytes([0x31,0x00,0x01,  0x3E,0x00, 0xD3,0xC8,  0x21,0x00,0x00,
                0x23, 0xDB,0xC8, 0xE6,0x01, 0xC2,0x0A,0x01,
                0x22,0x00,0x02, 0xC3,0x15,0x01])
# Program B (Z80, 0140): 65536 reads of C8, count those with SCAN ADVANCE
# (bit 1) set into 0202.
PROG_B = bytes([0x01,0x00,0x00, 0x11,0x00,0x00,
                0xDB,0xC8, 0xE6,0x02, 0x28,0x01, 0x13,
                0x0B, 0x78, 0xB1, 0x20,0xF4,
                0xED,0x53,0x02,0x02, 0x18,0xFE])

def main_case(c):
    v = vdm_line(c)
    check("CC00-CFFF" in v and "C8-CB" in v, "CARDS: screen CC00-CFFF, port C8-CB")
    check("cursor blink" in v and "ROM 6575" in v and "video normal" in v,
          "CARDS: switches from the CNF (blink, 6575)")

    bs.mon_cmd(c, "DE CC00 48 49")
    c.rpc("memory.write", {"addr": 0xCFFF, "bytes": "c1"})
    check(rd(c, 0xCC00, 2) == b"HI" and rd(c, 0xCFFF, 1) == b"\xc1",
          "screen RAM takes MON> DE and memory.write")

    bs.mon_cmd(c, "OU C8 35")
    v = vdm_line(c)
    check("= 35 (row 3, line 5)" in v, "OU C8 35 latches the scroll byte")
    bs.mon_cmd(c, "OU CB 12")
    check("= 12" in vdm_line(c), "port CB is the same port (partial decode)")
    b = inp(c, 0xC8)
    print("   IN C8 =", None if b is None else "%02X" % b)
    check(b is not None and (b & 0xFC) == 0xFC and (b & 1) == 1,
          "IN C8 after OUT: FC set, STATUS 1 (emulated time stands at MON>)")
    b9 = inp(c, 0xCA)
    check(b9 is not None and (b9 & 1) == 1, "IN CA reads the same status")
    bs.mon_cmd(c, "RESET")
    b = inp(c, 0xC8)
    check(b is not None and (b & 1) == 0, "MON> RESET clears STATUS")
    check("= 12" in vdm_line(c), "MON> RESET keeps the scroll byte")

    # STATUS timing at 2 MHz
    c.rpc("memory.write", {"addr": 0x0100, "bytes": PROG_A.hex()})
    c.rpc("memory.write", {"addr": 0x0140, "bytes": PROG_B.hex()})
    c.rpc("memory.write", {"addr": 0x0200, "bytes": "00000000"})
    c.send("GO 0100\r"); time.sleep(1.5)
    c.rpc("monitor.break"); time.sleep(0.5)
    n = int.from_bytes(rd(c, 0x0200, 2), "little")
    secs = n * 34 / 2e6
    print("   STATUS passes %d = %.4f s emulated" % (n, secs))
    check(0.370 <= secs <= 0.380, "STATUS high for 0.375 s of emulated time")
    check("= 00" in vdm_line(c), "the program's OUT latched 00")

    c.send("GO 0140\r"); time.sleep(3.5)
    c.rpc("monitor.break"); time.sleep(0.5)
    k = int.from_bytes(rd(c, 0x0202, 2), "little")
    print("   SCAN ADVANCE %d of 65536 = %.3f (38/102 = %.3f)" % (k, k / 65536, 38 / 102))
    check(0.30 <= k / 65536 <= 0.45, "SCAN ADVANCE high for about 38/102 of reads")

    # snapshot keeps the scroll byte
    bs.mon_cmd(c, "OU C8 A7")
    shutil.rmtree(SNAP, ignore_errors=True)
    c.rpc("emulator.save", {"path": SNAP})
    bs.mon_cmd(c, "OU C8 00")
    c.rpc("emulator.restore", {"path": SNAP})
    check("= A7" in vdm_line(c), "snapshot restores the scroll byte")

try:
    run("_t_vdm", main_case)
finally:
    for n in ["_t_vdm"] + list(BAD):
        try: os.remove(os.path.join(PROF, n + ".cnf"))
        except OSError: pass
    shutil.rmtree(SNAP, ignore_errors=True)
print("FAILS:", fails if fails else "none")
sys.exit(1 if fails else 0)
