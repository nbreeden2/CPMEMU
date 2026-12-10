"""panel_check.py - the cpmemu side of the graphical front panel
(FRONT_PANEL.md, Phase 2: lights).

Plays the part of frontpanel-display: listens on a test port, lets cpmemu
connect, and reads its HELLO / LIGHTS frames while cpmemu runs a tiny
"kill the bit" loop (ROM at 0100, AUTOSTART 0100, OUT FFh to the CP-A).

Checks:
  hello     HELLO carries protocol 1 and the model name
  running   RUN lit, WAIT dark; every cycle is in page 01xx or the
            OUT FFh cycle at FFFF, so A8 is fully lit and A9-A14 dark
  status    M1 / MEMR / WO lit (fetches dominate); OUT dimly lit
  datout    the programmed-output lights show one lit bit (active low)
  stop      control cpu.pause -> WAIT lit, RUN dark, address lights = PC
            exactly, data lights = the byte at PC; the CPU stays put
  run       control cpu.run -> RUN lit again, PC moving
  reconnect the display going away doesn't stop cpmemu; it reconnects
  cromemco  FRONTPANEL_MODEL = cromemco: HELLO says so, and status bit 2
            is the 4 MHZ light (dark at CPU_SPEED 2, lit at 0 = unlimited)

    python tests\\panel\\panel_check.py
Exit 0 = all checks pass. Dev-only tool; uses ports 13861 (control) and
13886 (panel) so it can run beside a normal cpmemu.
"""
import json
import os
import shutil
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
EXE = os.path.join(REPO, "build", "cpmemu.exe")
RT = os.path.join(HERE, "rt")
CTL_PORT = 13861
PANEL_PORT = 13886

L_ADDR, L_DATA, L_STAT, L_DOUT = 0, 16, 24, 32
L_RUN, L_WAIT, L_INTE, L_HOLD, L_PROT = 40, 41, 42, 43, 44
PST_WO, PST_STACK, PST_OUT, PST_M1, PST_MEMR = 0x02, 0x04, 0x10, 0x20, 0x80

# 0100: kill-the-bit style loop: rotate one bit through OUT FFh with a
# delay loop between steps. Everything lives in page 01xx.
LOOP = bytes([
    0x06, 0x01,             # 0100 MVI B,01
    0x78,                   # 0102 MOV A,B
    0x2F,                   # 0103 CMA          (LEDs are active low)
    0xD3, 0xFF,             # 0104 OUT FF
    0x78,                   # 0106 MOV A,B
    0x07,                   # 0107 RLC
    0x47,                   # 0108 MOV B,A
    0x21, 0x00, 0x08,       # 0109 LXI H,0800
    0x2B,                   # 010C DCX H
    0x7C,                   # 010D MOV A,H
    0xB5,                   # 010E ORA L
    0xC2, 0x0C, 0x01,       # 010F JNZ 010C
    0xC3, 0x02, 0x01,       # 0112 JMP 0102
])

fails = 0


def check(cond, what):
    global fails
    print(("  ok   " if cond else "  FAIL ") + what)
    if not cond:
        fails += 1


def ihex(data, addr):
    out = []
    for i in range(0, len(data), 16):
        chunk = data[i:i + 16]
        a = addr + i
        rec = [len(chunk), a >> 8, a & 0xFF, 0] + list(chunk)
        out.append(":" + "".join(f"{b:02X}" for b in rec) + f"{(-sum(rec)) & 0xFF:02X}")
    out.append(":00000001FF")
    return "\n".join(out) + "\n"


def stage(extra, cpa=True):
    os.makedirs(os.path.join(RT, "profiles"), exist_ok=True)
    for e in os.listdir(os.path.join(RT, "profiles")):
        os.remove(os.path.join(RT, "profiles", e))
    shutil.copy2(EXE, os.path.join(RT, "cpmemu.exe"))
    with open(os.path.join(RT, "loop.hex"), "w") as f:
        f.write(ihex(LOOP, 0x0100))
    with open(os.path.join(RT, "profiles", "_panel.cnf"), "w") as f:
        f.write("ROM = ..\\loop.hex\nAUTOSTART = 0100\n"
                f"CONTROL_PORT = {CTL_PORT}\n"
                + ("CPA = on\n" if cpa else "") + "FRONTPANEL = on\n"
                f"FRONTPANEL_DISPLAY = 127.0.0.1:{PANEL_PORT}\n" + extra)


