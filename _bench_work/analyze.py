#!/usr/bin/env python3
"""Turn relay.py .jsonl logs into the benchmark metrics table.

    python analyze.py sdi.jsonl
    python analyze.py sdi.jsonl --label "SDI 48K 48KTP" --csv results.csv
    python analyze.py sdi.jsonl daz.jsonl --combine     # shared-socket view

Metrics (per phase and per run):
  avg KB/s          sustained offered load
  peak 100ms / 1s   max bytes in a sliding window -- this is what overruns a
                    shallow receive buffer, not the average
  bytes/frame       p50 / p95 / p99 / max
  fps               distinct display updates per second
  overhead          header bytes / payload bytes
  gap               inter-frame idle, p50 / max (smooth trickle vs blast-idle)
  by-cmd            byte breakdown per message type

A "frame" is a burst of messages emitted by one flush: messages are grouped
together while the gap between them stays under --frame-gap ms (default 5).
SDI flushes are >= 33 ms apart, so this separates cleanly; every DAZZLER packet
is its own frame regardless.

Phase segmentation uses the wire markers relay.py records (see its docstring):
a change in `mark` opens a new phase. With no markers the whole log is one
phase called "all".
"""

import argparse
import csv
import json
import sys
from collections import OrderedDict

SDI_HDR = 4
DAZ_HDR = 6
SDI_CMD_NAMES = {0x01: "RESET", 0x02: "MODE", 0x03: "PALETTE",
                 0x04: "FRAME", 0x05: "FRAME1"}
DAZ_CMD = 0xD0
CMD_CONNECT, CMD_DISCONNECT, CMD_DESYNC = -1, -2, -3

NS = 1_000_000_000

# Below this, per-second metrics are noise rather than measurement.
MIN_DURATION_S = 0.25


def cmd_name(c):
    if c == DAZ_CMD:
        return "DAZFRAME"
    return SDI_CMD_NAMES.get(c, f"cmd{c:#04x}")


def pct(sorted_vals, p):
    if not sorted_vals:
        return 0
    k = (len(sorted_vals) - 1) * p / 100.0
    lo = int(k)
    hi = min(lo + 1, len(sorted_vals) - 1)
    if lo == hi:
        return sorted_vals[lo]
    return sorted_vals[lo] + (sorted_vals[hi] - sorted_vals[lo]) * (k - lo)


def load(path):
    """Read a relay log into message rows, dropping session bookkeeping."""
    msgs, desyncs = [], 0
    with open(path) as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            r = json.loads(line)
            c = r.get("cmd")
            if c == CMD_DESYNC:
                desyncs += 1
                continue
            if c in (CMD_CONNECT, CMD_DISCONNECT):
                continue
            msgs.append(r)
    if desyncs:
        print(f"warning: {path}: {desyncs} desync event(s) -- the relay lost "
              f"framing; numbers below are suspect", file=sys.stderr)
    return msgs


def group_frames(msgs, gap_ms):
    """Group messages into frames on an inter-message idle gap."""
    frames, cur = [], []
    gap_ns = gap_ms * 1_000_000
    for m in msgs:
        if cur and (m["t0"] - cur[-1]["t1"]) > gap_ns:
            frames.append(cur)
            cur = []
        cur.append(m)
    if cur:
        frames.append(cur)
    return frames


