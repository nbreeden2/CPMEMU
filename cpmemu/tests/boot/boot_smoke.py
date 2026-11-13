"""boot_smoke.py - boot each cpmemu profile family and check it reaches its prompt.

Drives build\\cpmemu.exe through its JSON-RPC control port (13760): launches
the profile in its own console, types the boot sequence, waits for each
expected prompt, then captures MON> CARDS (the bus/port map) and shuts the
emulator down. Writes one transcript per profile to tests\\boot\\out\\ so a
run before and after a core change can be diffed.

    python tests\\boot\\boot_smoke.py              all cases
    python tests\\boot\\boot_smoke.py quiet cdos   just these

Exit 0 = every case reached every expected prompt. Companion programs
(displays, players) are NOT started; their cards just go quiet.
Dev-only tool (Python), not shipped.
"""
import json
import os
import re
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))       # cpmemu\
REPO = os.path.normpath(os.path.join(ROOT, ".."))
BUILD_EXE = os.path.join(ROOT, "build", "cpmemu.exe")
# The shipped profiles use the packaged layout (disks\FIF, disks\DCDD,
# disks\CFDC), which the dev build\ folder doesn't have. So the test runs
# from its own runtime folder, laid out like the distribution:
#   rt\cpmemu.exe   fresh copy of build\cpmemu.exe every run
#   rt\profiles\    fresh copy of cpmemu\profiles (the templates under test)
#   rt\rom\         fresh copy of cpmemu\build\rom
#   rt\disks\       copied ONCE from dist\Disks (delete rt\disks to refresh)
RT = os.path.join(HERE, "rt")
EXE = os.path.join(RT, "cpmemu.exe")
OUT = os.path.join(HERE, "out")
PORT = 13760


def stage_runtime():
    import shutil
    os.makedirs(RT, exist_ok=True)
    shutil.copy2(BUILD_EXE, EXE)
    for src, dst in ((os.path.join(ROOT, "profiles"), "profiles"),
                     (os.path.join(ROOT, "build", "rom"), "rom")):
        # Copy over (not delete + recreate): a shell parked in the folder
        # would make the delete fail on Windows.
        shutil.copytree(src, os.path.join(RT, dst), dirs_exist_ok=True)
    disks = os.path.join(RT, "disks")
    if not os.path.exists(disks):
        print("[boot] staging disks from dist\\Disks (first run only) ...")
        shutil.copytree(os.path.join(REPO, "dist", "Disks"), disks)

# (send, expect-regex, timeout-seconds). send=None just waits.
# Prompts: MEMON/80 '>' ; ALTMON '*' ; CP/M 'A>' ; 8MB CP/M 'A0>' ;
# CDOS 'A.' ; Cromix '# '.
CPM_IMSAI = [("GO F800\r", r">", 10), ("BO\r", r"A>", 30),
             ("DIR\r", r"A>", 20)]
CASES = {
    "quiet":        CPM_IMSAI,
    # Without its five companions running, GameNight crawls (~5 chars/s on
    # the console - pre-existing at 1.1), so only boot to A>, no DIR.
    "GameNight":    CPM_IMSAI[:2],
    "dazzler":      CPM_IMSAI,
    "mandel":       CPM_IMSAI,
    "altair":       [("GO F800\r", r"\*", 10), ("BOOT\r", r"A>", 40),
                     ("DIR\r", r"A>", 20)],
    "altair8mb":    [("GO F800\r", r"\*", 10), ("BOOT\r", r"A0>", 40),
                     ("DIR\r", r"A0>", 20)],
    # RDOS 2.52 waits for a RETURN (baud detect) before it prints anything.
    # A leading '~' re-sends the text every 2 s until the pattern appears
    # (the RETURN is lost if it lands before RDOS starts listening).
    "cromemco":     [("GO C000\r", r"C000", 5), ("~\r", r"Preparing", 20),
                     (None, r"A>", 60), ("DIR\r", r"A>", 20)],
    "z1":           [("GO C000\r", r"C000", 5), ("~\r", r"Preparing", 20),
                     (None, r"A>", 60), ("DIR\r", r"A>", 20)],
    "cromemco-sdi": [("GO C000\r", r"C000", 5), ("~\r", r"Preparing", 20),
                     (None, r"A>", 60), ("DIR\r", r"A>", 20)],
    # RDOS 3.08 + SWITCHES=10 (fixed baud): no RETURN needed.
    "cdos":         [("GO C000\r", r"A\.", 60), ("DIR\r", r"A\.", 20)],
    # Cromix: root device 2 (hard disk), unit 0, date, time, login.
    # Answers are sent only when the matching question appears.
    "cromix":       [("GO C000\r", r"major root device number:", 90),
                     ("2\r", r"minor root device number:", 20),
                     ("0\r", r"DATE \(mm/dd/yy\):", 90),
                     ("11/12/26\r", r"(?i)time.*:", 20),
                     ("12:00:00\r", r"(?i)login:", 90),
                     ("system\r", r"# ", 30),
                     ("mount\r", r"# ", 20),
                     # Clean shutdown (5 s countdown) so hd0 isn't left
                     # needing check -s on the next boot.
                     ("shutdown\r", r"System shutdown complete", 40)],
}

