#!/usr/bin/env python3
"""Self-test for relay.py + analyze.py -- no cpmemu, no display, no CP/M.

Stands up a fake display (server), the relay under test, and a fake cpmemu
(client) that sends a known message sequence. Then asserts:

  1. the fake display received a byte-identical stream  (transparency)
  2. relay.py logged exactly the messages that were sent (framing)
  3. the byte totals in the log match what was sent      (accounting)

Run it before trusting any real capture:  python selftest.py
"""

import asyncio
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
RELAY = os.path.join(HERE, "relay.py")

SDI_MAGIC = ord('S')
DAZ_MSG = 2054


def sdi_msg(cmd, payload=b""):
    n = len(payload)
    return bytes([SDI_MAGIC, cmd, n & 0xFF, (n >> 8) & 0xFF]) + payload


def build_sdi_stream():
    """A plausible SDI session: reset, mode, palette, a full-ish frame in 8K
    chunks, then some small dirty spans, then a second phase (new palette)."""
    out = bytearray()
    expect = []

    def add(cmd, payload):
        out.extend(sdi_msg(cmd, payload))
        expect.append((cmd, 4 + len(payload)))

    add(0x01, b"")                                   # RESET
    add(0x02, bytes([0x80, 0x00]))                   # MODE
    pal = bytearray(48)
    pal[45:48] = b"\x01\x01\x01"                     # phase 1 marker
    add(0x03, bytes(pal))                            # PALETTE

    # Full 48K buffer in 8K chunks, as sdi_send_span does.
    for off in range(0, 0xC000, 8192):
        n = min(8192, 0xC000 - off)
        add(0x04, bytes([off & 0xFF, (off >> 8) & 0xFF]) + bytes(n))

    # Sparse dirty spans: a few 256-byte pages.
    for off in (0x1000, 0x2500, 0x9A00):
        add(0x04, bytes([off & 0xFF, (off >> 8) & 0xFF]) + bytes(256))

    pal2 = bytearray(48)
    pal2[45:48] = b"\x02\x02\x02"                    # phase 2 marker
    add(0x03, bytes(pal2))
    add(0x05, bytes([0, 0]) + bytes(4096))           # FRAME1 (window mode)

    return bytes(out), expect


def build_daz_stream(nframes=20):
    out = bytearray()
    expect = []
    for i in range(nframes):
        msg = bytearray(DAZ_MSG)
        msg[0] = ord('D')
        msg[1] = 1
        msg[2] = 1                                   # enable
        msg[3] = 0x30                                # mode
        msg[4] = 0x00
        msg[5] = 0x20                                # fbbase
        msg[6] = 1 if i < nframes // 2 else 2        # phase marker in fb[0]
        out.extend(msg)
        expect.append((0xD0, DAZ_MSG))
    return bytes(out), expect


async def fake_display(port, sink):
    """Accept one connection and hash everything received."""
    done = asyncio.Event()

    async def on_conn(r, w):
        h = hashlib.sha256()
        total = 0
        while True:
            d = await r.read(65536)
            if not d:
                break
            h.update(d)
            total += len(d)
        sink["sha"] = h.hexdigest()
        sink["bytes"] = total
        w.close()
        done.set()

    srv = await asyncio.start_server(on_conn, "127.0.0.1", port)
    return srv, done


async def run_case(card, listen, upstream, stream, expect, chunk):
    sink = {}
    srv, done = await fake_display(upstream, sink)

    log = os.path.join(tempfile.gettempdir(), f"selftest_{card}.jsonl")
    if os.path.exists(log):
        os.remove(log)

    relay = subprocess.Popen(
        [sys.executable, RELAY, "--card", card, "--listen", str(listen),
         "--upstream", str(upstream), "--log", log],
        stderr=subprocess.PIPE)

    # Wait for the relay to bind rather than sleeping a fixed amount.
    reader = writer = None
    for _ in range(100):
        try:
            reader, writer = await asyncio.open_connection("127.0.0.1", listen)
            break
        except OSError:
            await asyncio.sleep(0.05)
    if writer is None:
        relay.kill()
        raise SystemExit(f"{card}: relay never bound port {listen}")

    # Send in awkward chunk sizes so message boundaries land mid-read -- this
    # is what actually exercises the streaming parser.
    for i in range(0, len(stream), chunk):
        writer.write(stream[i:i + chunk])
        await writer.drain()
    writer.close()

    await asyncio.wait_for(done.wait(), timeout=10)
    srv.close()
    await srv.wait_closed()
    time.sleep(0.3)
    relay.terminate()
    relay.wait(timeout=5)

    # --- assertions ---
    fails = []

    want_sha = hashlib.sha256(stream).hexdigest()
    if sink.get("sha") != want_sha:
        fails.append(f"NOT transparent: display got {sink.get('bytes')} bytes, "
                     f"sent {len(stream)}")

    rows = []
    with open(log) as fh:
        for line in fh:
            r = json.loads(line)
            if r["cmd"] >= 0:
                rows.append(r)
            elif r["cmd"] == -3:
                fails.append(f"desync row: {r}")

    if len(rows) != len(expect):
        fails.append(f"logged {len(rows)} messages, expected {len(expect)}")
    else:
        for i, (r, (cmd, wire)) in enumerate(zip(rows, expect)):
            if r["cmd"] != cmd or r["wire"] != wire:
                fails.append(f"msg {i}: logged cmd={r['cmd']:#04x} "
                             f"wire={r['wire']}, expected cmd={cmd:#04x} "
                             f"wire={wire}")
                break

    logged = sum(r["wire"] for r in rows)
    if logged != len(stream):
        fails.append(f"logged {logged} bytes, sent {len(stream)}")

    status = "PASS" if not fails else "FAIL"
    print(f"[{status}] {card:<8} chunk={chunk:<6} "
          f"{len(stream)} bytes, {len(expect)} messages -> {log}")
    for f in fails:
        print(f"         {f}")
    return not fails


async def main():
    ok = True
    sdi_stream, sdi_expect = build_sdi_stream()
    daz_stream, daz_expect = build_daz_stream()

    # Several chunk sizes: tiny (headers split across reads), prime (boundaries
    # never align), and larger than a whole message (several per read).
    for chunk in (3, 1021, 65536):
        ok &= await run_case("sdi", 13952, 13953, sdi_stream, sdi_expect, chunk)
        ok &= await run_case("dazzler", 13954, 13955, daz_stream, daz_expect,
                             chunk)

    print("\nall relay checks passed" if ok else "\nSELF-TEST FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
