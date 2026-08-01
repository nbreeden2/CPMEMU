# Display socket-traffic benchmark

Measures the bytes cpmemu pushes to the DAZZLER and SDI display programs,
per workload, so protocol changes can be justified with numbers instead of
intuition. Results: [results.md](results.md). Plan:
[socket-traffic-benchmark-plan.md](socket-traffic-benchmark-plan.md).

Nothing here changes cpmemu or the display programs. Measurement is a
passive relay plus deterministic bare-metal guest ROMs.

## Quick start

```
python capture.py --card sdi     --profile sdibench   --log logs/sdi-main.jsonl
python capture.py --card sdi     --profile sdibench48 --log logs/sdi-48ktp.jsonl
python capture.py --card dazzler --profile dazbench   --log logs/daz.jsonl
```

Each run starts the real display on a shifted port, inserts the relay on the
card's normal port, runs the profile, waits for the guest to go quiet, tears
everything down and prints the metrics.

## Pieces

| File | What it does |
|---|---|
| `relay.py` | Transparent logging TCP proxy. Forwards verbatim, records one row per card->display message to `.jsonl`. |
| `analyze.py` | Log -> metrics (avg KB/s, sliding-window peaks, bytes/frame percentiles, fps, overhead, per-message-type breakdown). Segments by phase marker. |
| `capture.py` | Runs the whole sequence end to end. |
| `analyze.py --project-mtu 1500` | Projects IP+TCP framing cost onto a real link (packets/s and header %, under three packetization models). The logs count application bytes only; loopback hides framing cost entirely. |
| `selftest.py` | Proves the relay is byte-transparent and its framing parser is correct, with no emulator involved. **Run this before trusting a capture.** |
| `verify_live.py` | Correctness proof for the shadow diff: runs the guest and, while cpmemu is still live, compares the emulator's real framebuffer (via the control port) byte-for-byte against the image rebuilt from what the display was sent. |
| `verify.py` | Replays `--keep-payload` logs into a framebuffer. Used for the 48KTP path, whose card-owned pages `memory.read` cannot see. |
| `../cpmemu/tests/sdi/sdibench.py` | Generates the SDI guest ROM (two builds: main-memory and 48KTP). |
| `../cpmemu/tests/sdi/dazbench.py` | Generates the DAZZLER guest ROM. |

Profiles live in `cpmemu/profiles/` (template) and `cpmemu/build/profiles/`
(runtime): `sdibench`, `sdibench48`, `dazbench`.

## Ports

The relay listens on the card's *normal* port and forwards to the real
display on a shifted one, so insertion is config-only - CPMEMU.CNF is never
touched.

| Card | cpmemu connects to | real display on |
|---|--:|--:|
| DAZZLER | 13750 | 13850 |
| SDI | 13752 | 13852 |

The shift is +100, not the +10 in the original plan: **13760 is cpmemu's own
control port**, and 13751 / 13753 / 13770 are sound / d7a / tek.

## Regenerating the guest ROMs

```
python cpmemu/tests/sdi/sdibench.py rom/sdibench.hex
python cpmemu/tests/sdi/sdibench.py rom/sdibench48.hex --48ktp
python cpmemu/tests/sdi/dazbench.py rom/dazbench.hex
copy rom\*.hex cpmemu\build\rom\
```

(`cpmemu/build.bat` copies `rom/*.hex` into `build/rom/` on a normal build;
the copy above is just the shortcut.)

## Phase markers

Guests announce phase boundaries on the wire so the analyzer can segment
without clock guesswork.

- **SDI** - a PALETTE write setting colour 15 to `(n,n,n)`. Colour 15 is
  never drawn with, and the palette-animation phase leaves it alone. The
  marker lives outside the framebuffer entirely, so it cannot be raced.
- **DAZZLER** - framebuffer byte 0. The full-churn fill deliberately starts
  at byte 1: the card samples the framebuffer asynchronously, so a fill that
  clobbered byte 0 and restored it afterwards races the sampler and shatters
  the log into hundreds of bogus phases.

## Gotchas found the hard way

- **`--quiet-for` must exceed the longest legitimate mid-run silence.** The
  STATIC phase idles ~5 s by design, which on the wire is indistinguishable
  from "the guest finished". Default is 8 s.
- **Kill the process tree, not the process.** On Windows `sys.executable` is
  often a launcher shim that re-execs the real interpreter as a child;
  `terminate()` reaps the shim and leaves the relay holding the listen port
  and its unflushed log. `capture.py` uses `taskkill /T`.
- **Phases are timed marker-to-marker**, not first-message-to-last-message,
  so a phase ending in silence is charged for it.