def split_phases(frames):
    """Cut the frame list where the wire phase marker changes.

    Returns [(name, frames, t_start, t_end)]. A phase is bounded by its own
    marker and the NEXT phase's marker -- not by its own last message. That
    distinction matters: a phase that ends in silence (STATIC paints one
    frame then idles) would otherwise be timed only over its burst and
    report a wildly inflated KB/s for what is really a near-idle workload.
    """
    phases, cur, cur_mark = [], [], None
    seen_any_mark = False
    for f in frames:
        mark = None
        for m in f:
            if "mark" in m:
                mark = tuple(m["mark"])
                seen_any_mark = True
                break
        if mark is not None and mark != cur_mark:
            if cur:
                phases.append((cur_mark, cur))
            cur, cur_mark = [], mark
        cur.append(f)
    if cur:
        phases.append((cur_mark, cur))

    if not seen_any_mark:
        allf = [f for _, fl in phases for f in fl]
        if not allf:
            return []
        return [("all", allf, allf[0][0]["t0"], allf[-1][-1]["t1"])]

    out = []
    for i, (m, fl) in enumerate(phases):
        name = "preamble" if m is None else "mark" + ".".join(str(x) for x in m)
        t_start = fl[0][0]["t0"]
        # End at the next phase's first byte; the last phase ends at its own
        # last byte, since nothing bounds it on the wire.
        if i + 1 < len(phases):
            t_end = phases[i + 1][1][0][0]["t0"]
        else:
            t_end = fl[-1][-1]["t1"]
        out.append((name, fl, t_start, t_end))
    return out


def sliding_peak(events, window_ns):
    """Max bytes in any sliding window. events = [(t_ns, nbytes)] sorted."""
    if not events:
        return 0
    best = run = 0
    lo = 0
    for hi in range(len(events)):
        run += events[hi][1]
        while events[hi][0] - events[lo][0] > window_ns:
            run -= events[lo][1]
            lo += 1
        best = max(best, run)
    return best


def hdr_bytes(m):
    return DAZ_HDR if m["cmd"] == DAZ_CMD else SDI_HDR


def metrics(frames, label, t_start=None, t_end=None):
    msgs = [m for f in frames for m in f]
    if not msgs:
        return None

    # Explicit bounds win: a phase is timed marker-to-marker, so trailing
    # silence counts against its average instead of vanishing.
    if t_start is None:
        t_start = min(m["t0"] for m in msgs)
    if t_end is None:
        t_end = max(m["t1"] for m in msgs)
    dur = (t_end - t_start) / NS

    # A capture spanning almost no wall time makes every per-second figure
    # meaningless (dividing a real byte count by ~0). Flag it instead of
    # printing a number with ten spurious digits.
    degenerate = dur < MIN_DURATION_S
    if degenerate:
        dur = max(dur, 1e-9)

    total = sum(m["wire"] for m in msgs)
    hdrs = sum(hdr_bytes(m) for m in msgs)
    payload = total - hdrs

    fb = sorted(sum(m["wire"] for m in f) for f in frames)

    # Gaps between consecutive frames (idle time on the wire).
    gaps = []
    for a, b in zip(frames, frames[1:]):
        gaps.append((b[0]["t0"] - a[-1]["t1"]) / 1_000_000.0)
    gaps.sort()

    events = sorted((m["t1"], m["wire"]) for m in msgs)

    by_cmd = OrderedDict()
    for m in msgs:
        n = cmd_name(m["cmd"])
        e = by_cmd.setdefault(n, [0, 0])
        e[0] += 1
        e[1] += m["wire"]

    return {
        "label": label,
        "degenerate": degenerate,
        "duration_s": dur,
        "messages": len(msgs),
        "frames": len(frames),
        "total_bytes": total,
        "avg_kbs": total / dur / 1024.0,
        "peak_100ms": sliding_peak(events, 100_000_000),
        "peak_1s": sliding_peak(events, NS),
        "bpf_p50": pct(fb, 50),
        "bpf_p95": pct(fb, 95),
        "bpf_p99": pct(fb, 99),
        "bpf_max": fb[-1] if fb else 0,
        "fps": len(frames) / dur,
        "overhead": (hdrs / payload) if payload else 0.0,
        "gap_p50_ms": pct(gaps, 50),
        "gap_max_ms": gaps[-1] if gaps else 0.0,
        "by_cmd": by_cmd,
    }