class Display:
    """The display's side of the link: listen, accept, read frames."""

    def __init__(self):
        self.ls = socket.socket()
        self.ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.ls.bind(("127.0.0.1", PANEL_PORT))
        self.ls.listen(1)
        self.ls.settimeout(8)
        self.c = None
        self.buf = b""

    def accept(self):
        self.c, _ = self.ls.accept()
        self.c.settimeout(0.2)
        self.buf = b""

    def frames(self, secs):
        out, end = [], time.time() + secs
        while time.time() < end:
            try:
                d = self.c.recv(65536)
                if not d:
                    break
                self.buf += d
            except socket.timeout:
                pass
            while len(self.buf) >= 3:
                n = self.buf[1] | (self.buf[2] << 8)
                if len(self.buf) < 3 + n:
                    break
                out.append((self.buf[0], self.buf[3:3 + n]))
                self.buf = self.buf[3 + n:]
        return out

    def drop(self):
        if self.c:
            self.c.close()
        self.c = None

    def close(self):
        self.drop()
        self.ls.close()


class Ctl:
    def __init__(self):
        end = time.time() + 8
        while True:
            try:
                self.s = socket.create_connection(("127.0.0.1", CTL_PORT), 1)
                break
            except OSError:
                if time.time() > end:
                    raise
                time.sleep(0.2)
        self.s.settimeout(5)
        self.buf, self.rid = b"", 0

    def rpc(self, method, params=None):
        self.rid += 1
        self.s.sendall((json.dumps({"jsonrpc": "2.0", "id": self.rid, "method": method,
                                    "params": params or {}}) + "\n").encode())
        while True:
            while b"\n" not in self.buf:
                self.buf += self.s.recv(65536)
            line, self.buf = self.buf.split(b"\n", 1)
            m = json.loads(line)
            if m.get("id") == self.rid:
                return m.get("result")


def lights(frames):
    return [p for t, p in frames if t == 0x02 and len(p) >= 45]


def avg(ls, i):
    return sum(f[i] for f in ls) / max(1, len(ls))


def bits_of(f, base, n):
    return sum((1 << b) for b in range(n) if f[base + b] == 255)


def start(extra, cpa=True):
    stage(extra, cpa)
    disp = Display()
    log = open(os.path.join(RT, "cpmemu.log"), "w")
    proc = subprocess.Popen([os.path.join(RT, "cpmemu.exe"), "--profile", "_panel"],
                            cwd=RT, stdin=subprocess.PIPE, stdout=log, stderr=log)
    disp.accept()
    return disp, proc, log


def stop(disp, proc, log):
    disp.close()
    proc.kill()
    proc.wait()
    log.close()


SW = {"examine": 1, "deposit": 2, "reset": 3, "run": 4, "step": 5, "power": 6, "protect": 7}
DOWN, UP, CENTRE = 0, 1, 2


def press(disp, name, pos, release=True):
    """The display's side of clicking a switch: SWITCH frames to cpmemu."""
    disp.c.sendall(bytes([0x83, 2, 0, SW[name], pos]))
    if release and name != "power":
        time.sleep(0.05)
        disp.c.sendall(bytes([0x83, 2, 0, SW[name], CENTRE]))
    time.sleep(0.25)


def toggles(disp, v):
    disp.c.sendall(bytes([0x82, 2, 0, v & 0xFF, v >> 8]))
    time.sleep(0.15)


def mem(ctl, addr, n=1):
    return bytes.fromhex(ctl.rpc("memory.read", {"addr": addr, "len": n})["bytes"])


def last_lights(disp, secs=0.4):
    ls = lights(disp.frames(secs))
    return ls[-1] if ls else None


