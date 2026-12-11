"""speed_check.py - the measured CPU speed (speed_meter.c).

Runs a copy of build/cpmemu.exe in tests/speed/rt/ with a tiny ROM that
loops forever, and checks:
  - cpu.state "mhz" matches the CLOCK setting (4 MHz and 2 MHz throttled)
    and is far above it with CLOCK 0 (unlimited), and "mhz_set" is the setting
  - a 2 s pause is not counted as running (the speed stays right after it)
  - MON> CLOCK prints the setting and the measured speed
  - a loop polling console status (IN 03, as CP/M does waiting for a key)
    runs fast with stdin a real console: the console is asked at most once
    a millisecond (tty_rx_ready), not on every poll

Run: python cpmemu/tests/speed/speed_check.py   (exit 0 = all pass)
"""
import json
import os
import shutil
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
CPMEMU = os.path.dirname(os.path.dirname(HERE))
EXE = os.path.join(CPMEMU, "build", "cpmemu.exe")
RT = os.path.join(HERE, "rt")
PORT = 13863

# 0000: LD HL,8000 / LD B,0 / loop: LD A,(HL) / ADD A,(HL) / LD (HL),A /
#       INC HL / DJNZ loop / JP 0000   - a mix of instruction lengths
ROM = ":0E00000021008006007E86772310FAC30000E0\n:00000001FF\n"

# 0000: IN A,(03) / JP 0000   - poll console status forever
POLL = ":05000000DB03C300005A\n:00000001FF\n"

fails = 0


def check(cond, what):
    global fails
    print(("PASS  " if cond else "FAIL  ") + what)
    if not cond:
        fails += 1


class Ctl:
    def __init__(self, proc):
        for _ in range(50):
            if proc.poll() is not None:
                out = proc.stdout.read().decode("latin-1") if proc.stdout else ""
                raise RuntimeError("cpmemu exited:\n" + out)
            try:
                self.s = socket.create_connection(("127.0.0.1", PORT), timeout=5)
                break
            except OSError:
                time.sleep(0.1)
        else:
            raise RuntimeError("control port did not open")
        self.f = self.s.makefile("rb")
        self.id = 0

    def call(self, method, params=None):
        self.id += 1
        req = {"jsonrpc": "2.0", "id": self.id, "method": method}
        if params is not None:
            req["params"] = params
        self.s.sendall((json.dumps(req) + "\n").encode())
        while True:
            msg = json.loads(self.f.readline())
            if msg.get("id") == self.id:
                return msg.get("result")


def start(speed, autostart=True, rom="loop.hex", console=False):
    with open(os.path.join(RT, "profiles", "spd.cnf"), "w") as f:
        f.write("ROM = ..\\%s\n" % rom +
                ("AUTOSTART = 0000\n" if autostart else "") +
                "CONTROL_PORT = %d\nCPU_SPEED = %d\n" % (PORT, speed))
    env = dict(os.environ, CPMEMU_DOCS_NOOPEN="1")
    exe = [os.path.join(RT, "cpmemu.exe"), "--profile", "spd"]
    if console:     # a console of its own, with no window (CREATE_NO_WINDOW)
        p = subprocess.Popen(exe, cwd=RT, env=env, creationflags=0x08000000,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        p = subprocess.Popen(exe, cwd=RT, stdin=subprocess.PIPE,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             env=env)
    return p, Ctl(p)


def stop(p, c):
    try:
        c.call("emulator.shutdown")
    except Exception:
        pass
    try:
        out = p.communicate(timeout=10)[0]
    except subprocess.TimeoutExpired:
        p.kill()
        out = p.communicate()[0]
    return out.decode("latin-1") if out else ""


def near(v, want):
    return v is not None and abs(v - want) / want < 0.03


def main():
    shutil.rmtree(RT, ignore_errors=True)
    os.makedirs(os.path.join(RT, "profiles"))
    shutil.copy2(EXE, os.path.join(RT, "cpmemu.exe"))
    with open(os.path.join(RT, "loop.hex"), "w") as f:
        f.write(ROM)
    with open(os.path.join(RT, "poll.hex"), "w") as f:
        f.write(POLL)

    # --- throttled to 4 MHz -------------------------------------------
    p, c = start(4)
    time.sleep(3.2)
    st = c.call("cpu.state")
    check(near(st.get("mhz"), 4.0), "CLOCK 4: mhz %.3f near 4" % (st.get("mhz") or 0))
    check(st.get("mhz_set") == 4, "CLOCK 4: mhz_set = 4")
    c.call("cpu.pause")
    time.sleep(2.0)
    c.call("cpu.run")
    time.sleep(0.5)
    st = c.call("cpu.state")
    check(near(st.get("mhz"), 4.0),
          "a 2 s pause is not counted: mhz %.3f near 4" % (st.get("mhz") or 0))

    # MON> CLOCK, CLOCK 2, then the measured speed at 2 MHz
    c.call("monitor.break")
    time.sleep(0.5)
    p.stdin.write(b"CLOCK\r")
    p.stdin.flush()
    time.sleep(0.3)
    p.stdin.write(b"CLOCK 2\rGO\r")
    p.stdin.flush()
    time.sleep(3.5)
    st = c.call("cpu.state")
    check(near(st.get("mhz"), 2.0), "CLOCK 2: mhz %.3f near 2" % (st.get("mhz") or 0))
    check(st.get("mhz_set") == 2, "CLOCK 2: mhz_set = 2")
    out = stop(p, c)
    check("CPU speed: 4 MHz" in out, "MON> CLOCK shows the setting")
    check("Measured:  4.0" in out or "Measured:  3.9" in out,
          "MON> CLOCK shows the measured speed")

    # --- unlimited ----------------------------------------------------
    p, c = start(0, autostart=False)       # waits at MON>, never runs
    time.sleep(1.0)
    st = c.call("cpu.state")
    check(st.get("mhz") is None, "mhz is null while the CPU has not run")
    stop(p, c)
    p, c = start(0)
    time.sleep(1.5)
    st = c.call("cpu.state")
    check(st.get("mhz") is not None and st["mhz"] > 20,
          "CLOCK 0: mhz %.0f well above any real clock" % (st.get("mhz") or 0))
    check(st.get("mhz_set") == 0, "CLOCK 0: mhz_set = 0")
    stop(p, c)

    # --- console status polling, stdin a real console -------------------
    p, c = start(0, rom="poll.hex", console=True)
    time.sleep(1.5)
    st = c.call("cpu.state")
    check(st.get("mhz") is not None and st["mhz"] > 100,
          "console polling at CLOCK 0: mhz %.0f (was ~10 when every poll "
          "asked the console)" % (st.get("mhz") or 0))
    stop(p, c)

    print("\n%s" % ("ALL PASS" if not fails else "%d FAILED" % fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