def report(m):
    print(f"\n=== {m['label']} ===")
    print(f"  duration        {m['duration_s']:.2f} s   "
          f"({m['messages']} messages in {m['frames']} frames)")
    print(f"  total           {m['total_bytes']/1024.0:.1f} KB")
    if m["degenerate"]:
        print(f"  rates           n/a -- capture spans < {MIN_DURATION_S}s; "
              f"per-second figures would be meaningless")
    else:
        print(f"  sustained avg   {m['avg_kbs']:.1f} KB/s")
        print(f"  peak 100 ms     {m['peak_100ms']/1024.0:.1f} KB  "
              f"({m['peak_100ms']*10/1024.0:.0f} KB/s instantaneous)")
        print(f"  peak 1 s        {m['peak_1s']/1024.0:.1f} KB")
    print(f"  bytes/frame     p50 {m['bpf_p50']:.0f}  p95 {m['bpf_p95']:.0f}  "
          f"p99 {m['bpf_p99']:.0f}  max {m['bpf_max']:.0f}")
    if not m["degenerate"]:
        print(f"  effective fps   {m['fps']:.1f}")
        print(f"  frame gap       p50 {m['gap_p50_ms']:.1f} ms  "
              f"max {m['gap_max_ms']:.1f} ms")
    print(f"  proto overhead  {m['overhead']*100:.3f} % of payload")
    print("  by message type:")
    for name, (cnt, byts) in sorted(m["by_cmd"].items(),
                                    key=lambda kv: -kv[1][1]):
        share = byts / m["total_bytes"] * 100 if m["total_bytes"] else 0
        print(f"    {name:<9} {cnt:>7} msgs  {byts/1024.0:>10.1f} KB  "
              f"{share:5.1f}%")


