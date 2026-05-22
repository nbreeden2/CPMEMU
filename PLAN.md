# CPMEMU — Feature Roadmap

Forward-looking notes on what's next for cpmemu. For the current
state of any specific subsystem, the code itself is authoritative;
this doc only describes work that has not landed yet or design
principles that govern how new work should land.

## Current state (as of 2026-05-22)

All of the original six-phase roadmap is shipped:

- **Phase 2** — Serial framework (2A backend vtable, 2B SIO-2,
  2C 88-2SIO, 2D standalone VT terminal).
- **Phase 2.5** — MCP bridge (control protocol in
  `cpmemu/src/control.c`, Python bridge in `mcp-bridge/`, push
  events, workflow tools).
- **Phase 3** — Sound card (see [SOUND_CARD.md](SOUND_CARD.md)).
- **Phase 4** — Modem card (see [MODEM_CARD.md](MODEM_CARD.md)).
- **Phase 5** — MMU + CP/M 3 (Z80pack-compatible bank-select).
- **Phase 6** — Tek 40xx emulator (see [TEK_DISPLAY.md](TEK_DISPLAY.md)).

Several pieces of work happened after the original plan was
written and are now also shipped:

- **Altair FDC (88-DCDD card)** — see [ALTAIR_FDC.md](ALTAIR_FDC.md).
- **Am9511 APU floating-point card** — see [APU_CARD.md](APU_CARD.md);
  benchmark in [BENCHMARKS.md](BENCHMARKS.md).
- **Per-card on/off CNF keys** (`FIF`, `MMU`, `RTC`, `DCDD`,
  `DAZZLER`, `SOUND`, `CPA`, `APU`) — see `CPMEMU.CNF`.
- **MCP bridge XMODEM file transfer** workflow via port-B
  `tcp-listen` + PCGET / PCPUT.
- **RTC, printer (PTR-300), config profiles** — the three
  smaller "additional items" from the original plan.

## Outstanding work

### Scheduled

- **Save/restore emulator state.** Snapshot CPU regs + RAM +
  per-card state to a file; restore later. Useful for regression
  tests, debugging, and long CP/M sessions. Each card grows a
  serialize / deserialize hook. The only remaining item from the
  original plan's "Additional items" list.
- **CP/M-side YMODEM utility for multi-file transfers.** Today's
  XMODEM workflow (Mike Douglas's PCGET / PCPUT plus Tera Term on
  port B's tcp-listen:13742) handles one file per invocation;
  YMODEM adds batch mode with filenames embedded in the protocol,
  collapsing N-file transfers into a single command. The Windows
  side is unchanged (Tera Term already supports YMODEM batch); the
  work is purely CP/M-side. Leading approach: extend Mike Douglas's
  PCGET.ASM / PCPUT.ASM to add the batch-header processing on top
  of their existing XMODEM-checksum framing. See `project_ymodem_cpm`
  memory for the option set and protocol notes.

### Possible future (not scheduled)

- **DERAMP track-buffer / burst-mode extension to DCDD.** Would
  let "fast" Altair CP/M builds like `cpm22b23-56k.dsk` use
  writes correctly. Real new feature, not a bug fix.
- **8MB HDD support.** HDD images are currently rejected at
  mount because they use a different BIOS write protocol than
  the streaming 88-DCDD card emulates. Re-enabling means
  implementing the synthetic-format write path from scratch.

## Cross-cutting principles

These have held up across all the work so far and should keep
shaping new work:

- **Separate-process for each UI / peripheral surface.**
  fdcServer, dazzler-display, tek-display, sound-player are all
  external programs that talk to cpmemu over TCP. Keeps
  `cpmemu.exe` console-only and lets each peripheral be iterated
  on without rebuilding the emulator.
- **Match Z80pack where free or cheap, not as a goal.** Interop
  wins (disk images, ported binaries, vendored chip emulations)
  matter, but don't compromise the design chasing parity.
- **Novel designs get a design-doc spike first.** The card-
  specific `*_CARD.md` files are precedent; reach for that
  format when a new device is non-trivial.
- **Period-correct user responsibility over over-protection.**
  Real S-100 hardware made it easy to misconfigure (wrong
  jumpers, conflicting port claims); the emulator matches that
  posture. Errors and warnings only when something prevents the
  emulator from running.
- **Retire stale docs rather than rewriting them.** When a doc
  has drifted significantly from the code, the code is the
  truth; lean toward deletion or a fresh short rewrite over a
  long patch-up pass. (See `CONTROL_PROTOCOL.md`, retired
  `0964475`.)
