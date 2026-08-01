#!/usr/bin/env python3
"""End-to-end correctness proof for the SDI shadow diff.

Runs the main-memory benchmark guest, then - while cpmemu is still live -
reads the emulator's actual framebuffer (main memory 0x4000-0xFFFF) over
the control port and compares it byte-for-byte against the image
reconstructed from everything the display was sent.

If the diff engine ever suppresses a byte that really changed, the two
disagree. This is ground truth, not a differential against another run:
it needs no "before" binary and no knowledge of what the guest drew.

    python verify_live.py

Uses the sdibench (main-memory) profile because the SDI's source there is
plain main memory, which memory.read can return directly.
"""

import json
import os
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
FB_BASE, FB_SIZE = 0x4000, 0xC000
CONTROL_PORT = 13760
LOG = os.path.join(HERE, "logs", "verify-live.jsonl")


def rpc(sock, method, params, rid=1):
    """Send one request and return its reply.

    The control port also emits a greeting and asynchronous event
    notifications, so the reply has to be picked out by id rather than
    assumed to be the next line on the socket.
    """
    req = {"jsonrpc": "2.0", "id": rid, "method": method, "params": params}
    sock.sendall((json.dumps(req) + "\n").encode())
    buf = b""
    while True:
        while b"\n" not in buf:
            chunk = sock.recv(1 << 20)
            if not chunk:
                raise SystemExit("control port closed mid-reply")
            buf += chunk
        line, buf = buf.split(b"\n", 1)
        line = line.strip()
        if not line:
            continue
        msg = json.loads(line.decode())
        if msg.get("id") == rid:
            return msg


def wait_quiet(path, quiet_for=8.0, max_seconds=90.0):
    start = time.monotonic()
    last_size, last_change = -1, time.monotonic()
    while True:
        time.sleep(0.5)
        size = os.path.getsize(path) if os.path.exists(path) else 0
        now = time.monotonic()
        if size != last_size:
            last_size, last_change = size, now
        if size > 0 and now - last_change >= quiet_for:
            return
        if now - start >= max_seconds:
            return


def replay(path):
    fb = bytearray(FB_SIZE)
    touched = bytearray(FB_SIZE)
    spans = 0
    with open(path) as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            r = json.loads(line)
            if r.get("cmd") != 0x04 or "data" not in r:
                continue
            off = r.get("off", 0)
            raw = bytes.fromhex(r["data"])
            fb[off:off + len(raw)] = raw
            for i in range(off, min(off + len(raw), FB_SIZE)):
                touched[i] = 1
            spans += 1
    return fb, touched, spans


def kill(proc):
    if proc is None or proc.poll() is not None:
        return
    if os.name == "nt":
        subprocess.call(["taskkill", "/PID", str(proc.pid), "/T", "/F"],
                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        proc.terminate()
        proc.wait(timeout=5)
    except Exception:
        pass


def main():
    os.makedirs(os.path.dirname(LOG), exist_ok=True)
    if os.path.exists(LOG):
        os.remove(LOG)

    disp = relay = emu = None
    mem = None
    try:
        disp = subprocess.Popen(
            [os.path.join(ROOT, "sdi-display", "build", "sdi-display.exe"),
             "13852"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        relay = subprocess.Popen(
            [sys.executable, os.path.join(HERE, "relay.py"), "--card", "sdi",
             "--listen", "13752", "--upstream", "13852", "--log", LOG,
             "--keep-payload"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1.5)

        emu_dir = os.path.join(ROOT, "cpmemu", "build")
        emu = subprocess.Popen(
            [os.path.join(emu_dir, "cpmemu.exe"), "--profile", "sdibench"],
            cwd=emu_dir, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        print("verify: running sdibench, waiting for the guest to settle...")
        wait_quiet(LOG)

        # cpmemu is still alive here - that is the whole point.
        print("verify: reading the emulator's framebuffer over the control port")
        s = socket.create_connection(("127.0.0.1", CONTROL_PORT), timeout=10)
        s.settimeout(30)
        reply = rpc(s, "memory.read", {"addr": FB_BASE, "len": FB_SIZE})
        s.close()
        if "result" not in reply:
            raise SystemExit(f"memory.read failed: {reply}")
        mem = bytes.fromhex(reply["result"]["bytes"])
    finally:
        kill(emu)
        time.sleep(0.5)
        kill(relay)
        kill(disp)

    if mem is None:
        return 1
    if len(mem) != FB_SIZE:
        raise SystemExit(f"expected {FB_SIZE} bytes, got {len(mem)}")

    fb, touched, spans = replay(LOG)
    print(f"verify: replayed {spans} spans; "
          f"{sum(touched)} of {FB_SIZE} bytes were ever transmitted")

    mismatch = [i for i in range(FB_SIZE) if fb[i] != mem[i]]
    if not mismatch:
        print(f"\nPASS - the display's image matches the emulator's "
              f"framebuffer exactly ({FB_SIZE} bytes)")
        return 0

    never = [i for i in mismatch if not touched[i]]
    print(f"\nFAIL - {len(mismatch)} bytes differ "
          f"({len(never)} never transmitted at all)")
    for i in mismatch[:12]:
        print(f"    @{FB_BASE + i:#06x}  display=0x{fb[i]:02X}  "
              f"emulator=0x{mem[i]:02X}  "
              f"{'(never sent)' if not touched[i] else ''}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
