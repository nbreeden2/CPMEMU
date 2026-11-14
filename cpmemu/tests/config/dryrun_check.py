"""dryrun_check.py - cpmemu --dry-run against the real thing.

--dry-run (src\\tooling.c) predicts which cards a profile installs without
installing them, by restating io_init's rules. This checks that prediction
against the live MON> CARDS that tests\\boot\\boot_smoke.py captured for each
shipped profile (tests\\boot\\out\\<name>.txt), card by card and port by
port. It also checks the dry run of a broken profile reports exit 2 with
the file and line.

Run boot_smoke.py first (it stages tests\\boot\\rt and writes the
transcripts):

    python tests\\boot\\boot_smoke.py
    python tests\\config\\dryrun_check.py

Exit 0 = every prediction matches. Dev-only tool, not shipped.
"""
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
BOOT = os.path.normpath(os.path.join(HERE, "..", "boot"))
RT = os.path.join(BOOT, "rt")
EXE = os.path.join(RT, "cpmemu.exe")
OUT = os.path.join(BOOT, "out")


def dry_run(*args):
    p = subprocess.run([EXE, "--dry-run", *args], cwd=RT, capture_output=True)
    return p.returncode, json.loads(p.stdout.decode("latin-1"))


def ports_of(text):
    """'02-05 08' -> {2,3,4,5,8}"""
    s = set()
    for tok in text.split():
        a, _, b = tok.partition("-")
        s.update(range(int(a, 16), int(b or a, 16) + 1))
    return s


def live_cards(name):
    """{s100 name: port set} from the transcript's [cards] section, and
    whether the capture is complete (slow consoles can clip its top)."""
    with open(os.path.join(OUT, name + ".txt"), encoding="latin-1") as f:
        t = f.read()
    sect = t[t.rfind("[cards]"):]
    cards = {}
    # "  Cromemco SDI        ports: 80-83  82h=00 (off, ...)": the ports are
    # the leading hex tokens; any status text follows.
    for m in re.finditer(r"^  (\S.*?)\s+ports:\s*"
                         r"((?:[0-9A-F]{2}(?:-[0-9A-F]{2})?)(?: [0-9A-F]{2}"
                         r"(?:-[0-9A-F]{2})?)*)\b(?!h)", sect, re.M):
        cards[m.group(1).strip()] = ports_of(m.group(2))
    complete = re.search(r"CARDS\s*\n\s{2}\S.*ports:", sect) is not None
    return cards, complete


def main():
    fails = []
    # Profile transcripts only: <name>.txt, not <name>.startup.txt / bus_*.
    names = sorted(f[:-4] for f in os.listdir(OUT)
                   if f.endswith(".txt") and "." not in f[:-4]
                   and not f.startswith(("bus_", "_")))
    for name in names:
        rc, d = dry_run("--profile", name)
        want = {}
        for c in d["cards"]:
            want.setdefault(c["s100_name"], set()).update(ports_of(c["ports"]))
        live, complete = live_cards(name)
        bad = []
        for card, ports in live.items():
            if want.get(card) != ports:
                bad.append(f"{card}: live {sorted(ports)} dry-run "
                           f"{sorted(want.get(card, []))}")
        if complete:
            for card in want:
                if card not in live:
                    bad.append(f"{card}: predicted but not installed")
        ok = not bad and rc == 0 and d["exit_code"] == 0 and not d["errors"]
        print(f"[dry] {name:13s} {'ok  ' if ok else 'FAIL'} "
              f"{len(live)} cards{'' if complete else ' (clipped capture)'}")
        for b in bad:
            print("      " + b)
        if not ok:
            fails.append(name)

    # Extra instances and moved cards (profiles from instance_check.py,
    # whose live port maps that script already checks).
    expect = {"_inst_extra": {"SIO2C": "62-65 68", "SIO88C": "58-5B"},
              "_inst_moved": {"DAZZLER": "1E-1F", "D7A": "20-27"}}
    for prof, inst in expect.items():
        if not os.path.exists(os.path.join(RT, "profiles", prof + ".cnf")):
            print(f"[dry] {prof:13s} skip (run tests\\boot\\instance_check.py)")
            continue
        rc, d = dry_run("--profile", prof)
        got = {c["instance"]: c["ports"] for c in d["cards"]}
        ok = rc == 0 and all(got.get(i) == p for i, p in inst.items())
        print(f"[dry] {prof:13s} {'ok  ' if ok else 'FAIL'} "
              + ", ".join(f"{i} {got.get(i)}" for i in inst))
        if not ok:
            fails.append(prof)

    # A broken profile: exit 2, error tied to its file and line.
    bad_cnf = os.path.join(RT, "profiles", "_dry_bad.cnf")
    with open(bad_cnf, "w", newline="\r\n") as f:
        f.write("INCLUDE quiet.cnf\nSIO2B_BASE = 21\n")
    rc, d = dry_run(bad_cnf)
    e = d["errors"][0] if d["errors"] else {}
    ok = (rc == 2 and d["exit_code"] == 2 and e.get("line") == 2 and
          e.get("file", "").endswith("_dry_bad.cnf") and
          "multiple of 10h" in e.get("message", ""))
    print(f"[dry] bad profile   {'ok  ' if ok else 'FAIL'} exit {rc}, {e}")
    if not ok:
        fails.append("bad profile")

    # A FIF diskmap that isn't there: a real start stops with exit 2, so
    # the dry run must say so too (it used to pass).
    nodisk_cnf = os.path.join(RT, "profiles", "_dry_nodisk.cnf")
    with open(nodisk_cnf, "w", newline="\r\n") as f:
        f.write("INCLUDE quiet.cnf\nFIF_DISKMAP = ..\\disks\\nowhere\\diskmap.json\n")
    rc, d = dry_run(nodisk_cnf)
    msgs = [e.get("message", "") for e in d["errors"]]
    ok = (rc == 2 and d["exit_code"] == 2 and
          any("FIF diskmap cannot be loaded" in m and "nowhere" in m for m in msgs))
    print(f"[dry] no diskmap    {'ok  ' if ok else 'FAIL'} exit {rc}, {msgs}")
    if not ok:
        fails.append("no diskmap")

    print(f"[dry] {'PASS' if not fails else 'FAIL'} ({len(fails)} failed)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