def project_link(frames, dur, mtu):
    """Project IP+TCP framing cost onto a real link.

    The relay counts application bytes only; on loopback there is no wire, a
    huge MTU and no airtime, so header cost is invisible in the measured
    numbers. On the ESP32's WiFi link it is not, and it hits hardest exactly
    where the payloads are smallest -- which is where the delta work is
    trying to take us.

    Three packetization scenarios, per flush:
      batched  one write per flush            -> ceil(flush / MSS)
      nagle    one write per message (today,  -> sum ceil(msg / MSS)
               since no TCP_NODELAY is set)
      nodelay  one packet per send() call     -> SDI issues 3 sends per
               message (header, offset, payload), so small spans degenerate
               into a packet each

    Reports bytes of header and, more importantly for WiFi, packets/second:
    airtime is charged per frame almost regardless of size, so packet COUNT
    is the currency, not byte count.
    """
    mss = mtu - 40                      # IPv4 20 + TCP 20
    hdr = 40
    a = b = c = 0
    for f in frames:
        fb = sum(m["wire"] for m in f)
        a += max(1, -(-fb // mss))
        for m in f:
            w = m["wire"]
            b += max(1, -(-w // mss))
            if m["cmd"] == DAZ_CMD:
                c += max(1, -(-w // mss))
            else:
                # header send + offset send + payload send
                payload = max(0, w - SDI_HDR - 2)
                c += 2 + max(1, -(-payload // mss))
    return {
        "mss": mss,
        "batched": a, "nagle": b, "nodelay": c,
        "batched_hdr": a * hdr, "nagle_hdr": b * hdr, "nodelay_hdr": c * hdr,
        "batched_pps": a / dur, "nagle_pps": b / dur, "nodelay_pps": c / dur,
    }


def report_link(m, proj, total_bytes):
    # Since the SDI gained per-flush batching, `batched` is the live model
    # for SDI logs and `nodelay` is what it used to do; DAZZLER issues one
    # write per frame, so all three coincide for it.
    print(f"  real-link projection (MTU {proj['mss'] + 40}, MSS {proj['mss']}; "
          f"'batched' = current SDI behaviour):")
    for name in ("batched", "nagle", "nodelay"):
        segs = proj[name]
        hb = proj[f"{name}_hdr"]
        pct = hb / total_bytes * 100 if total_bytes else 0
        print(f"    {name:<8} {segs:>7} pkts  {hb/1024.0:>8.1f} KB hdr  "
              f"{pct:>6.1f}% of payload  {proj[f'{name}_pps']:>7.1f} pkt/s")


CSV_FIELDS = ["label", "duration_s", "messages", "frames", "total_bytes",
              "avg_kbs", "peak_100ms", "peak_1s", "bpf_p50", "bpf_p95",
              "bpf_p99", "bpf_max", "fps", "overhead", "gap_p50_ms",
              "gap_max_ms"]


def combine(logs, window_ns, label):
    """Shared-socket view: sum concurrent card profiles on one timeline and
    look for peak coincidence -- average headroom can hide a simultaneous
    burst overrun. Relies on time.monotonic_ns() sharing a system-wide base
    across processes (true on Windows: QPC; true on Linux: CLOCK_MONOTONIC)."""
    events = []
    for path in logs:
        for m in load(path):
            events.append((m["t1"], m["wire"]))
    events.sort()
    if not events:
        print("combine: no messages", file=sys.stderr)
        return
    dur = max((events[-1][0] - events[0][0]) / NS, 1e-9)
    total = sum(e[1] for e in events)
    print(f"\n=== {label} (shared socket, {len(logs)} cards) ===")
    print(f"  duration        {dur:.2f} s")
    print(f"  combined avg    {total/dur/1024.0:.1f} KB/s")
    print(f"  combined peak 100 ms  "
          f"{sliding_peak(events, 100_000_000)/1024.0:.1f} KB")
    print(f"  combined peak 1 s     "
          f"{sliding_peak(events, NS)/1024.0:.1f} KB")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("logs", nargs="+")
    ap.add_argument("--label", help="run label (default: the log filename)")
    ap.add_argument("--frame-gap", type=float, default=5.0,
                    help="ms of idle that separates two frames (default 5)")
    ap.add_argument("--no-phases", action="store_true",
                    help="ignore wire phase markers; report the run as a whole")
    ap.add_argument("--csv", help="append the per-phase rows to this CSV")
    ap.add_argument("--project-mtu", type=int, metavar="MTU",
                    help="project IP+TCP framing cost onto a real link of "
                         "this MTU (e.g. 1500 for WiFi/Ethernet)")
    ap.add_argument("--combine", action="store_true",
                    help="sum all logs on one timeline (shared-socket view)")
    args = ap.parse_args()

    if args.combine:
        combine(args.logs, NS, args.label or "combined")
        return

    rows = []
    for path in args.logs:
        base = args.label or path
        msgs = load(path)
        if not msgs:
            print(f"{path}: no messages logged", file=sys.stderr)
            continue
        frames = group_frames(msgs, args.frame_gap)

        m = metrics(frames, f"{base} [whole run]")
        if m:
            report(m)
            if args.project_mtu and not m["degenerate"]:
                report_link(m, project_link(frames, m["duration_s"],
                                            args.project_mtu),
                            m["total_bytes"])
            rows.append(m)

        if not args.no_phases:
            phases = split_phases(frames)
            if len(phases) > 1:
                for name, fl, ts, te in phases:
                    pm = metrics(fl, f"{base} [{name}]", ts, te)
                    if pm:
                        report(pm)
                        if args.project_mtu and not pm["degenerate"]:
                            report_link(pm, project_link(fl, pm["duration_s"],
                                                         args.project_mtu),
                                        pm["total_bytes"])
                        rows.append(pm)

    if args.csv and rows:
        import os
        new = not os.path.exists(args.csv)
        with open(args.csv, "a", newline="") as fh:
            w = csv.DictWriter(fh, fieldnames=CSV_FIELDS, extrasaction="ignore")
            if new:
                w.writeheader()
            for r in rows:
                w.writerow(r)
        print(f"\nwrote {len(rows)} row(s) to {args.csv}")


if __name__ == "__main__":
    main()