def switches_and_power():
    """Phase 3: the panel's switches and power drive the machine."""
    print("[panel] switches and power")
    disp, proc, log = start("FRONTPANEL_MODEL = imsai\nCPU_SPEED = 2\nSWITCHES = 5A\n"
                            "RAM_SEED = 12345\n")
    try:
        fr = disp.frames(0.6)
        sset = [p for t, p in fr if t == 0x03]
        pw = [p for t, p in fr if t == 0x04]
        check(sset and (sset[0][0] | sset[0][1] << 8) >> 8 == 0x5A,
              "on connect: SWITCH_SET carries SWITCHES = 5A on the high toggles")
        check(pw and pw[0][0] == 1, "on connect: POWER on")
        ctl = Ctl()

        press(disp, "run", DOWN)                                   # STOP
        st = ctl.rpc("panel.state")
        c1 = ctl.rpc("cpu.state")["cycles"]; time.sleep(0.2)
        check(st["stopped"] and ctl.rpc("cpu.state")["cycles"] == c1, "STOP holds the CPU")

        toggles(disp, 0x0200)
        press(disp, "examine", UP)
        f = last_lights(disp)
        check(ctl.rpc("cpu.state")["pc"] == 0x0200 and bits_of(f, L_ADDR, 16) == 0x0200,
              "EXAMINE: PC and address lights = toggles (0200)")
        toggles(disp, 0x00AB)
        press(disp, "deposit", UP)
        press(disp, "deposit", DOWN)
        check(mem(ctl, 0x0200, 2) == b"\xAB\xAB" and ctl.rpc("cpu.state")["pc"] == 0x0201,
              "DEPOSIT, DEPOSIT NEXT: AB at 0200 and 0201, PC 0201")
        f = last_lights(disp)
        check(bits_of(f, L_DATA, 8) == 0xAB, "data lights show the deposited byte")
        press(disp, "examine", DOWN)
        check(ctl.rpc("cpu.state")["pc"] == 0x0202, "EXAMINE NEXT: PC 0202")
        toggles(disp, 0x0100)
        press(disp, "examine", UP)
        press(disp, "step", UP)
        check(ctl.rpc("cpu.state")["pc"] == 0x0102, "SINGLE STEP runs one instruction (MVI B: 0100 -> 0102)")
        check(ctl.rpc("panel.state")["stopped"], "still stopped after the step")

        # SINGLE STEP is one machine cycle per press (FRONT_PANEL.md 8.3):
        # 0200 IN FF / OUT FF / JMP 0200. The sense switches (high
        # toggles) are 02 from the EXAMINE address, so IN reads 02.
        ctl.rpc("memory.write", {"addr": 0x0200, "bytes": "dbffd3ffc30002"})
        toggles(disp, 0x0200)
        press(disp, "examine", UP)
        M1F, RD, INP, OUT = (PST_M1 | PST_MEMR | PST_WO, PST_MEMR | PST_WO,
                             0x40 | PST_WO, PST_OUT)
        walk = [(0x0201, 0xFF, RD), (0xFFFF, 0x02, INP),
                (0x0202, 0xD3, M1F), (0x0203, 0xFF, RD), (0xFFFF, 0x02, OUT),
                (0x0204, 0xC3, M1F), (0x0205, 0x00, RD), (0x0206, 0x02, RD),
                (0x0200, 0xDB, M1F)]
        got = []
        for _ in walk:
            press(disp, "step", UP)
            f = last_lights(disp)
            got.append((bits_of(f, L_ADDR, 16), bits_of(f, L_DATA, 8), bits_of(f, L_STAT, 8)))
        check(got == walk, "SINGLE STEP walks the machine cycles: " +
              " ".join(f"{a:04X}:{d:02X}/{s:02X}" for a, d, s in got))
        check(ctl.rpc("cpu.state")["pc"] == 0x0200, "after the walk: PC back at 0200")
        press(disp, "step", UP)
        st = ctl.rpc("panel.state")
        check(ctl.rpc("cpu.state")["pc"] == 0x0202 and st["step_cycle"] == 1 and st["step_cycles"] == 3,
              "a new instruction runs on its first press (IN: cycle 1 of 3, PC 0202)")
        toggles(disp, 0x0200)
        press(disp, "examine", UP)
        f = last_lights(disp)
        check(ctl.rpc("panel.state")["step_cycles"] == 0 and bits_of(f, L_ADDR, 16) == 0x0200
              and bits_of(f, L_STAT, 8) == M1F, "EXAMINE ends a walk part way through")

        # Sense switches + HALT: IN FF / STA 0310 / HLT at 0300
        ctl.rpc("memory.write", {"addr": 0x0300, "bytes": "dbff321003" + "76"})
        toggles(disp, 0x0300)
        press(disp, "examine", UP)
        toggles(disp, 0xC300)
        press(disp, "run", UP)
        time.sleep(0.3)
        cs = ctl.rpc("cpu.state")
        check(mem(ctl, 0x0310)[0] == 0xC3, f"IN FFh reads the high toggles (got {mem(ctl, 0x0310)[0]:02X})")
        check(cs["halted"] and not ctl.rpc("monitor.state")["in_monitor"],
              "HALT with a panel: halted, no MON>")
        f = last_lights(disp)
        check(f[L_STAT + 3] == 255 and f[L_RUN] == 255, "HLTA and RUN lit")

        press(disp, "reset", UP, release=False)
        f = last_lights(disp)
        check(ctl.rpc("panel.state")["reset_held"] and bits_of(f, L_ADDR, 16) == 0xFFFF,
              "RESET held: CPU held, bus lights all on")
        press(disp, "reset", CENTRE, release=False)
        time.sleep(0.2)
        cs = ctl.rpc("cpu.state")
        check(not cs["halted"] and 0x0100 <= cs["pc"] <= 0x0114,
              f"RESET released: running from AUTOSTART 0100 (PC {cs['pc']:04X})")

        press(disp, "power", DOWN)
        fr = disp.frames(0.4)
        c1 = ctl.rpc("cpu.state")["cycles"]; time.sleep(0.2)
        c2 = ctl.rpc("cpu.state")["cycles"]
        check(any(t == 0x04 and p[0] == 0 for t, p in fr), "POWER off: display told")
        check(all(sum(f) == 0 for f in lights(fr)[-3:]), "POWER off: every light dark")
        check(c1 == c2, "POWER off: CPU held")
        ctl.rpc("cpu.run")
        fr = disp.frames(0.4)
        check(any(t == 0x04 and p[0] == 1 for t, p in fr) and mem(ctl, 0x0310)[0] == 0xC3,
              "cpu.run wakes the panel without a reset (RAM kept)")

        press(disp, "power", DOWN)
        press(disp, "power", UP)
        a = mem(ctl, 0x4000, 16)
        check(mem(ctl, 0x0100) == bytes([LOOP[0]]) and a != bytes(16),
              "POWER on: ROM reloaded, RAM random")
        cs = ctl.rpc("cpu.state")
        check(0x0100 <= cs["pc"] <= 0x0114, "POWER on with AUTOSTART: running from 0100")
        press(disp, "power", DOWN)
        press(disp, "power", UP)
        check(mem(ctl, 0x4000, 16) == a, "RAM_SEED: the same random RAM each power-on")

        r = ctl.rpc("cpu.reset")
        check(r["pc"] == 0x0100, "cpu.reset lands on AUTOSTART (0100)")

        ctl.rpc("panel.press", {"switch": "run", "position": "down"})
        ctl.rpc("panel.press", {"switch": "run", "position": "centre"})
        check(ctl.rpc("panel.state")["stopped"], "panel.press RUN down stops the CPU")
        ctl.rpc("panel.press", {"toggles": 0x1234})
        fr = disp.frames(0.4)
        check(any(t == 0x03 and (p[0] | p[1] << 8) == 0x1234 for t, p in fr),
              "panel.press toggles: the display's toggles follow")

        ctl.rpc("monitor.break")
        time.sleep(0.4)
        check(ctl.rpc("monitor.state")["in_monitor"], "MON> open")
        press(disp, "run", UP)
        time.sleep(0.4)
        check(not ctl.rpc("monitor.state")["in_monitor"] and not ctl.rpc("panel.state")["stopped"],
              "RUN at MON> types GO: monitor closed, CPU running")
    finally:
        stop(disp, proc, log)