# Profiles that fail at the HEAD baseline for reasons unrelated to the change
# under test. Reported as XFAIL; they don't fail the run.
KNOWN_FAIL = {}


class Ctl:
    def __init__(self):
        self.sock = None
        self.buf = b""
        self.rid = 0
        self.text = []          # transcript (console + monitor output)
        self.exited = False

    def connect(self, deadline):
        while time.time() < deadline:
            try:
                self.sock = socket.create_connection(("127.0.0.1", PORT), 1)
                self.sock.settimeout(0.2)
                return True
            except OSError:
                time.sleep(0.2)
        return False

    def _pump(self):
        try:
            data = self.sock.recv(65536)
        except socket.timeout:
            return []
        if not data:
            raise ConnectionError("control port closed")
        self.buf += data
        msgs = []
        while b"\n" in self.buf:
            line, self.buf = self.buf.split(b"\n", 1)
            if line.strip():
                msgs.append(json.loads(line))
        for m in msgs:
            meth = m.get("method")
            if meth in ("console.output", "monitor.output"):
                self.text.append(chr(m["params"]["byte"] & 0x7F))
            elif meth == "monitor.exited":
                self.exited = True
        return msgs

    def rpc(self, method, params=None, timeout=15):
        self.rid += 1
        req = {"jsonrpc": "2.0", "id": self.rid, "method": method,
               "params": params or {}}
        self.sock.sendall((json.dumps(req) + "\n").encode())
        end = time.time() + timeout
        while time.time() < end:
            for m in self._pump():
                if m.get("id") == self.rid:
                    if "error" in m:
                        raise RuntimeError(f"{method}: {m['error']}")
                    return m.get("result")
        raise TimeoutError(method)

    def send(self, s):
        self.rpc("console.input", {"bytes": s.encode("latin-1").hex()})

    def wait_for(self, pattern, start, timeout):
        rx = re.compile(pattern)
        end = time.time() + timeout
        while time.time() < end:
            self._pump()
            if rx.search("".join(self.text)[start:]):
                return True
        return False

    def mark(self):
        return len("".join(self.text))


def no_autostart_profile(name):
    """AUTOSTART profiles boot before the harness can subscribe to console
    output, so the banner and first prompt are lost. Launch a copy with the
    AUTOSTART line removed instead; the case then types GO <addr> itself."""
    src = os.path.join(RT, "profiles", name + ".cnf")
    with open(src, "r", newline="") as f:
        lines = f.readlines()
    kept = [ln for ln in lines
            if not re.match(r"\s*AUTOSTART\s*=", ln, re.IGNORECASE)]
    if len(kept) == len(lines):
        return name
    tname = "_t_" + name
    with open(os.path.join(RT, "profiles", tname + ".cnf"), "w",
              newline="") as f:
        f.writelines(kept)
    return tname


def startup_output(profile, secs=3):
    """Start cpmemu with stdout+stderr piped for a few seconds and return
    what it printed (the startup lines), then kill it."""
    p = subprocess.Popen([EXE, "--profile", profile], cwd=os.path.dirname(EXE),
                         stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT)
    time.sleep(secs)
    p.kill()
    out, _ = p.communicate()
    return out.decode("latin-1", "replace").replace("\r", "")


