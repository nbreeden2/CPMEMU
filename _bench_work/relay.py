#!/usr/bin/env python3
"""Transparent logging TCP relay for the DAZZLER / SDI display wires.

Sits between cpmemu (the client) and the real display program (the server),
pumps bytes verbatim in both directions, and records one row per card->display
message to a .jsonl log. Deliberately dumb: forward first, parse second, no
analysis inline, so the relay never becomes the bottleneck being measured.

Insertion is config-only, because the display is the server and cpmemu is the
client:

    start the real display on a shifted port      (13850 / 13852)
    start this relay on the card's *normal* port  (13750 / 13752)
    leave CPMEMU.CNF pointing at the normal port  -- it now hits the relay

    cpmemu --(connect 13750)--> RELAY(:13750) --(connect 13850)--> dazzler-display
    cpmemu --(connect 13752)--> RELAY(:13752) --(connect 13852)--> sdi-display

NB the shift is +100, not the +10 in the original plan: 13760 is cpmemu's own
control port and 13751/13753/13770 are sound / d7a / tek.

Usage:
    python relay.py --card sdi     --listen 13752 --upstream 13852 --log sdi.jsonl
    python relay.py --card dazzler --listen 13750 --upstream 13850 --log daz.jsonl

Log rows (one JSON object per line):
    {"t0":ns,"t1":ns,"cmd":4,"wire":8198,"payload":8194,"off":0,"mark":[..]}

  t0    monotonic_ns when the first byte of the message was seen
  t1    monotonic_ns when the last byte was seen (t1-t0 > 0 => split over reads)
  cmd   SDI command id, or 0xD0 for a DAZZLER frame
  wire  total bytes on the wire for this message, header included
  off   framebuffer offset (SDI FRAME/FRAME1 only)
  mark  phase marker bytes -- see PHASE MARKERS below

A row is also written at connect/disconnect with cmd = -1 / -2 so the analyzer
can bound the session.

PHASE MARKERS
  The guest benchmark programs signal phase boundaries on the wire so the
  analyzer can segment the log without clock guesswork:
    SDI      -- PALETTE message; mark = first 3 bytes (colour 0 r,g,b nybbles).
                SDIBENCH writes the phase number into colour 15 and re-sends
                the map, so consecutive phases differ in the palette payload.
                mark carries palette[45:48] (colour 15) for that reason.
    DAZZLER  -- mark = [framebuffer[0]]; DAZBENCH parks the phase number there.
"""

import argparse
import asyncio
import json
import sys
import time

SDI_MAGIC = ord('S')
SDI_HDR = 4                 # magic, cmd, u16 len
SDI_CMD_NAMES = {0x01: "RESET", 0x02: "MODE", 0x03: "PALETTE",
                 0x04: "FRAME", 0x05: "FRAME1"}

DAZ_MAGIC = ord('D')
DAZ_MSG = 2054              # magic, ver, enable, mode, u16 fbbase, 2048 fb
DAZ_FB_OFFSET = 6
DAZ_CMD = 0xD0              # synthetic id: DAZZLER fixed-layout frame

CMD_CONNECT = -1
CMD_DISCONNECT = -2


class Recorder:
    """Buffered jsonl writer. Rows are appended, never analyzed here.

    Flushes every FLUSH_EVERY rows so a capture survives the relay being
    killed outright -- on Windows terminate() is TerminateProcess, which runs
    no cleanup and would otherwise lose the whole buffer.
    """

    FLUSH_EVERY = 200
    FLUSH_SECONDS = 1.0

    def __init__(self, path):
        self.fh = open(path, "w", buffering=1 << 20)
        self.n = 0
        self.last_flush = time.monotonic()

    def row(self, **kw):
        self.fh.write(json.dumps(kw, separators=(",", ":")))
        self.fh.write("\n")
        self.n += 1
        # Row count alone is not enough: a low-traffic capture (a static
        # screen sends almost nothing) could sit under FLUSH_EVERY for the
        # whole run and lose everything to a hard kill. Time-bound it too.
        now = time.monotonic()
        if self.n % self.FLUSH_EVERY == 0 or \
                (now - self.last_flush) >= self.FLUSH_SECONDS:
            self.fh.flush()
            self.last_flush = now

    def flush(self):
        self.fh.flush()

    def close(self):
        self.fh.flush()
        self.fh.close()


