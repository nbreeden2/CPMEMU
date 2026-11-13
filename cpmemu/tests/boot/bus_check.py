"""bus_check.py - prove the shared-port S-100 bus model (PROFILE_EDITOR.md §4).

Uses the same runtime folder as boot_smoke.py (tests\\boot\\rt). Writes a
few throw-away profiles (_bus_*.cnf) into rt\\profiles and checks:

  1. cdos48   CDOS + SDI + two 48KTP boards. Port 40h is shared by design
              (Cromemco bank select + 48KTP): no startup warning, MON> CARDS
              marks it [by design], one OUT 40h reaches BOTH cards (bank 5
              selected AND 48KTP page 0 banked in), IN 40h returns the bank
              card's value (the SDI reads FF, so the wire-AND passes it).
  2. overlap  SIO-2 card 2 (22-25, 28) + TU-ART 1A (20-24): a startup
              warning names ports 22-24 and both cards; the machine runs.
  3. mmu48    Z80pack MMU + 48KTP: not in one share group -> port 40
              warning, machine still runs.

    python tests\\boot\\bus_check.py
Exit 0 = all checks pass. Dev-only tool.
"""
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import boot_smoke as b  # noqa: E402

PROFILES = {
    "_bus_cdos48": "INCLUDE cdos.cnf\nSDI = on\nSDI_48KTP = 2\n",
    # A serial card installs only with a non-off channel: spool to files.
    "_bus_overlap": ("INCLUDE quiet.cnf\nSIO2B = on\n"
                     "SIO2B_CHA = file:_bus_sio2b.txt\n"
                     "TUART1A = file:_bus_tuart1a.txt\n"),
    "_bus_mmu48": ("INCLUDE quiet.cnf\nMMU = on\nSDI = on\nSDI_48KTP = 1\n"),
}


def write_profiles():
    for name, body in PROFILES.items():
        with open(os.path.join(b.RT, "profiles", name + ".cnf"), "w",
                  newline="\r\n") as f:
            f.write("# bus_check.py throw-away profile\n" + body)


def startup_stderr(profile, secs=4):
    """Run cpmemu headless for a few seconds; return its stderr+stdout."""
    p = subprocess.Popen([b.EXE, "--profile", profile], cwd=b.RT,
                         stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT)
    time.sleep(secs)
    p.kill()
    out, _ = p.communicate()
    return out.decode("latin-1", "replace")


def mon(c, cmd, timeout=10):
    m = c.mark()
    c.send(cmd + "\r")
    c.wait_for(r"MON>\s*$", m, timeout)
    return "".join(c.text)[m:]


def check(cond, what, fails):
    print(f"  {'ok  ' if cond else 'FAIL'} {what}")
    if not cond:
        fails.append(what)


def run_cdos48(fails):
    print("[bus] cdos48: CDOS + SDI + 48KTP, port 40h shared by design")
    log = startup_stderr("_bus_cdos48")
    check("bus:" not in log, "no bus-overlap warning at startup", fails)
    check("not supported" not in log, "48KTP no longer disabled", fails)
    check("desc:" not in log, "cards match their descriptors", fails)

    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 7
    tname = b.no_autostart_profile("_bus_cdos48")
    p = subprocess.Popen([b.EXE, "--profile", tname], cwd=b.RT,
                         creationflags=subprocess.CREATE_NEW_CONSOLE,
                         startupinfo=si)
    c = b.Ctl()
    try:
        c.connect(time.time() + 15)
        c.rpc("events.subscribe",
              {"topics": ["console.output", "monitor.output"]})
        c.send("GO C000\r")
        check(c.wait_for(r"A\.", 0, 60), "CDOS boots to A.", fails)
        c.rpc("monitor.break")
        c.wait_for(r"MON>", c.mark(), 5)

        cards = mon(c, "CARDS")
        check(re.search(r"shared 40:.*SDI.*bank.*\[by design\]|"
                        r"shared 40:.*bank.*SDI.*\[by design\]", cards)
              is not None, "CARDS: port 40 shared [by design]", fails)
        check("48KTP:2" in cards, "CARDS: SDI has 2 48KTP boards", fails)

        mon(c, "OU 40 20")                          # bank 5 + 48KTP page 0
        mon(c, "DE 4000 A5 5A")
        ex = mon(c, "EX 4000 +2")
        check(re.search(r"A5\s+5A", ex) is not None,
              "OUT 40h,20: 4000 writes land in the banked-in 48KTP page", fails)
        inp = mon(c, "IN 40")
        check(re.search(r"\b05\b", inp) is not None,
              "IN 40h = 05 (bank card's value, wire-AND with SDI's FF)", fails)

        mon(c, "OU 40 01")                          # bank 0, 48KTP out
        ex = mon(c, "EX 4000 +2")
        check(re.search(r"A5\s+5A", ex) is None,
              "OUT 40h,01: 4000 is main memory again (48KTP banked out)", fails)
        inp = mon(c, "IN 40")
        check(re.search(r"\b00\b", inp) is not None,
              "IN 40h = 00 (bank 0)", fails)

        mon(c, "OU 40 20")
        ex = mon(c, "EX 4000 +2")
        check(re.search(r"A5\s+5A", ex) is not None,
              "OUT 40h,20 again: the 48KTP page kept its bytes", fails)
    except Exception as e:  # noqa: BLE001
        check(False, f"exception {e!r}", fails)
    finally:
        p.kill()
        with open(os.path.join(b.OUT, "bus_cdos48.txt"), "w",
                  newline="\n") as f:
            f.write(log + "\n----\n" + "".join(c.text).replace("\r", ""))


def run_overlap(fails):
    print("[bus] overlap: SIO-2 card 2 + TU-ART 1A")
    log = startup_stderr("_bus_overlap")
    m = re.search(r"bus: ports 22-24 decoded by (.*)", log)
    check(m is not None, "warning names ports 22-24", fails)
    check(m is not None and "SIO-2" in m.group(1) and "TU-ART 1A" in m.group(1),
          "warning names both cards", fails)
    check("desc:" not in log, "cards match their descriptors", fails)
    check("control: listening" in log, "machine still starts", fails)


def run_mmu48(fails):
    print("[bus] mmu48: Z80pack MMU + 48KTP")
    log = startup_stderr("_bus_mmu48")
    m = re.search(r"bus: port 40 decoded by (.*)", log)
    check(m is not None and "MMU" in m.group(1) and "SDI" in m.group(1),
          "port 40 overlap warning names MMU and SDI", fails)
    check("desc:" not in log, "cards match their descriptors", fails)
    check("control: listening" in log, "machine still starts", fails)


def main():
    b.stage_runtime()
    os.makedirs(b.OUT, exist_ok=True)
    write_profiles()
    fails = []
    run_cdos48(fails)
    run_overlap(fails)
    run_mmu48(fails)
    print(f"[bus] {'PASS' if not fails else 'FAIL'} "
          f"({len(fails)} failed check(s))")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