def run_case(name, steps):
    log = []
    ok = True
    launch = no_autostart_profile(name)
    # Own console (cpmemu needs one), opened minimized WITHOUT focus so the
    # user's typing elsewhere never lands in the emulator mid-test.
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 7                      # SW_SHOWMINNOACTIVE
    # Startup messages ("bus:", "desc:") first, from a short separate run.
    # The boot run below can't capture them: redirecting any one std handle
    # makes Popen hand the child ALL of ours, so cpmemu's console would
    # become our pipe (GameNight then stalls).
    startup = startup_output(launch)
    os.makedirs(OUT, exist_ok=True)
    with open(os.path.join(OUT, name + ".startup.txt"), "w",
              newline="\n") as ef:
        ef.write(startup)
    proc = subprocess.Popen([EXE, "--profile", launch], cwd=os.path.dirname(EXE),
                            creationflags=subprocess.CREATE_NEW_CONSOLE,
                            startupinfo=si)
    c = Ctl()
    try:
        if not c.connect(time.time() + 15):
            return False, "control port never opened"
        c.rpc("events.subscribe",
              {"topics": ["console.output", "monitor.output", "monitor.exited"]})
        for send, expect, tmo in steps:
            m = c.mark()
            repeat = send is not None and send.startswith("~")
            if repeat:
                send = send[1:]
            if send is not None:
                time.sleep(0.3)
                c.send(send)
            if expect is None:              # plain wait, no pattern
                end = time.time() + tmo
                while time.time() < end:
                    c._pump()
                log.append(f"[step] wait {tmo}s")
                continue
            if repeat:
                end = time.time() + tmo
                hit = False
                while not hit and time.time() < end:
                    hit = c.wait_for(expect, m, 2)
                    if not hit:
                        c.send(send)
            else:
                hit = c.wait_for(expect, m, tmo)
            log.append(f"[step] send={send!r} expect={expect!r} -> "
                       f"{'OK' if hit else 'TIMEOUT'}")
            if not hit:
                ok = False
                break
        # Port map: break into MON> and list the cards.
        time.sleep(0.5)
        st = c.rpc("monitor.state")
        if not st.get("in_monitor"):
            c.rpc("monitor.break")
            c.wait_for(r"MON>", c.mark(), 5)
        m = c.mark()
        c.send("CARDS\r")
        c.wait_for(r"MON>\s*$", m, 10)
        cards = "".join(c.text)[m:]
        log.append("[cards]\n" + cards.replace("\r", ""))
        try:
            c.rpc("emulator.shutdown", timeout=3)
        except Exception:
            pass
    except Exception as e:  # noqa: BLE001
        ok = False
        log.append(f"[error] {e!r}")
    finally:
        try:
            proc.wait(timeout=8)
        except subprocess.TimeoutExpired:
            proc.kill()
            log.append("[note] killed (no clean exit)")
        desc = [ln.rstrip() for ln in startup.splitlines()
                if ln.startswith("desc:")]
        if desc:
            # A card claimed ports its descriptor (card_desc.c) doesn't list.
            ok = False
            log.extend(desc)
        os.makedirs(OUT, exist_ok=True)
        with open(os.path.join(OUT, name + ".txt"), "w", newline="\n") as f:
            f.write("".join(c.text).replace("\r", "") + "\n\n")
            f.write("\n".join(log) + "\n")
    return ok, log[-2] if len(log) > 1 else (log[0] if log else "")


def main():
    names = sys.argv[1:] or list(CASES)
    if not os.path.exists(BUILD_EXE):
        print(f"[boot] {BUILD_EXE} not found - run build.bat")
        return 2
    stage_runtime()
    fails = 0
    xfails = 0
    for n in names:
        t0 = time.time()
        ok, last = run_case(n, CASES[n])
        if n in KNOWN_FAIL:
            tag = "XPASS (known-fail now passes!)" if ok else "XFAIL"
            print(f"[boot] {n:13s} {tag}  ({time.time() - t0:5.1f}s)  "
                  f"{KNOWN_FAIL[n]}")
            xfails += 1
            continue
        print(f"[boot] {n:13s} {'PASS' if ok else 'FAIL'}  "
              f"({time.time() - t0:5.1f}s)"
              + ("" if ok else "  " + last.splitlines()[0]))
        fails += 0 if ok else 1
    print(f"[boot] {len(names) - fails - xfails} passed, {fails} failed, "
          f"{xfails} known-fail; transcripts in {OUT}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