class SdiParser:
    """Streaming parser for the SDI framing: 'S', cmd, u16 len, len bytes.

    Feeds are whatever chunks the socket handed us, so a message may span
    several feeds or several messages may share one feed.
    """

    def __init__(self, rec, keep_payload=False):
        self.rec = rec
        self.buf = bytearray()
        self.t0 = None          # first-byte timestamp of the in-flight message
        self.keep_payload = keep_payload

    def feed(self, data, t):
        if self.t0 is None:
            self.t0 = t
        self.buf += data
        while True:
            if len(self.buf) < SDI_HDR:
                return
            if self.buf[0] != SDI_MAGIC:
                # Desync: should never happen on a clean stream. Resync to the
                # next magic byte and note the loss rather than dying.
                nxt = self.buf.find(bytes([SDI_MAGIC]), 1)
                drop = len(self.buf) if nxt < 0 else nxt
                self.rec.row(t0=self.t0, t1=t, cmd=-3, wire=drop,
                             note="desync")
                del self.buf[:drop]
                continue
            cmd = self.buf[1]
            ln = self.buf[2] | (self.buf[3] << 8)
            total = SDI_HDR + ln
            if len(self.buf) < total:
                return
            row = {"t0": self.t0, "t1": t, "cmd": cmd,
                   "wire": total, "payload": ln}
            if cmd in (0x04, 0x05) and ln >= 2:
                row["off"] = self.buf[4] | (self.buf[5] << 8)
                if self.keep_payload:
                    # Correctness runs only: this makes the log ~2x the
                    # size of the traffic it is measuring, so it is off by
                    # default and must never be on for a timing capture.
                    row["data"] = self.buf[SDI_HDR + 2:total].hex()
            elif cmd == 0x03 and ln >= 48:
                # colour 15 = phase marker (see module docstring)
                row["mark"] = list(self.buf[SDI_HDR + 45:SDI_HDR + 48])
            self.rec.row(**row)
            del self.buf[:total]
            self.t0 = t if self.buf else None


class DazzlerParser:
    """Fixed 2054-byte state+frame packets, magic 'D', version 1."""

    def __init__(self, rec):
        self.rec = rec
        self.buf = bytearray()
        self.t0 = None

    def feed(self, data, t):
        if self.t0 is None:
            self.t0 = t
        self.buf += data
        while len(self.buf) >= DAZ_MSG:
            if self.buf[0] != DAZ_MAGIC:
                nxt = self.buf.find(bytes([DAZ_MAGIC]), 1)
                drop = len(self.buf) if nxt < 0 else nxt
                self.rec.row(t0=self.t0, t1=t, cmd=-3, wire=drop,
                             note="desync")
                del self.buf[:drop]
                continue
            self.rec.row(t0=self.t0, t1=t, cmd=DAZ_CMD, wire=DAZ_MSG,
                         payload=DAZ_MSG - DAZ_FB_OFFSET,
                         enable=self.buf[2], mode=self.buf[3],
                         mark=[self.buf[DAZ_FB_OFFSET]])
            del self.buf[:DAZ_MSG]
            self.t0 = t if self.buf else None


async def pump(src, dst, parser=None):
    """Copy src->dst verbatim. Forward first, parse second."""
    try:
        while True:
            data = await src.read(65536)
            if not data:
                break
            dst.write(data)
            await dst.drain()
            if parser is not None:
                parser.feed(data, time.monotonic_ns())
    except (ConnectionResetError, BrokenPipeError, asyncio.IncompleteReadError):
        pass
    finally:
        try:
            dst.close()
        except Exception:
            pass


async def handle(card, up_host, up_port, rec, keep_payload, cli_r, cli_w):
    peer = cli_w.get_extra_info("peername")
    try:
        up_r, up_w = await asyncio.open_connection(up_host, up_port)
    except OSError as e:
        print(f"relay: upstream {up_host}:{up_port} unreachable ({e})",
              file=sys.stderr)
        cli_w.close()
        return

    print(f"relay: {peer} -> {up_host}:{up_port} ({card})", file=sys.stderr)
    parser = (SdiParser(rec, keep_payload) if card == "sdi"
              else DazzlerParser(rec))
    rec.row(t0=time.monotonic_ns(), t1=time.monotonic_ns(),
            cmd=CMD_CONNECT, wire=0, card=card)

    await asyncio.gather(
        pump(cli_r, up_w, parser),      # cpmemu -> display  (measured)
        pump(up_r, cli_w, None),        # display -> cpmemu  (verbatim only)
    )

    rec.row(t0=time.monotonic_ns(), t1=time.monotonic_ns(),
            cmd=CMD_DISCONNECT, wire=0, card=card)
    rec.flush()
    print(f"relay: {peer} closed; {rec.n} rows logged", file=sys.stderr)


async def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--card", choices=("sdi", "dazzler"), required=True)
    ap.add_argument("--listen", type=int, required=True,
                    help="port cpmemu connects to (the card's normal port)")
    ap.add_argument("--upstream", type=int, required=True,
                    help="port the real display is listening on")
    ap.add_argument("--upstream-host", default="127.0.0.1")
    ap.add_argument("--log", required=True, help="output .jsonl path")
    ap.add_argument("--keep-payload", action="store_true",
                    help="also record each FRAME span's bytes, so verify.py "
                         "can rebuild the image. Bloats the log; correctness "
                         "runs only, never timing runs.")
    args = ap.parse_args()

    rec = Recorder(args.log)
    server = await asyncio.start_server(
        lambda r, w: handle(args.card, args.upstream_host, args.upstream,
                            rec, args.keep_payload, r, w),
        "127.0.0.1", args.listen)
    print(f"relay: {args.card} listening on 127.0.0.1:{args.listen} "
          f"-> 127.0.0.1:{args.upstream}, logging to {args.log}",
          file=sys.stderr)
    try:
        async with server:
            await server.serve_forever()
    finally:
        rec.close()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        print("relay: stopped", file=sys.stderr)