def altair_and_z1():
    """Phase 4: the Altair's upside-down switches, PROTECT, sense switches
    without CPA = on, no programmed output; the Z-1 behaves as the IMSAI."""
    print("[panel] altair")
    disp, proc, log = start("FRONTPANEL_MODEL = altair\nCPU_SPEED = 2\n", cpa=False)
    try:
        fr = disp.frames(0.8)
        hello = [p for t, p in fr if t == 0x01]
        check(hello and hello[0][1:] == b"altair", "HELLO altair")
        ls = lights(fr)[2:]
        check(ls and all(f[L_DOUT:L_DOUT + 8] == bytes(8) for f in ls),
              "no programmed-output lights (the Altair has none)")
        ctl = Ctl()
        press(disp, "run", UP)                                     # Altair: STOP is up
        check(ctl.rpc("panel.state")["stopped"], "RUN/STOP up = STOP")
        toggles(disp, 0x0100)
        press(disp, "examine", UP)
        press(disp, "step", DOWN)
        check(ctl.rpc("cpu.state")["pc"] == 0x0100, "SINGLE STEP down does nothing")
        press(disp, "step", UP)
        check(ctl.rpc("cpu.state")["pc"] == 0x0102, "SINGLE STEP up steps")

        toggles(disp, 0x2000)
        press(disp, "examine", UP)
        press(disp, "protect", UP)
        f = last_lights(disp)
        check(f[L_PROT] == 255, "PROTECT: PROT light on")
        toggles(disp, 0x0055)
        press(disp, "deposit", UP)
        check(mem(ctl, 0x2000)[0] != 0x55, "protected block refuses DEPOSIT")
        press(disp, "protect", DOWN)
        press(disp, "deposit", UP)
        f = last_lights(disp)
        check(f[L_PROT] == 0 and mem(ctl, 0x2000)[0] == 0x55,
              "UNPROTECT: PROT light off, DEPOSIT lands")

        # sense switches with no CPA = on: IN FF / STA 0310 / HLT at 0300
        ctl.rpc("memory.write", {"addr": 0x0300, "bytes": "dbff32100376"})
        toggles(disp, 0x0300)
        press(disp, "examine", UP)
        toggles(disp, 0xA500)
        press(disp, "run", DOWN)                                   # Altair: RUN is down
        time.sleep(0.3)
        check(not ctl.rpc("panel.state")["stopped"], "RUN/STOP down = RUN")
        check(mem(ctl, 0x0310)[0] == 0xA5, "IN FFh reads the sense switches without CPA = on")

        press(disp, "power", UP)                                   # Altair: off is up
        check(not ctl.rpc("panel.state")["power"], "POWER up = off")
        press(disp, "power", DOWN)
        check(ctl.rpc("panel.state")["power"], "POWER down = on")
    finally:
        stop(disp, proc, log)
    with open(os.path.join(RT, "cpmemu.log")) as f:
        check("[LEDs" not in f.read(), "OUT FFh prints nothing on the Altair")

    print("[panel] cromemco Z-1 switches")
    disp, proc, log = start("FRONTPANEL_MODEL = cromemco\nCPU_SPEED = 2\n")
    try:
        disp.frames(0.5)
        ctl = Ctl()
        press(disp, "run", DOWN)
        check(ctl.rpc("panel.state")["stopped"], "Z-1: RUN/STOP down = STOP (as the IMSAI)")
        toggles(disp, 0x0100)
        press(disp, "examine", UP)
        f = last_lights(disp)
        check(bits_of(f, L_ADDR, 16) == 0x0100 and f[L_WAIT] == 255, "Z-1: EXAMINE 0100, WAIT lit")
        press(disp, "run", UP)
        check(not ctl.rpc("panel.state")["stopped"], "Z-1: RUN up = RUN")
    finally:
        stop(disp, proc, log)


