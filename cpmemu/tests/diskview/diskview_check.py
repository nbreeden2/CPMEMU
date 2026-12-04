"""diskview_check.py - DISK_DISPLAY.md phase 2: the wire to disk-display.

Stands in for disk-display (wire.py's listener on 13795), boots profiles
with DISKVIEW = on through boot_smoke's harness, and checks what cpmemu
sent: HELLO names the right controllers, DRIVES lists the drives, and the
ACTIVITY records (plus the ones counted as dropped) add up to the totals
MON> DISK reports. Then checks the 10.1 rule with --dry-run: with
FIF = fdcserver, or no disk controller, DISKVIEW is refused with a reason.

    python tests\\diskview\\diskview_check.py [case ...]
Needs build\\cpmemu.exe (build.bat). Port 13795 must be free (no
disk-display running).
"""
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "boot"))
sys.path.insert(0, HERE)
import boot_smoke as bs  # noqa: E402
import wire  # noqa: E402

# case -> controllers HELLO must name (wire ids: 0 FIF, 1 DCDD, 2 CFDC, 3 WDI)
CASES = {
    "default":   {0},
    "altair":    {1},
    "altair8mb": {1},
    "cromemco":  {2},
    "cromix":    {2, 3},
}

# cases run again with one controller's *_TIMING key set in the profile
TIMING_CASES = [("default", "FIF")]


def make_profile(name, extra):
    """rt\\profiles\\_dv_<name>.cnf: `extra` lines, then the profile. At the
    top, so they can't land inside one of the profile's [SECTION]s."""
    src = os.path.join(bs.RT, "profiles", name + ".cnf")
    with open(src, "r", newline="") as f:
        text = f.read()
    tname = "_dv_" + name
    with open(os.path.join(bs.RT, "profiles", tname + ".cnf"), "w", newline="") as f:
        f.write("".join(x + "\r\n" for x in extra) + text)
    return tname


def check_case(name, want_ctrls, lst, timing_key=None):
    """timing_key: a controller name whose *_TIMING key the profile sets
    (e.g. "FIF" -> FIF_TIMING = on)."""
    extra = ["DISKVIEW = on"]
    if timing_key:
        extra.append(f"{timing_key}_TIMING = on")
    tname = make_profile(name, extra)
    if timing_key:
        tname_t = tname + "_t"
        os.replace(os.path.join(bs.RT, "profiles", tname + ".cnf"),
                   os.path.join(bs.RT, "profiles", tname_t + ".cnf"))
        tname = tname_t
        bs.TIMING_ON.add(tname)
    bs.CASES[tname] = bs.CASES[name]
    first = len(lst.sessions)
    ok, last = bs.run_case(tname, bs.CASES[tname])
    errs = [] if ok else [f"boot failed: {last}"]
    errs += lst.errors
    lst.errors.clear()

    # The startup-message run connects too; the boot run is the busiest.
    # (With timing on every session streams ACTIVITY, so count records.)
    sess = max(lst.sessions[first:], default=[],
               key=lambda s: (sum(len(f.get("recs", [])) for f in s), len(s)))
    if not sess:
        return errs + ["cpmemu never connected to the listener"]
    types = [f["type"] for f in sess]
    if types[:3] != ["HELLO", "DRIVES", "TIMING"]:
        errs.append(f"first frames {types[:3]}, want HELLO, DRIVES, TIMING")
    hello = sess[0] if sess[0]["type"] == "HELLO" else {"version": 0, "ctrls": []}
    if hello["version"] != 1:
        errs.append(f"HELLO version {hello['version']}")
    got = {c for c, _ in hello["ctrls"]}
    if got != want_ctrls:
        errs.append(f"HELLO controllers {sorted(got)}, want {sorted(want_ctrls)}")

    drives = [f for f in sess if f["type"] == "DRIVES"][-1]["drives"]
    if not any(d["flags"] & 1 for d in drives):
        errs.append("DRIVES: no mounted drive")
    for d in drives:
        if d["ctrl"] not in want_ctrls:
            errs.append(f"DRIVES: {d['label']} on controller {d['ctrl']}")

    acts = [f for f in sess if f["type"] == "ACTIVITY"]
    recs = [r for a in acts for r in a["recs"]]
    sent = len(recs) + sum(a["dropped"] for a in acts)
    for r in recs:
        if r["ctrl"] not in want_ctrls or r["op"] not in (1, 2, 3):
            errs.append(f"bad record {r}")
            break
    for a in acts:
        if len(a["heads"]) != len(drives):
            errs.append(f"ACTIVITY has {len(a['heads'])} heads for {len(drives)} drives")
            break

    # Timing (FIF only): FIF drives have a model speed, others 0; angles
    # are FFFF while timing is off and turn while it is on. boot_smoke's
    # MON> TIMING checks switch it on and off during the run.
    fif = 0 in want_ctrls
    for d in drives:
        want_rpm = (360, 3000) if d["ctrl"] == 0 else (0,)
        if d["rpm"] not in want_rpm:
            errs.append(f"DRIVES: {d['label']} rpm {d['rpm']}")
    timing, seen_on, angles = 0, False, []
    for f in sess:
        if f["type"] == "TIMING":
            timing = f["on"]
            seen_on |= bool(timing)
        elif f["type"] == "ACTIVITY":
            live = [a for _, a in f["heads"] if a != 0xFFFF]
            if not timing and live:
                errs.append(f"angles {live} sent with timing off")
                break
            if timing and f["heads"]:
                if not live:
                    errs.append("timing on but every angle is FFFF")
                    break
                angles.append(live[0])
    if fif and not seen_on:
        errs.append("no TIMING 1 frame (MON> TI ON / the profile key)")
    elif not fif and seen_on:
        errs.append("TIMING 1 sent without a FIF")
    elif timing_key and len(set(angles)) < 2:
        # Only checked when timing was on through the boot: under MON> the
        # CPU stands still, and with CPU_SPEED set so does the model clock.
        errs.append(f"timing on, but the disks did not turn: {angles[:8]}")
    tfr = [f["on"] for f in sess if f["type"] == "TIMING"]
    if tfr[:1] != [1 if timing_key else 0]:
        errs.append(f"first TIMING frame {tfr[:1]}, want {1 if timing_key else 0}")
    if timing != 0:                         # boot_smoke ends with every one off
        errs.append(f"last TIMING frame {timing}")

    # The last record of each drive puts its head there.
    if acts and recs:
        final = acts[-1]["heads"]
        lastcyl = {}
        for r in recs:
            lastcyl[(r["ctrl"], r["unit"])] = r["cyl"]
        for i, d in enumerate(drives):
            want = lastcyl.get((d["ctrl"], d["unit"]))
            if want is not None and i < len(final) and final[i][0] != want:
                # A seek after the last access is legal (CP/M homes the
                # head), so only note it.
                print(f"[diskview]   note: {d['label']} head {final[i][0]}, last access cyl {want}")

    # Every access since the connection reached the wire (records + dropped)
    # and MON> DISK counted the same ones.
    with open(os.path.join(bs.OUT, tname + ".txt")) as f:
        m = re.search(r"Totals: (\d+) reads, (\d+) writes, (\d+) formats", f.read())
    total = sum(int(x) for x in m.groups()) if m else -1
    if sent != total:
        errs.append(f"wire carried {sent} accesses ({len(recs)} records + "
                    f"{sent - len(recs)} dropped), MON> DISK counted {total}")
    print(f"[diskview]   {name}: {len(acts)} ACTIVITY frames, {len(recs)} records, "
          f"{sent - len(recs)} dropped, {len(drives)} drives; MON> DISK total {total}")
    return errs


