"""instance_check.py - multi-instance cards and _BASE keys (PROFILE_EDITOR.md §7).

Uses the boot_smoke runtime folder (tests\\boot\\rt). Writes throw-away
_inst_*.cnf profiles into rt\\profiles and checks:

  1. extra    SIO2C at block 60 and SIO88C at base 58 install beside the
              stock cards; MON> CARDS lists their ports; a byte written to
              SIO2C's chA data port (62) reaches its file backend; no
              "desc:" or "bus:" lines.
  2. moved    DAZZLER_BASE = 1E and the legacy alias D7A_PORT_BASE = 20
              move those cards (CARDS: 1E-1F, 20-27).
  3. errors   impossible or incomplete settings stop cpmemu with exit 2
              and a message naming the key: SIO2B_BASE 21 (not a block),
              SIO2C on without a base, two SIO-2s on one block,
              D7A_BASE 1C (not an 8-port block).
  4. snapshot emulator.save + emulator.restore with four SIO-2 slots
              (snapshot format v2) round-trips; the card still works.

    python tests\\boot\\instance_check.py
Exit 0 = all checks pass. Dev-only tool.
"""
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import boot_smoke as b  # noqa: E402
from bus_check import check, mon, startup_stderr  # noqa: E402

SIO2C_FILE = "_inst_sio2c.txt"

PROFILES = {
    "_inst_extra": ("INCLUDE quiet.cnf\n"
                    "SIO2C = on\nSIO2C_BASE = 60\n"
                    f"SIO2C_CHA = file:{SIO2C_FILE}\n"
                    "SIO88C = on\nSIO88C_BASE = 58\n"
                    "SIO88C_CHA = file:_inst_sio88c.txt\n"),
    "_inst_moved": ("INCLUDE quiet.cnf\n"
                    "DAZZLER = on\nDAZZLER_BASE = 1E\n"
                    "D7A = on\nD7A_PORT_BASE = 20\n"),
    "_inst_err_block": "INCLUDE quiet.cnf\nSIO2B_BASE = 21\n",
    "_inst_err_nobase": ("INCLUDE quiet.cnf\nSIO2C = on\n"
                         "SIO2C_CHA = file:_inst_x.txt\n"),
    "_inst_err_dup": ("INCLUDE quiet.cnf\nSIO2B = on\nSIO2B_BASE = 00\n"
                      "SIO2B_CHA = file:_inst_x.txt\n"),
    "_inst_err_d7a": "INCLUDE quiet.cnf\nD7A = on\nD7A_BASE = 1C\n",
}


def write_profiles():
    for name, body in PROFILES.items():
        with open(os.path.join(b.RT, "profiles", name + ".cnf"), "w",
                  newline="\r\n") as f:
            f.write("# instance_check.py throw-away profile\n" + body)


def run_to_exit(profile, timeout=15):
    p = subprocess.Popen([b.EXE, "--profile", profile], cwd=b.RT,
                         stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT)
    try:
        out, _ = p.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        p.kill()
        out, _ = p.communicate()
        return None, out.decode("latin-1", "replace")
    return p.returncode, out.decode("latin-1", "replace")


def launch(profile):
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 7
    p = subprocess.Popen([b.EXE, "--profile", b.no_autostart_profile(profile)],
                         cwd=b.RT, creationflags=subprocess.CREATE_NEW_CONSOLE,
                         startupinfo=si)
    c = b.Ctl()
    c.connect(time.time() + 15)
    c.rpc("events.subscribe", {"topics": ["console.output", "monitor.output"]})
    st = c.rpc("monitor.state")
    if not st.get("in_monitor"):
        c.rpc("monitor.break")
    c.wait_for(r"MON>", 0, 5)
    return p, c


def stop(p, c):
    try:
        c.rpc("emulator.shutdown", timeout=3)
    except Exception:  # noqa: BLE001
        pass
    try:
        p.wait(timeout=8)
    except subprocess.TimeoutExpired:
        p.kill()