def main():
    if not os.path.exists(EXE):
        print("panel_check: build cpmemu first")
        return 2

    print("[panel] imsai: hello, running lights")
    disp, proc, log = start("FRONTPANEL_MODEL = imsai\nCPU_SPEED = 2\n")
    try:
        fr = disp.frames(1.5)
        hello = [p for t, p in fr if t == 0x01]
        check(hello and hello[0][0] == 1 and hello[0][1:] == b"imsai", f"HELLO v1 imsai ({hello[:1]})")
        ls = lights(fr)
        check(len(ls) >= 25, f"about 30 LIGHTS frames a second (got {len(ls)} in 1.5 s)")
        ls = ls[3:]
        check(avg(ls, L_RUN) == 255 and avg(ls, L_WAIT) == 0, "RUN lit, WAIT dark")
        check(avg(ls, L_ADDR + 8) == 255, f"A8 fully lit (page 01xx and FFFF) ({avg(ls, L_ADDR + 8):.0f})")
        check(all(avg(ls, L_ADDR + b) < 20 for b in range(9, 15)),
              "A9-A14 dark: " + " ".join(f"{avg(ls, L_ADDR + b):.0f}" for b in range(9, 15)))
        st = {n: avg(ls, L_STAT + b) for n, b in
              (("M1", 5), ("MEMR", 7), ("WO", 1), ("OUT", 4), ("STACK", 2), ("HLTA", 3))}
        check(st["M1"] > 150 and st["MEMR"] == 255 and st["WO"] > 200,
              f"M1 / MEMR / WO lit ({st['M1']:.0f} / {st['MEMR']:.0f} / {st['WO']:.0f})")
        check(st["OUT"] < 10 and st["STACK"] == 0 and st["HLTA"] == 0,
              f"OUT dim, STACK and HLTA dark ({st['OUT']:.1f} / {st['STACK']:.0f} / {st['HLTA']:.0f})")
        one_lit = [f for f in ls if sorted(f[L_DOUT:L_DOUT + 8]) == [0] * 7 + [255]]
        check(len(one_lit) > len(ls) // 2, "programmed output shows one lit bit")
        check(avg(ls, L_INTE) == 0 and avg(ls, L_HOLD) == 0, "INTE and HOLD dark")

        print("[panel] stop / run via the control port")
        ctl = Ctl()
        ctl.rpc("cpu.pause")
        time.sleep(0.3)
        pc1 = ctl.rpc("cpu.state")["pc"]
        fr = lights(disp.frames(0.6))
        pc2 = ctl.rpc("cpu.state")["pc"]
        f = fr[-1]
        check(pc1 == pc2, f"CPU holds while stopped (PC {pc1:04X} -> {pc2:04X})")
        check(f[L_WAIT] == 255 and f[L_RUN] == 0, "stopped: WAIT lit, RUN dark")
        check(bits_of(f, L_ADDR, 16) == pc2, f"address lights = PC ({bits_of(f, L_ADDR, 16):04X} vs {pc2:04X})")
        check(bits_of(f, L_DATA, 8) == LOOP[pc2 - 0x100], "data lights = the byte at PC")
        check(bits_of(f, L_STAT, 8) == PST_M1 | PST_MEMR | PST_WO, "status lights: M1 MEMR WO")
        ctl.rpc("cpu.run")
        time.sleep(0.3)
        fr = lights(disp.frames(0.5))
        pc3 = ctl.rpc("cpu.state")["pc"]
        check(fr and fr[-1][L_RUN] == 255 and fr[-1][L_WAIT] == 0, "running again: RUN lit")
        # PC is sampled between 4096-instruction batches and the delay
        # loop is 4 instructions, so watch the cycle count instead.
        c1 = ctl.rpc("cpu.state")["cycles"]
        time.sleep(0.2)
        c2 = ctl.rpc("cpu.state")["cycles"]
        check(c2 > c1, f"CPU running (cycles {c1} -> {c2})")

        print("[panel] display goes away and comes back")
        disp.drop()
        time.sleep(0.5)
        alive = ctl.rpc("cpu.state") is not None
        check(alive and proc.poll() is None, "cpmemu keeps running without the display")
        disp.ls.settimeout(6)
        disp.accept()
        fr = disp.frames(0.8)
        check(any(t == 0x01 for t, _ in fr) and len(lights(fr)) > 5, "reconnects: HELLO + LIGHTS again")
    finally:
        stop(disp, proc, log)
    with open(os.path.join(RT, "cpmemu.log")) as f:
        txt = f.read()
    check("frontpanel: connected" in txt and "display disconnected" in txt,
          "console notes the connect and disconnect")
    i = txt.find("frontpanel: connected")
    j = txt.find("display disconnected")
    check(0 <= i < j and "[LEDs" not in txt[i:j],
          "no [LEDs] console lines while the panel shows them")
    check("[LEDs" in txt[j:], "[LEDs] lines come back while the display is away")

    switches_and_power()
    altair_and_z1()

    print("[panel] cromemco: 4 MHZ light")
    for speed, want in ((2, 0), (0, 255)):
        disp, proc, log = start(f"FRONTPANEL_MODEL = cromemco\nCPU_SPEED = {speed}\n")
        try:
            fr = disp.frames(0.8)
            hello = [p for t, p in fr if t == 0x01]
            ls = lights(fr)[2:]
            if speed == 2:
                check(hello and hello[0][1:] == b"cromemco", "HELLO cromemco")
            check(ls and all(f[L_STAT + 2] == want for f in ls),
                  f"CPU_SPEED {speed}: 4 MHZ light {'lit' if want else 'dark'}")
        finally:
            stop(disp, proc, log)

    print(f"[panel] {'PASS' if fails == 0 else 'FAIL'} ({fails} failed check(s))")
    return 0 if fails == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