def dry_run(profile):
    p = subprocess.run([bs.EXE, "--dry-run", "--profile", profile],
                       cwd=bs.RT, capture_output=True)
    return json.loads(p.stdout.decode("latin-1"))


def check_rule():
    """DISK_DISPLAY.md 10.1, through --dry-run."""
    errs = []
    cases = [
        ("fdcserver", ["FIF = fdcserver"],
         "FIF = fdcserver"),
        ("nodisk", [], "no disk controller"),
        ("internal", ["FIF = internal"], None),
    ]
    for tag, keys, why in cases:
        tname = "_dv_rule_" + tag
        with open(os.path.join(bs.RT, "profiles", tname + ".cnf"), "w", newline="") as f:
            f.write("".join(x + "\r\n" for x in
                            ["ROM = ..\\rom\\memon80.hex"] + keys +
                            ["DISKVIEW = on", "DISKVIEW_AUTOSTART = on"]))
        d = dry_run(tname)
        blocked = {b["card"]: b["reason"] for b in d.get("blocked", [])}
        comp = [c for c in d["companions"] if c["id"] == "DISKVIEW"]
        warn = [w["message"] for w in d["warnings"] if "DISKVIEW" in w["message"]]
        if why:
            if why not in blocked.get("DISKVIEW", ""):
                errs.append(f"{tag}: blocked = {blocked}, want a reason with '{why}'")
            if not comp or comp[0]["startable"]:
                errs.append(f"{tag}: disk-display companion should not be startable")
            if not any(why in w for w in warn):
                errs.append(f"{tag}: no DISKVIEW warning naming '{why}' ({warn})")
        else:
            if "DISKVIEW" in blocked:
                errs.append(f"{tag}: blocked although FIF = internal: {blocked}")
            if not comp or not comp[0]["startable"] or "--port 13795" not in comp[0]["command"]:
                errs.append(f"{tag}: companion {comp}")
        print(f"[diskview]   rule {tag}: {'refused: ' + blocked.get('DISKVIEW', '') if why else 'allowed'}")
    return errs


def main():
    names = sys.argv[1:] or list(CASES)
    bs.stage_runtime()
    fails = 0
    errs = check_rule()
    print(f"[diskview] rule (10.1)  {'PASS' if not errs else 'FAIL'}")
    for e in errs:
        print(f"[diskview]   {e}")
    fails += bool(errs)

    lst = wire.Listener()
    try:
        for n in names:
            errs = check_case(n, CASES[n], lst)
            print(f"[diskview] {n:10s} {'PASS' if not errs else 'FAIL'}")
            for e in errs:
                print(f"[diskview]   {e}")
            fails += bool(errs)
        # A profile that sets a *_TIMING key starts with that timing on.
        for n, key in TIMING_CASES:
            if n not in names:
                continue
            errs = check_case(n, CASES[n], lst, key)
            print(f"[diskview] {n + '+' + key:10s} {'PASS' if not errs else 'FAIL'}")
            for e in errs:
                print(f"[diskview]   {e}")
            fails += bool(errs)
    finally:
        lst.close()
    print(f"[diskview] {fails} failed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