def run_extra(fails):
    print("[inst] extra: SIO2C @ block 60 + SIO88C @ 58")
    log = startup_stderr("_inst_extra")
    check("desc:" not in log, "cards match their descriptors", fails)
    check("bus:" not in log, "no overlap warning", fails)
    out = os.path.join(b.RT, SIO2C_FILE)
    if os.path.exists(out):
        os.remove(out)
    p, c = launch("_inst_extra")
    try:
        cards = mon(c, "CARDS")
        check(re.search(r"SIO-2\s+ports:.*\b62-65 68\b", cards) is not None,
              "CARDS: SIO-2 also at 62-65 68", fails)
        check(re.search(r"SIO-2\s+ports:\s*02-05 08\b", cards) is not None,
              "CARDS: SIO2 still at 02-05 08", fails)
        check(re.search(r"88-2SIO\s+ports:.*\b58-5B\b", cards) is not None,
              "CARDS: 88-2SIO at 58-5B", fails)
        mon(c, "OU 62 41")
        mon(c, "OU 62 42")
    finally:
        stop(p, c)
    data = open(out, "rb").read() if os.path.exists(out) else b""
    check(data == b"AB", f"OUT 62h reached SIO2C's chA file (got {data!r})",
          fails)


def run_moved(fails):
    print("[inst] moved: DAZZLER_BASE 1E, D7A_PORT_BASE 20 (alias)")
    log = startup_stderr("_inst_moved")
    check("desc:" not in log, "cards match their descriptors", fails)
    p, c = launch("_inst_moved")
    try:
        cards = mon(c, "CARDS")
        check(re.search(r"DAZZLER\s+ports:\s*1E-1F", cards) is not None,
              "CARDS: Dazzler at 1E-1F", fails)
        check(re.search(r"D\+7AIO\s+ports:\s*20-27", cards) is not None,
              "CARDS: D+7A at 20-27", fails)
    finally:
        stop(p, c)


def run_errors(fails):
    print("[inst] errors: impossible / incomplete settings exit 2")
    cases = [
        ("_inst_err_block", r"SIO2B_BASE 21: must be a multiple of 10h"),
        ("_inst_err_nobase", r"SIO2C is on but has no SIO2C_BASE"),
        ("_inst_err_dup", r"SIO2 and SIO2B are both at base 00"),
        ("_inst_err_d7a", r"D7A_BASE 1C: must be a multiple of 08h"),
    ]
    for prof, rx in cases:
        rc, out = run_to_exit(prof)
        check(rc == 2 and re.search(rx, out) is not None,
              f"{prof}: exit 2 + '{rx}' (rc={rc})", fails)


def run_snapshot(fails):
    print("[inst] snapshot: save + restore with the 4-slot SIO-2 layout")
    snap = os.path.join(b.RT, "_inst.snap")
    out = os.path.join(b.RT, SIO2C_FILE)
    if os.path.exists(out):
        os.remove(out)
    p, c = launch("_inst_extra")
    try:
        r1 = c.rpc("emulator.save", {"path": snap})
        check(isinstance(r1, dict) and os.path.exists(snap),
              "emulator.save wrote a snapshot", fails)
        r2 = c.rpc("emulator.restore", {"path": snap})
        check(isinstance(r2, dict), "emulator.restore accepted it", fails)
        mon(c, "OU 62 43")
    finally:
        stop(p, c)
    data = open(out, "rb").read() if os.path.exists(out) else b""
    check(data == b"C", f"SIO2C still works after restore (got {data!r})",
          fails)


def main():
    b.stage_runtime()
    os.makedirs(b.OUT, exist_ok=True)
    write_profiles()
    fails = []
    run_extra(fails)
    run_moved(fails)
    run_errors(fails)
    run_snapshot(fails)
    print(f"[inst] {'PASS' if not fails else 'FAIL'} "
          f"({len(fails)} failed check(s))")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
