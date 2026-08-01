# Socket-Traffic Benchmark Results - DAZZLER vs SDI

Measured 2026-07-30 on the current tree, before any protocol change. These
are the "before" numbers for the delta/RLE work discussed with Dave.

**Rig:** `relay.py` (transparent logging proxy) between cpmemu and the real
display, driven by `capture.py`. **Guests:** bare-metal ROMs (`sdibench.py`,
`dazbench.py`) - no CP/M, no disk, no console, nothing else on the wire.
**Clock:** `CPU_SPEED = 4` (a period Cromemco Z80), deliberately not
unthrottled - the offered load of a *real* machine is the question.

Relay transparency and framing are covered by `selftest.py` (byte-identical
passthrough verified at 3 / 1021 / 65536-byte chunk sizes).

---

## 1. Headline table

| Card / mode | Workload | Avg KB/s | Peak 100 ms | Peak 1 s | Bytes/frame p50 | fps |
|---|---|--:|--:|--:|--:|--:|
| DAZZLER 64x64 | static      | **42.8** | 6.0 KB | 44.1 KB | 2054 | 21.3 |
| DAZZLER 64x64 | sparse      | **42.6** | 6.0 KB | 44.1 KB | 2054 | 21.2 |
| DAZZLER 64x64 | full-churn  | **41.6** | 6.0 KB | 44.1 KB | 2054 | 20.7 |
| SDI 48K main-mem | static       | 16.9 | 60.4 KB | 85.1 KB | 8460 | 1.2 |
| SDI 48K main-mem | sparse       | **21.8** | 3.1 KB | 22.5 KB | 1048 | 21.3 |
| SDI 48K main-mem | full-churn   | 190.5 | 32.8 KB | 201.3 KB | 12556 | 18.6 |
| SDI 48K main-mem | palette-only | 1.7 | 0.5 KB | 1.9 KB | 52 | 31.9 |
| SDI 48K 48KTP | static          | 57.1 | 144.1 KB | 288.3 KB | 49188 | 1.4 |
| SDI 48K 48KTP | **sparse**      | **1024.5** | 144.2 KB | **1056.8 KB** | 49188 | 21.3 |
| SDI 48K 48KTP | full-churn      | 900.0 | 144.1 KB | 1008.7 KB | 49188 | 18.9 |
| SDI 48K 48KTP | flip (similar)  | 895.0 | 144.1 KB | 960.9 KB | 49188 | 36.5 |
| SDI 48K 48KTP | flip (different)| 865.7 | 144.1 KB | 960.9 KB | 49194 | 38.3 |
| SDI 48K 48KTP | palette-only    | 11.8 | 48.2 KB | 49.7 KB | 52 | 32.5 |

Whole-run averages: DAZZLER 42.1 KB/s, SDI main-mem 59.9 KB/s,
**SDI 48KTP 634.7 KB/s**.

Raw logs in `logs/*.jsonl`, per-phase rows in `results.csv`.

---

## 2. Findings

### 2.1 The DAZZLER never dedups - and that is the whole story

42.8 / 42.6 / 41.6 KB/s across static, sparse and full-screen churn, with
`p50 = p95 = p99 = max = 2054` bytes in every single phase. A completely
motionless screen costs within 3% of full-screen animation. There is no
content dependence at all, because `send_frame()` pushes the fixed
2054-byte state+frame packet unconditionally on a 33 ms timer.

A skip-if-unchanged shadow compare would take an idle DAZZLER from ~42 KB/s
to ~0 for about ten lines of code. It is the cheapest win available.

(The plan predicted ~61 KB/s; actual is ~42 because effective frame rate is
~21 fps, not 30 - `GetTickCount` granularity plus the tick cadence, not a
protocol effect.)

### 2.2 SDI dirty tracking works well on main memory

Sparse churn costs 21.8 KB/s with a p50 frame of exactly 1048 bytes - the 4
dirty 256-byte pages plus 4 x 6-byte headers the guest was designed to
produce. Static settles to silence after the initial paint (the 2 s resync
does not fire here: it is gated on `g_cromemco_bank`, which is off in these
profiles). Palette-only is 1.7 KB/s. The dirty-region path does its job.

### 2.3 The dirty-path ceiling is CPU-bound, not wire-bound

