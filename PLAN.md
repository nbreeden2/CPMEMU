# CPMEMU - Roadmap and Design Principles

This doc covers only work that has not landed yet, plus the design principles
new work should follow. For the current state of any subsystem, the code and
its card doc are authoritative. For what shipped in each release, see
[packaging/CHANGELOG.md](packaging/CHANGELOG.md). For using the emulator, see
[GUIDE.md](GUIDE.md).

## Current state (as of 2026-11-12, release 1.1)

The original six-phase roadmap (serial framework, MCP bridge, sound card,
modem, MMU + CP/M 3, Tek 40xx) is complete. Everything added since is also
shipped and documented in [GUIDE.md](GUIDE.md) and the card docs: Altair
88-DCDD (including the FDC+ 8 MB drive), the Am9511 APU, the Cromemco machines
(16FDC, WDI-II, CP/M 2.2, CDOS, Cromix, Z-1), the Cromemco SDI with 48KTP
boards, the D+7A, MIDI, save/restore, CPMEMUTK and the unzip-and-run
distribution.

## Possible future work (not scheduled)

- **DERAMP track-buffer / burst mode for the 88-DCDD.** This would let "fast"
  Altair CP/M builds such as `cpm22b23-56k.dsk` write correctly. It is a new
  feature, not a bug fix. The spec is at deramp.com/fdc_plus.html.
- **SDI window-mode refresh rate.** Window mode still pushes frames at 10 Hz
  (`SDI_WINDOW_MS`). Now that both pages are diffed, 30 Hz costs almost
  nothing, but it would change visible behaviour.
- **Dazzler partial-update wire message.** At present one changed pixel costs a
  full 2054-byte frame. Fixing that needs a wire-format change on both ends.

## Cross-cutting principles

- **Each UI or peripheral surface is a separate process.** fdcServer,
  dazzler-display, sdi-display, tek-display, sound-player and d7a-player are
  separate programs that talk to cpmemu over loopback TCP. This keeps
  `cpmemu.exe` console-only and lets each peripheral change without a rebuild
  of the emulator.
- **Match Z80pack where it is free or cheap, but don't make parity the goal.**
  Interop wins (disk images, ported binaries, vendored chip emulations) matter,
  but don't compromise the design to chase parity.
- **Every card defaults off.** A profile lists its complete card set, so the
  `.cnf` is the single source of truth for a machine.
- **Novel designs get a design doc first.** The `*_CARD.md` files set the
  pattern; use that format whenever a new device is non-trivial.
- **Give users period-correct responsibility instead of over-protecting
  them.** Real S-100 hardware made it easy to misconfigure (wrong jumpers,
  conflicting port claims), and the emulator takes the same stance. It reports
  errors and warnings only when something stops it from running.
- **Retire stale docs instead of patching them.** When a doc has drifted
  far from the code, the code is the truth. Prefer deleting the doc, or a
  short fresh rewrite, over a long patch-up pass.
