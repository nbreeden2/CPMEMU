"""fif_timing.py - FIF disk timing against the arithmetic (DISK_DISPLAY.md 12).

Boots the default profile (CPU_SPEED = 4) with FIF_TIMING = on, then pauses
CP/M and times single FIF commands by CPU cycles: a little program in the
TPA hands the FIF a DD and spins on its result byte, as the BIOS does, and
a breakpoint stops it when the result arrives. With CPU_SPEED set the model
clock is cpu.cycles, so time spent paused between commands doesn't count.

Checks, with the generic 8" drive (360 rpm = 166.7 ms a turn, 26 sectors
= 6.41 ms each, 10 ms a track):
  - a seek from track 0 to 76 and one sector: 760 ms + rotation (0..1 turn)
    + one sector;
  - track 2 read in CP/M's skew-6 order: 6 sectors' turn for each (7 at the
    one wrap), about 6 turns (~1 s) for the 25 after the first;
  - switching timing off with a command pending completes it at once;
  - a timed read returns the same bytes as an untimed one.
Also prints how long the BO boot took, timed and untimed.

    python tests\\timing\\fif_timing.py
"""
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "boot"))
import boot_smoke as bs  # noqa: E402

MHZ = 4
REV_MS = 60000 / 360
SEC_MS = REV_MS / 26
SKEW6 = [1, 7, 13, 19, 25, 5, 11, 17, 23, 3, 9, 15, 21,
         2, 8, 14, 20, 26, 6, 12, 18, 24, 4, 10, 16, 22]

PROG, DD, DMA, DONE = 0x0100, 0x0180, 0x0200, 0x0119
CODE = bytes([
    0x3E, 0x10, 0xD3, 0xFD,             # MVI A,10h / OUT FDh   DD address:
    0x3E, DD & 0xFF, 0xD3, 0xFD,        # MVI A,lo  / OUT FDh
    0x3E, DD >> 8, 0xD3, 0xFD,          # MVI A,hi  / OUT FDh
    0xAF,                               # XRA A
    0x32, (DD + 1) & 0xFF, (DD + 1) >> 8,   # STA DD+1  (result = 0)
    0xD3, 0xFD,                         # OUT FDh   (go)
    0x3A, (DD + 1) & 0xFF, (DD + 1) >> 8,   # 0112: LDA DD+1
    0xB7,                               # ORA A
    0xCA, 0x12, 0x01,                   # JZ 0112h
    0xC3, 0x19, 0x01,                   # 0119: JMP $ (breakpoint)
])


def profile(timing):
    src = os.path.join(bs.RT, "profiles", "default.cnf")
    with open(src, newline="") as f:
        lines = [ln for ln in f.readlines()
                 if not re.match(r"\s*AUTOSTART\s*=", ln, re.I)]
    name = "_tm_fif_" + ("on" if timing else "off")
    with open(os.path.join(bs.RT, "profiles", name + ".cnf"), "w", newline="") as f:
        f.write(f"FIF_TIMING = {'on' if timing else 'off'}\r\n")
        f.writelines(lines)
    return name


def launch(name):
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 7                              # minimised, no focus
    p = subprocess.Popen([bs.EXE, "--profile", name, "--no-autostart"],
                         cwd=bs.RT, creationflags=subprocess.CREATE_NEW_CONSOLE,
                         startupinfo=si)
    c = bs.Ctl()
    if not c.connect(time.time() + 15):
        p.kill()
        raise RuntimeError("control port never opened")
    c.rpc("events.subscribe", {"topics": ["console.output"]})
    return p, c


def boot(c):
    """GO F800, BO to A>. Returns the BO time in seconds."""
    m = c.mark()
    c.send("GO F800\r")
    if not c.wait_for(r">", m, 10):
        raise RuntimeError("no MEMON prompt")
    time.sleep(0.3)
    m = c.mark()
    t0 = time.time()
    c.send("BO\r")
    if not c.wait_for(r"A>", m, 90):
        raise RuntimeError("no A> after BO")
    return time.time() - t0


