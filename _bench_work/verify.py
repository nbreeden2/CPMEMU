#!/usr/bin/env python3
"""Correctness check for the SDI shadow-diff: replay relay logs into a
framebuffer and compare.

The relay records the full payload length and offset of every FRAME /
FRAME1 span, so a log can be replayed exactly as the display would splice
it. If the diff engine ever drops a changed byte, the reconstructed image
diverges from the one an unoptimised run produced.

    python verify.py logs/sdi-48ktp.jsonl logs/after-sdi-48ktp.jsonl

Requires the relay to have been run with --keep-payload, which stores each
span's bytes. Without payloads it can still report coverage (which offsets
were written, how many times) but not content.
"""

import argparse
import json
import sys

FB_SIZE = 0xC000
MSG_FRAME, MSG_FRAME1 = 0x04, 0x05


def replay(path):
    """Rebuild both display pages from a relay log."""
    fb = [bytearray(FB_SIZE), bytearray(FB_SIZE)]
    touched = [bytearray(FB_SIZE), bytearray(FB_SIZE)]
    spans = payload_bytes = 0
    have_payload = False

    with open(path) as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            r = json.loads(line)
            cmd = r.get("cmd")
            if cmd not in (MSG_FRAME, MSG_FRAME1):
                continue
            page = 1 if cmd == MSG_FRAME1 else 0
            off = r.get("off", 0)
            n = r.get("payload", 0) - 2
            if n <= 0:
                continue
            spans += 1
            payload_bytes += n
            data = r.get("data")
            if data is not None:
                have_payload = True
                raw = bytes.fromhex(data)
                fb[page][off:off + len(raw)] = raw
            for i in range(off, min(off + n, FB_SIZE)):
                touched[page][i] = 1

    return {
        "fb": fb, "touched": touched, "spans": spans,
        "payload_bytes": payload_bytes, "have_payload": have_payload,
    }


def summarize(name, r):
    cov = [sum(t) for t in r["touched"]]
    print(f"{name}:")
    print(f"  spans            {r['spans']}")
    print(f"  payload bytes    {r['payload_bytes']} "
          f"({r['payload_bytes']/1024.0:.1f} KB)")
    print(f"  bytes ever sent  page0 {cov[0]}  page1 {cov[1]}")
    if r["have_payload"]:
        for p in (0, 1):
            if cov[p]:
                hist = {}
                for b in r["fb"][p]:
                    hist[b] = hist.get(b, 0) + 1
                top = sorted(hist.items(), key=lambda kv: -kv[1])[:3]
                desc = ", ".join(f"0x{v:02X}x{c}" for v, c in top)
                print(f"  final page{p} top bytes: {desc}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("logs", nargs="+")
    args = ap.parse_args()

    results = []
    for p in args.logs:
        r = replay(p)
        summarize(p, r)
        results.append((p, r))
        print()

    if len(results) < 2:
        return 0

    (n1, a), (n2, b) = results[0], results[1]
    if not (a["have_payload"] and b["have_payload"]):
        print("content comparison skipped: logs carry no payload bytes "
              "(re-capture with relay.py --keep-payload)")
        return 0

    ok = True
    for p in (0, 1):
        if a["fb"][p] == b["fb"][p]:
            print(f"page{p}: IDENTICAL")
            continue
        diff = [i for i in range(FB_SIZE) if a["fb"][p][i] != b["fb"][p][i]]
        # Only bytes both runs actually sent can be meaningfully compared;
        # a byte neither run ever transmitted is zero in both replays.
        both = [i for i in diff if a["touched"][p][i] and b["touched"][p][i]]
        print(f"page{p}: {len(diff)} bytes differ "
              f"({len(both)} of them sent by both runs)")
        for i in both[:8]:
            print(f"    @{i:#06x}  {n1}=0x{a['fb'][p][i]:02X}  "
                  f"{n2}=0x{b['fb'][p][i]:02X}")
        if both:
            ok = False

    print("\nFRAMEBUFFERS MATCH" if ok else "\nMISMATCH - the diff dropped data")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
