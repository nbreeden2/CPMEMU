#!/usr/bin/env python3
"""One-shot capture driver: display + relay + cpmemu, then analyze.

Starts the real display on a shifted port, inserts relay.py on the card's
normal port, runs a cpmemu profile, waits for the guest to go quiet, tears
everything down and prints the metrics.

    python capture.py --card sdi     --profile sdibench   --log logs/sdi-main.jsonl
    python capture.py --card sdi     --profile sdibench48 --log logs/sdi-48ktp.jsonl
    python capture.py --card dazzler --profile dazbench   --log logs/daz.jsonl

"Quiet" means the relay log has not grown for --quiet-for seconds, which is
how the bench guests signal they are done: every one of them ends by spinning
forever, so the wire falling silent is the end-of-run marker. DAZZLER never
goes quiet (it pushes unconditionally), so a dazzler capture is bounded by
--max-seconds instead.
"""

import argparse
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

CARDS = {
    # card:    (normal port, shifted port, display exe, cpmemu-side label)
    "sdi":     (13752, 13852, os.path.join(ROOT, "sdi-display", "build",
                                           "sdi-display.exe")),
    "dazzler": (13750, 13850, os.path.join(ROOT, "dazzler-display", "build",
                                           "dazzler-display.exe")),
}


def wait_for_quiet(path, quiet_for, max_seconds, poll=0.5):
    """Block until `path` has not grown for quiet_for seconds."""
    start = time.monotonic()
    last_size, last_change = -1, time.monotonic()
    while True:
        time.sleep(poll)
        size = os.path.getsize(path) if os.path.exists(path) else 0
        now = time.monotonic()
        if size != last_size:
            last_size, last_change = size, now
        elapsed = now - start
        if size > 0 and (now - last_change) >= quiet_for:
            print(f"capture: wire quiet for {quiet_for:.0f}s "
                  f"({size} bytes logged, {elapsed:.0f}s elapsed)")
            return
        if elapsed >= max_seconds:
            print(f"capture: hit --max-seconds ({max_seconds}s), "
                  f"{size} bytes logged")
            return


def kill(proc, name):
    """Kill a child and everything it spawned.

    On Windows sys.executable is often a launcher shim that re-execs the real
    interpreter as a child, so terminate() reaps the shim and leaves the relay
    running -- still holding the listen port and still holding unflushed log
    rows. taskkill /T walks the tree.
    """
    if proc is None or proc.poll() is not None:
        return
    if os.name == "nt":
        subprocess.call(["taskkill", "/PID", str(proc.pid), "/T", "/F"],
                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        proc.terminate()
        proc.wait(timeout=5)
    except Exception:
        try:
            proc.kill()
        except Exception:
            pass
    print(f"capture: stopped {name}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--card", choices=sorted(CARDS), required=True)
    ap.add_argument("--profile", required=True, help="cpmemu profile name")
    ap.add_argument("--log", required=True, help="relay .jsonl output path")
    # Must exceed the longest *legitimate* mid-run silence, or the capture
    # stops early. The STATIC phase deliberately idles ~5 s after its single
    # paint, which on the wire is indistinguishable from "the guest is done".
    ap.add_argument("--quiet-for", type=float, default=8.0)
    ap.add_argument("--max-seconds", type=float, default=90.0)
    ap.add_argument("--label", help="label for the metrics report")
    ap.add_argument("--no-analyze", action="store_true")
    ap.add_argument("--keep-payload", action="store_true",
                    help="record span payloads for verify.py (correctness "
                         "runs only - do not use for timing)")
    args = ap.parse_args()

    port, shifted, display_exe = CARDS[args.card]
    log = os.path.abspath(args.log)
    os.makedirs(os.path.dirname(log), exist_ok=True)
    if os.path.exists(log):
        os.remove(log)

    if not os.path.exists(display_exe):
        raise SystemExit(f"display not built: {display_exe}")
    cpmemu_dir = os.path.join(ROOT, "cpmemu", "build")
    cpmemu_exe = os.path.join(cpmemu_dir, "cpmemu.exe")
    if not os.path.exists(cpmemu_exe):
        raise SystemExit(f"cpmemu not built: {cpmemu_exe}")

    display = relay = emu = None
    try:
        print(f"capture: starting {os.path.basename(display_exe)} on {shifted}")
        display = subprocess.Popen([display_exe, str(shifted)],
                                   stdout=subprocess.DEVNULL,
                                   stderr=subprocess.DEVNULL)

        print(f"capture: starting relay {port} -> {shifted}")
        relay = subprocess.Popen(
            [sys.executable, os.path.join(HERE, "relay.py"),
             "--card", args.card, "--listen", str(port),
             "--upstream", str(shifted), "--log", log]
            + (["--keep-payload"] if args.keep_payload else []),
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        # Let the relay bind before cpmemu tries to connect; the card retries
        # on a timer anyway, but this keeps the log free of a reconnect gap.
        time.sleep(1.5)

        print(f"capture: running cpmemu --profile {args.profile}")
        emu = subprocess.Popen([cpmemu_exe, "--profile", args.profile],
                               cwd=cpmemu_dir,
                               stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)

        wait_for_quiet(log, args.quiet_for, args.max_seconds)
    finally:
        kill(emu, "cpmemu")
        time.sleep(0.5)
        kill(relay, "relay")
        kill(display, "display")

    if not args.no_analyze:
        print()
        subprocess.call([sys.executable, os.path.join(HERE, "analyze.py"), log,
                         "--label", args.label or args.profile])


if __name__ == "__main__":
    main()
