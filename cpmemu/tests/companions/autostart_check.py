"""autostart_check.py - Linux: cpmemu starts each display program, the
links come up, and the programs close when cpmemu stops (LINUX_PORT.md
phase 2, COMPANIONS.md sections 6 and 7).

Runs everything on a private, hidden X server (Xvfb), so no window appears
on the desktop, with SDL audio on its dummy driver. Three runs from
cpmemu/build/:

  GameNight            stopped by SIGTERM   dazzler, sdi, d7a, front panel, tek
  GameNight            killed by SIGKILL    the same; they must close anyway
  default + DISKVIEW   QUIT (control port)  front panel, disk-display

Both profiles are copied with FIF_DISKMAP pointed at the ZEXALL test's map
(tests/cpu/diskmap.json, disks tracked in git), so the check needs no
dist/Disks and runs on a fresh clone (GitHub Actions).

    python3 cpmemu/tests/companions/autostart_check.py

Needs Xvfb and xwininfo (packages xvfb, x11-utils) and the display
programs built (cmake --build). Exit 0 = pass. Dev-only tool, not shipped.
"""
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD = os.path.normpath(os.path.join(HERE, "..", "..", "build"))
PROFILES = os.path.join(BUILD, "profiles")
XDISP = ":97"
CONTROL = 13760

ENV = dict(os.environ, DISPLAY=XDISP, SDL_VIDEO_DRIVER="x11", SDL_AUDIO_DRIVER="dummy")
ENV.pop("WAYLAND_DISPLAY", None)

# program -> text its window title shows once linked to cpmemu (None: the
# title doesn't say; it is only checked to be running)
GAMENIGHT = {
    "dazzler-display": "DAZZLER - off",
    "sdi-display": "SDI - off",
    "d7a-player": None,
    "frontpanel-display": "front panel - cpmemu",
    "tek-display": "Tek 4010 - connected",
}
DISKVIEW = {
    "frontpanel-display": "front panel - cpmemu",
    "disk-display": None,
}


def titles():
    out = subprocess.run(["xwininfo", "-root", "-tree"], env=ENV,
                         capture_output=True, text=True).stdout
    return [l.split('"')[1] for l in out.splitlines()
            if l.count('"') >= 2 and "has no name" not in l]


def children(pid):
    out = subprocess.run(["ps", "--ppid", str(pid), "-o", "pid=,comm="],
                         capture_output=True, text=True).stdout
    return {int(l.split()[0]): l.split()[1] for l in out.splitlines() if l.strip()}


def alive(pid):
    try:
        with open(f"/proc/{pid}/stat") as f:
            return f.read().rsplit(") ", 1)[1][0] != "Z"
    except FileNotFoundError:
        return False


def quit_by_control_port():
    with socket.create_connection(("127.0.0.1", CONTROL), 3) as s:
        s.sendall((json.dumps({"jsonrpc": "2.0", "id": 1,
                               "method": "emulator.shutdown", "params": {}}) + "\n").encode())
        time.sleep(0.5)


def run(profile, want, stop):
    print(f"[autostart] {profile}, stopped by {stop}")
    out = tempfile.TemporaryFile()
    p = subprocess.Popen(["./cpmemu", "--profile", profile], cwd=BUILD, env=ENV,
                         stdin=subprocess.DEVNULL, stdout=out,
                         stderr=subprocess.STDOUT)
    ok = True
    kids = {}
    try:
        # wait (up to 20 s) for every program to start and every link to come up
        end = time.time() + 20
        while time.time() < end:
            kids = children(p.pid)
            names = set(kids.values())
            ts = titles()
            if all(w[:15] in names for w in want) and \
               all(t is None or any(t in x for x in ts) for t in want.values()):
                break
            time.sleep(0.5)
        names = set(kids.values())
        ts = titles()
        for w, t in want.items():
            started = w[:15] in names            # ps shows 15 characters
            linked = t is None or any(t in x for x in ts)
            print(f"  {w:20s} {'started' if started else 'NOT STARTED'}"
                  f"{'' if t is None else (', linked' if linked else ', NOT LINKED')}")
            ok &= started and linked
    finally:
        if stop == "SIGTERM":
            p.send_signal(signal.SIGTERM)
        elif stop == "SIGKILL":
            p.send_signal(signal.SIGKILL)
        else:
            try:
                quit_by_control_port()
            except OSError as e:
                print(f"  control port: {e}")
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()
            print("  cpmemu did not exit")
            ok = False
    end = time.time() + 5
    while time.time() < end and any(alive(k) for k in kids):
        time.sleep(0.1)
    left = sorted(kids[k] for k in kids if alive(k))
    for k in kids:
        if alive(k):
            os.kill(k, signal.SIGKILL)
    print(f"  cpmemu exit {p.returncode}; still running after 5 s: {left or 'none'}")
    if not ok or left:
        out.seek(0)
        text = out.read().decode("latin-1", "replace").replace("\r", "")
        print("  cpmemu output (end):\n    " + "\n    ".join(text.splitlines()[-25:]))
    out.close()
    return ok and not left


def main():
    if sys.platform != "linux":
        print("[autostart] Linux only")
        return 0
    for tool in ("Xvfb", "xwininfo"):
        if not shutil.which(tool):
            print(f"[autostart] {tool} not found (apt install xvfb x11-utils)")
            return 2
    if not os.path.exists(os.path.join(BUILD, "cpmemu")):
        print(f"[autostart] {BUILD}/cpmemu not built")
        return 2
    xvfb = subprocess.Popen(["Xvfb", XDISP, "-screen", "0", "1920x1080x24",
                             "-nolisten", "tcp"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    made = []

    def profile(name, src, extra=""):
        with open(os.path.join(PROFILES, src + ".cnf"), newline="") as f:
            body = f.read()
        # Replace the profile's own FIF_DISKMAP; extra lines go after "[]",
        # which leaves any [section] the file ends in.
        body = re.sub(r"(?mi)^\s*FIF_DISKMAP\s*=.*$",
                      "FIF_DISKMAP = ../../tests/cpu/diskmap.json", body)
        path = os.path.join(PROFILES, name + ".cnf")
        with open(path, "w", newline="") as f:
            f.write(body + "\r\n[]\r\n" + extra)
        made.append(path)
        return name

    try:
        time.sleep(1.5)
        gn = profile("_ac_gn", "GameNight")
        disk = profile("_ac_disk", "default",
                       "DISKVIEW = on\r\nDISKVIEW_AUTOSTART = on\r\n")
        results = [run(gn, GAMENIGHT, "SIGTERM"),
                   run(gn, GAMENIGHT, "SIGKILL"),
                   run(disk, DISKVIEW, "QUIT")]
    finally:
        xvfb.terminate()
        for path in made:
            if os.path.exists(path):
                os.remove(path)
    ok = all(results)
    print(f"[autostart] {'PASS' if ok else 'FAIL'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