Full-churn tops out at **190.5 KB/s**, not the ~1.44 MB/s the plan
predicted. A 4 MHz Z80 needs ~0.26 s to `LDIR` 48 KB, so it can only dirty
the whole buffer about 4x/second no matter how fast the socket is. Total
bytes for the phase (985.7 KB) match 20 full-buffer rewrites almost exactly.

**The 30 Hz x 48 KB worst case is not reachable by a program writing
pixels.** It is only reachable via the flip path, where the CPU does no work
at all.

### 2.4 The 48KTP path is catastrophic - and the worst case is NOT the flip

This is the headline, and it inverts the plan's prediction.

| Identical guest behaviour | main-mem | 48KTP | ratio |
|---|--:|--:|--:|
| sparse churn (64 bytes/frame) | 21.8 KB/s | 1024.5 KB/s | **47x** |

Changing **64 bytes** costs **48 KB on the wire**, a ~750x amplification,
because `g_48ktp_dirty` ([memory.h:119](../cpmemu/src/memory.h#L119)) is a
single global bit: any write anywhere in video RAM pushes the entire page
([cromemco_sdi.c:477](../cpmemu/src/cromemco_sdi.c#L477) - "Card-owned pages
aren't dirty-tracked per region, so each is pushed whole").

So sparse churn on a 48KTP is *worse* than the flip phases (1024 vs ~890
KB/s), because sparse writes are cheap for the CPU and therefore hit the
30 Hz gate every time, while the flip phases are bounded by the guest's own
33 ms pacing. Every 48KTP phase that touches video RAM sits at
`p50 = 49188` bytes/frame - the full page, every frame, always.

### 2.5 Nothing on the wire is content-aware today

Flip-with-similar-pages (895.0 KB/s) and flip-with-completely-different-pages
(865.7 KB/s) differ by under 4% - and the small difference is pacing noise,
not adaptation. The two phases were built specifically to separate "a delta
would help enormously" from "a delta could not possibly help", and the
current implementation cannot tell them apart. That gap is exactly the
headroom a host-side shadow diff would recover.

### 2.6 Framing overhead is irrelevant

0.08% (full-page pushes) to 1.55% (sparse 256-byte spans) of payload. Only
palette-only reaches 8.1%, on 1.7 KB/s of traffic. **Do not optimise the
header.** The problem is payload volume, not framing - which also means
finer-grained dirty spans are affordable: even at 16-byte granularity the
6-byte header stays a rounding error next to a 48 KB full-page push.

---

## 3. What this says about the mitigations

Ranked by measured impact:

1. **Host-side shadow diff on the SDI send path.** Fixes 2.4 and 2.5 at
   once, and subsumes dirty tracking rather than extending it. Note that
   per-page dirty tracking on the 48KTP pages - the mitigation the original
   plan proposed - would *not* have fixed the flip case, because a
   double-buffered game rewrites its whole back page every frame and would
   flag every page dirty anyway. Diffing against what the display last saw
   is the version that works.
2. **Batch each flush into one `send()`.** `sdi_send_span` currently issues
   three `send()` calls per span (header, offset, payload); at 16-byte
   granularity that becomes a syscall storm.
3. **Finer spans + lookahead merge.** Free on the display side - it already
   splices at arbitrary offset/length
   ([sdi-display/src/main.c:322](../sdi-display/src/main.c#L322)).
4. **DAZZLER skip-if-unchanged.** ~42 KB/s to ~0 when idle (2.1).
5. **RLE payloads.** Last: once diffing lands, the big flat payloads are
   mostly gone. Helps cold resync and window mode.

## 4. ESP32 framing

Offered load is now measured; the verdict still needs the link budget.

- Binding constraint is **SDI 48KTP: 1056.8 KB peak in 1 s, 144.2 KB peak in
  100 ms** (~1.44 MB/s instantaneous).
- SDI must pass on **peak**, not average: its `send_all` blocks and
  backpressures the emulator, whereas an overloaded DAZZLER link merely
  drops frames.
- Sustained 634.7 KB/s for a 48KTP game is far past any plausible ESP32 WiFi
  budget. With the fixes in section 3 the realistic target is the main-mem
  sparse figure (~22 KB/s) or better, which is comfortably in range.

## 5. IP/TCP framing - what the app-byte numbers do not show

Everything above counts **application bytes**. The "proto overhead" column in
section 2.6 is SDI *wire-header* cost, not IP. The captures ran over
127.0.0.1, where the MTU is ~64 KB, there is no NIC and no airtime, so
IP/TCP framing did **not** affect any measured rate. On the ESP32's real
WiFi link it will, and hardest exactly where the delta work is trying to
take us: small payloads.

### 5.1 Neither card sets TCP_NODELAY - and it does not help

Both cards only ever call `ioctlsocket(FIONBIO)`
([cromemco_sdi.c:261](../cpmemu/src/cromemco_sdi.c#L261),
[dazzler.c:162](../cpmemu/src/dazzler.c#L162)); no `TCP_NODELAY`, so Nagle
is enabled. That sounds like it should coalesce the small writes - but Nagle
only withholds a small segment while there is *unacknowledged data
outstanding*. With a receiver that keeps up, there rarely is, so in practice
**every `send()` goes out immediately as its own segment.**

Measured, via `GetTcpIPv4Statistics().SegmentsSent` around each run with the
relay removed (background ~15.5 seg/s subtracted):

| Run | App messages | `send()` calls | Predicted data segs | Measured total segs | Implied ACKs |
|---|--:|--:|--:|--:|--:|
| dazbench | ~546 | 1/msg | 546 | 950 | 404 (0.74/seg) |
| sdibench | 786 | 3/msg | 2358 | 3846 | 1488 (0.63/seg) |
| sdibench48 | 2870 | 3/msg | 8610 | 15081 | 6471 (0.75/seg) |

A consistent ACK ratio across three very different workloads, with data
segments landing within a few percent of "one segment per `send()`". The
DAZZLER row is the cleanest check: it issues exactly one `send()` per frame
and the arithmetic closes almost exactly.

**So the SDI's three `send()` calls per message (header, offset, payload)
really do cost three packets per message today.** Nagle does not rescue it
on a healthy link; it would only start coalescing once the link is congested
enough to have data in flight - i.e. it trades the problem for latency
rather than solving it.

### 5.2 Projected cost on a 1500-byte-MTU link

`analyze.py --project-mtu 1500` models three packetizations. `nodelay` is
the honest model of *today's* behaviour per 5.1; `batched` is one write per
flush.

| Workload | batched | nagle | **nodelay (today)** | header % (today) |
|---|--:|--:|--:|--:|
| SDI 48KTP sparse | 725 pkt/s | 768 | **1024** | 3.9% |
| SDI 48KTP flip | 651 pkt/s | 699 | **980** | 4.3% |
| SDI main-mem full-churn | 139 pkt/s | 150 | **229** | 4.7% |
| SDI main-mem sparse | 21 pkt/s | 85 | **256** | 45.9% |
| SDI main-mem palette-only | 32 pkt/s | 33 | **98** | 224.9% |
| DAZZLER (any) | 42 pkt/s | 42 | 42 | 3.9% |

Two things fall out:

**Your instinct is right, and it inverts with payload size.** For the 48 KB
page pushes, headers are ~3-4% - noise. For the 1048-byte sparse frame they
are **45.9%**. For the 52-byte palette message they are **224.9%** - the
headers cost more than twice the data.

**Batching is worth 3-12x in packet count.** Main-memory sparse churn goes
from 256 pkt/s to 21 pkt/s purely by issuing one write per flush instead of
three per message. On WiFi that is the number that matters: airtime is
charged per frame almost regardless of size (preamble + MAC header + IFS +
link-layer ACK), so a 22-byte packet costs nearly what a 1400-byte packet
costs.

### 5.3 This changes how to read the delta-encoding win

The app-byte numbers in section 1 **overstate** what delta encoding buys on
a real link. Shrinking a 48 KB page push to a 200-byte delta is a 250x win
in bytes but only a ~6x win in packets, and on WiFi the packet count is the
binding cost. Worse, a naive fine-grained protocol could *increase* wire
cost: 4 dirty 16-byte spans emitted as 12 separate `send()` calls is 12
packets carrying 88 bytes of payload and 480 bytes of header.

So the ordering in section 3 stands, but with sharper reasoning:

- **Batching (item 2) is not a syscall optimisation - it is a prerequisite.**
  It should land *with or before* the fine-grained delta work, not after.
- **Do not add `TCP_NODELAY`** to "make the display feel snappier". It is
  already effectively in force, and the mitigation for the resulting packet
  storm is batching, not disabling Nagle further.
- Once payloads are small, consider coalescing a flush's spans into a single
  message with a span count, rather than N messages with N headers - the
  6-byte SDI header stops being a rounding error at 16-byte granularity.

## 6. AFTER: host-side shadow diff + per-flush batching

Implemented 2026-08-01 in [cromemco_sdi.c](../cpmemu/src/cromemco_sdi.c).
Every flush now diffs the current source - main memory, 48KTP page 0, or
page 1 - against a shadow of what the display was last sent, and the whole
flush leaves in one `write()`. Logs: `logs/after-*.jsonl`.

### 6.1 Bytes

| Workload | Before | After | Ratio |
|---|--:|--:|--:|
| SDI 48KTP static | 57.1 | 16.7 | 3.4x |
| SDI 48KTP **sparse** | 1024.5 | **1.8** | **569x** |
| SDI 48KTP full-churn | 900.0 | 177.0 | 5.1x |
| SDI 48KTP **flip (similar)** | 895.0 | **33.2** | **27x** |
| SDI 48KTP flip (different) | 865.7 | 866.3 | 1.0x *(by design)* |
| SDI 48KTP palette-only | 11.8 | 1.7 | 6.9x |
| **SDI 48KTP whole run** | **634.7** | **178.5** | **3.6x** |
| SDI main-mem sparse | 21.8 | 1.8 | 12x |
| SDI main-mem full-churn | 190.5 | 186.1 | 1.0x |
| SDI main-mem whole run | 59.9 | 53.7 | 1.1x |
| DAZZLER **static** | 42.8 | **0.4** | **107x** |
| DAZZLER sparse | 42.6 | 42.9 | 1.0x |
| DAZZLER full-churn | 41.6 | 42.2 | 1.0x |

KB/s. The two flip phases, previously indistinguishable at 895.0 vs 865.7,
now differ by **26x** - the protocol finally responds to content. Section
2.5's prediction held exactly.

Where the numbers *should not* move, they don't: flip-different (two pages
sharing nothing, so no delta can help), full-churn (everything genuinely
changes), and the DAZZLER (not touched). That the ratios come out at 1.0x
rather than "slightly better" is the good sign - the diff is not
accidentally dropping data to look fast, which §6.3 confirms independently.

Frame sizes tell the same story more precisely. Sparse churn writes 64
bytes over 4 pages; the wire now carries **88 bytes/frame** - 4 spans of
6 bytes framing + 16 bytes payload - against 1048 before (four whole
256-byte pages) and 49188 on the 48KTP. A flip now costs 2066 bytes: the
two 1 KB blocks that actually differ between the pages, and nothing else.

### 6.2 Packets

Per §5, packet count is the real currency on WiFi. `batched` is now the
live model:

| Workload | Before (pkt/s) | After (pkt/s) | Ratio |
|---|--:|--:|--:|
| SDI 48KTP sparse | 1024.3 | 21.3 | **48x** |
| SDI 48KTP flip (similar) | 980.3 | 51.6 | **19x** |
| SDI 48KTP whole run | 679.8 | 144.1 | 4.7x |
| SDI main-mem sparse | 255.8 | 21.3 | 12x |

Batching is doing most of the work here: without it, the 48KTP sparse case
would have gone from 1024 pkt/s to 256 pkt/s (`nodelay` column) instead of
21 - the diff shrinks the payload but leaves the span count, and each span
was three `send()` calls. This is why the two changes had to ship together.

### 6.3 Correctness

`verify_live.py` runs the main-memory guest and, while cpmemu is still
live, reads the emulator's real framebuffer over the control port
(`memory.read` on 0x4000-0xFFFF) and compares it byte-for-byte against the
image rebuilt from everything the display was sent:

```
verify: replayed 587 spans; 49152 of 49152 bytes were ever transmitted
PASS - the display's image matches the emulator's framebuffer exactly
```

Ground truth, not a differential against another run - it needs no "before"
binary and no knowledge of what the guest drew.

The 48KTP path can't use `memory.read` (its pages are card-owned, not in
`g_mem`), so it is checked by replaying a `--keep-payload` capture: the
final displayed page reconstructs as 49152 bytes of 0x11, exactly what the
guest left in page 0 after 300 flips.

### 6.4 What is now the binding constraint

The worst case is no longer a real workload. At 866 KB/s, flip-different is
two entirely unrelated 48 KB pages alternating at 30 Hz - a synthetic bound
built to prove the diff can't cheat, not something a program does. The
realistic ceiling is now full-screen churn at **177-186 KB/s**, which is
CPU-bound (§2.3) and therefore cannot be improved by any protocol change:
a 4 MHz Z80 simply cannot dirty 48 KB faster than ~4x/second.

Against §4's ESP32 framing, a 48KTP game has gone from 634.7 KB/s sustained
to 178.5, and a Tetris-like workload from 1024.5 KB/s / 1024 pkt/s to
**1.8 KB/s / 21 pkt/s**. That is comfortably inside any plausible WiFi
budget, and the remaining peak is a phase no real program will execute.

### 6.5 DAZZLER skip-if-unchanged

The heartbeat worry in §3 turned out to be unfounded. dazzler-display
repaints every loop iteration, vsync-capped, independent of message
arrival; the texture is only re-uploaded when a packet lands. There is no
watchdog and no inter-frame timing anywhere - the only connection logic
is `recv() == 0` or a recv error.

So the card now skips a tick whose packet would be byte-identical:

```
static      42.8 -> 0.4 KB/s   (103 packets over the phase -> 1)
sparse      42.6 -> 42.9 KB/s
full-churn  41.6 -> 42.2 KB/s
```

Exactly the right shape: it saves where the screen is motionless and
nowhere else. Unlike the SDI this is all-or-nothing - the wire format has
no partial-update message, so one changed pixel still costs 2054 bytes.
Delta behaviour there would need a format change on both ends.

The real catch was on the emulator side. The unconditional push doubled
as the *only* liveness check - cpmemu never reads this socket, so a dead
display surfaced as a failing `send()`. With an idle link carrying
nothing, a display dying behind a static picture would go unnoticed
indefinitely, and restarting dazzler-display would leave it sitting
unconnected. Since the display is receive-only, a non-blocking `recv()`
is a free probe: a readable socket can only mean shutdown or error. It
costs zero bytes and is prompter than waiting for a send to fail.
Verified end to end - display killed with the screen frozen and no
frames in flight is detected within a tick (`err 10054`), and a
replacement listener gets exactly one 2054-byte repaint.

Fixing a latent bug was unavoidable on the way: the old code fired the
packet and forgot, on the reasoning that a short write of 2 KB was
unlikely and "the next frame overwrites". It does not - the display
reads fixed 2054-byte blocks, so a partial send shifts it permanently
and every later packet parses misaligned. Deduping removes even the
illusion of self-healing, since there may be no next frame. `deliver()`
now resumes at the exact byte offset, still without ever blocking.

### 6.6 Still open

- **RLE** is now clearly not worth it. The flat payloads that compress well
  are largely the ones no longer being sent; the residue is small deltas
  that will not compress much and would cost a wire-format change.
- **Window mode still pushes at 10 Hz** (`SDI_WINDOW_MS`). That cadence was
  a bandwidth compromise; now that both pages are diffed it could go to
  30 Hz nearly free. Left alone deliberately - it changes visible behaviour,
  which is a separate call.

## 7. Caveats

- Phases are bounded marker-to-marker, so a phase ending in deliberate
  silence (STATIC) is charged for that silence. Without this, STATIC reads
  as 330 KB/s instead of 16.9.
- The relay adds a buffer between cpmemu and the display, which slightly
  *relieves* SDI backpressure. That is the right bias here - we want offered
  load, not throttled load - but it means these numbers are an upper bound
  on what the emulator would have managed to push to a slow display.
- No packet-capture tool is installed on this machine, so per-packet sizes
  were not observed directly. Section 5 rests on aggregate TCP segment
  counters plus a model validated against them across three runs; it is not
  a substitute for a `tshark` trace if one is ever needed.
- Segment counts are system-wide, so they include ~15.5 seg/s of background
  traffic (subtracted) and were taken with the relay removed, since a proxy
  doubles every byte's trip through TCP.
- The shared-socket peak-coincidence view (`analyze.py --combine`) is not
  filled in: these captures were run one card at a time. Running DAZZLER and
  SDI concurrently is a follow-up.
- Tetris and other real binaries were not captured; the synthetic guests
  bound the envelope, and the CP/M-hosted ports would drag fdcServer and
  console I/O into the measurement.