def run_dd(c, unit, cmd, trk, sec, during=None):
    """One FIF command; returns (ms by cycles, result byte)."""
    c.rpc("memory.write", {"addr": DD, "bytes": bytes(
        [(cmd << 4) | unit, 0, 0, trk, sec, DMA & 0xFF, DMA >> 8]).hex()})
    c0 = c.rpc("cpu.state")["cycles"]
    c.send("GO %04X\r" % PROG)                    # from MON>; the bp brings it back
    if during:
        during()
    end = time.time() + 20
    while time.time() < end:
        st = c.rpc("cpu.state")
        if st["pc"] == DONE and c.rpc("monitor.state")["in_monitor"]:
            break
        time.sleep(0.02)
    else:
        dd = c.rpc("memory.read", {"addr": DD, "len": 7})["bytes"]
        raise RuntimeError(f"DD {trk}/{sec} never finished: pc {st['pc']:04X}, "
                           f"DD {dd}, {c.rpc('disk.timing.get')}, "
                           f"monitor {c.rpc('monitor.state')}")
    res = int(c.rpc("memory.read", {"addr": DD + 1, "len": 1})["bytes"][:2], 16)
    return (st["cycles"] - c0) / (MHZ * 1000), res


def read_sector(c):
    return c.rpc("memory.read", {"addr": DMA, "len": 128})["bytes"]


def setup(c):
    m = c.mark()
    c.rpc("monitor.break")
    c.wait_for(r"MON>", m, 5)
    c.rpc("memory.write", {"addr": PROG, "bytes": CODE.hex()})
    c.rpc("bp.set", {"addr": DONE})


def shutdown(p, c):
    try:
        c.rpc("emulator.shutdown", timeout=3)
    except Exception:  # noqa: BLE001
        pass
    try:
        p.wait(timeout=8)
    except subprocess.TimeoutExpired:
        p.kill()


def main():
    bs.stage_runtime()
    errs = []

    # Untimed: the boot time, and the reference sector bytes.
    p, c = launch(profile(False))
    try:
        t_off = boot(c)
        setup(c)
        ms, res = run_dd(c, 1, 2, 2, 7)
        ref = read_sector(c)
        print(f"[fif] untimed read 2/7: {ms:.2f} ms, result {res:02X}")
        if res != 1 or ms > 1:
            errs.append(f"untimed read took {ms:.2f} ms, result {res:02X}")
    finally:
        shutdown(p, c)

    p, c = launch(profile(True))
    try:
        t_on = boot(c)
        print(f"[fif] BO to A>: {t_off:.1f} s untimed, {t_on:.1f} s timed")
        if t_on < t_off + 1:
            errs.append("the timed boot was not slower")
        setup(c)

        run_dd(c, 1, 2, 0, 1)                         # head to track 0, loaded
        ms, res = run_dd(c, 1, 2, 76, 1)
        lo, hi = 760 + SEC_MS, 760 + REV_MS + SEC_MS + 3
        print(f"[fif] seek 0 -> 76 + one sector: {ms:.1f} ms (want {lo:.0f}-{hi:.0f})")
        if not lo <= ms <= hi or res != 1:
            errs.append(f"seek 0->76: {ms:.1f} ms, result {res:02X}")

        times = []
        for s in SKEW6:
            ms, res = run_dd(c, 1, 2, 2, s)
            if res != 1:
                errs.append(f"track 2 sector {s}: result {res:02X}")
            times.append(ms)
            if s == 7:
                if read_sector(c) != ref:
                    errs.append("timed read of 2/7 returned different bytes")
        rest = sum(times[1:])
        want = (24 * 6 + 7) * SEC_MS
        print(f"[fif] track 2, skew 6: first {times[0]:.0f} ms (seek 76 -> 2), "
              f"other 25 {rest:.0f} ms = {rest / REV_MS:.2f} turns (want {want:.0f})")
        if abs(rest - want) > 25 * 3:
            errs.append(f"skew-6 track: {rest:.0f} ms, want {want:.0f} +- 75")

        # Off with one pending: it finishes at once.
        def switch_off():
            time.sleep(0.05)
            c.rpc("disk.timing.set", {"on": False, "card": "FIF"})
        ms, res = run_dd(c, 1, 2, 76, 1, during=switch_off)
        print(f"[fif] timing off mid-seek: done after {ms:.0f} ms, result {res:02X}")
        if ms > 400 or res != 1:
            errs.append(f"switch off mid-seek: {ms:.0f} ms, result {res:02X}")
        ms, res = run_dd(c, 1, 2, 0, 1)
        if ms > 1 or res != 1:
            errs.append(f"after switching off, a read still took {ms:.1f} ms")
    finally:
        shutdown(p, c)

    for e in errs:
        print(f"[fif]   FAIL: {e}")
    print(f"[fif] {'PASS' if not errs else 'FAIL'}")
    return 1 if errs else 0


if __name__ == "__main__":
    sys.exit(main())
