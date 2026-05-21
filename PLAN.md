# CPMEMU — Feature Roadmap

This document captures the feature-development plan for CPMEMU. It is
intentionally forward-looking; see `cpmemu/src/control.c` and
`MONITOR.md` for current-state references.

## Current state (as of 2026-04-24)

- Core emulator — IMSAI 8080 MPU-A + Z80 support, S-100 bus, boots CP/M 2.2
- DAZZLER display — ported to SDL3 (separate process, TCP)
- fdcServer — FIF-protocol disk service (separate process)
- MCP bridge — control protocol TCP port (cpmemu side) + Python MCP server bridge (partially complete, see Phase 2.5)
- CPU speed throttle (V command, CPU_SPEED CNF)

## Phases

### Phase 2 — Serial framework

Everything console, terminal, and modem-related depends on this. The
current "SIO" card in `io.c` is a placeholder — it covers ports 02/03,
04/05, 22/23, 24/25 as one abstract block tied to the host TTY, but does
not actually emulate the register-level behavior of a real IMSAI SIO-2
or MITS 88-2SIO. Real programs that care about baud rates, parity, or a
second channel will not run correctly.

- **2A — Serial card abstraction.** Introduce a `serial_backend_t` vtable
  (read, write, status, reset). Backends: CMD (host console), TCP (to
  external terminal/modem/logger programs), USB-COM (Win32 `COM*:` via
  `CreateFile` + `SetCommState`). **No behavior change by default** — the
  existing simple "SIO" card continues to work until a user explicitly
  configures an SIO-2 or 88-2SIO. Unlocks 2B, 2C, 2D, Phase 4.
- **2B — SIO-2 card.** Register-level 2×8251 emulation. Replaces the
  placeholder when configured explicitly.
- **2C — 88-2SIO card.** Register-level 2×6850 ACIA emulation.
- **2D — Standalone VT terminal.** SDL or native Win32 window; VT100/ANSI
  parsing; connects to a TCP serial endpoint. Same separate-process
  pattern as `dazzler-display`.

**Deliverable:** CP/M runs with console on CMD, on an external VT
terminal window, or on a real VT100 over USB-COM — user's choice via CNF.

### Phase 2.5 — MCP bridge (in progress)

Gives Claude (and any MCP-aware client) structured access to the
emulator: monitor commands, CPU state, memory, breakpoints, console,
disk ops, events. Inserted into the plan early because every later phase
gets developed and debugged through this channel.

**Shipped:** TCP control port on cpmemu (JSON-RPC 2.0, source of
truth is `cpmemu/src/control.c`); Python `mcp-bridge` translating
MCP tool calls to the control port. Current capabilities: monitor,
cpu, memory, bp, console, dazzler, events (protocol 1).

**Remaining:**
- High-level workflow tools on the bridge side: `cpm.run_program`,
  `cpm.compile_m80`, `cpm.compile_bdsc`, `cpm.link_l80`, screenshot.
- Disk file operations proxied through cpmemu → fdcServer
  (`disk.read_file`, `write_file`, `list`, `mount`). cpmemu proxies so
  the bridge talks to one endpoint, not two.
- Atomicity for disk writes: pause CPU → write via fdcServer → resume.
- End-to-end verification of push event subscriptions (`cpu.stopped`,
  `console.tx`, `dazzler.frame`).

### Phase 3 — Sound card

Slave-processor model (not per-sample DMA). Pointer-based delivery like
DAZZLER. Audio output in a separate TCP-client program — avoids pulling
SDL_audio / synth libraries into cpmemu.

**Motivating case:** Tetris / Korobeiniki music.

**Needs a design doc before any code** — see open questions in
`memory/sound_card_notes.md` (song format, SID vs custom synth, command
port layout, timing model).

### Phase 4 — Modem card

Hayes AT-command emulation with a TCP-as-phone-line backend
(`ATDT ipaddr:port` → `connect()`). Unlocks period BBS software (BYE,
MEX, Kermit). Chosen over a raw TCP-serial bridge for authentic retro
experience.

### Phase 5 — MMU + CP/M 3

Match Z80pack MMU layout (bank-select at port 40H) for CP/M-3 disk-image
interop. Requires refactor of `mem_read`/`mem_write` to add a logical→physical
translation step, and a decision per card (DAZZLER, etc.) about whether
ROM/protect/watch bitmaps follow the logical or physical view. CP/M 3's
hybrid common-area model (upper 16K shared, lower 48K banked) needs
explicit support.

### Phase 6 — Tek 40xx emulator

Fork [Tek4010](https://github.com/rricharz/Tek4010) (GTK/X11 today),
replace the I/O layer with a TCP client, build for Windows. Drawing code
stays as-is. Unlocks PLOT10-era graphics software (FORTRAN IV, early
MUMPS graphics, RT-11 CAD).

## Cross-cutting principles

- **Separate-process for each UI/peripheral surface.** Established with
  fdcServer and dazzler-display; continues for the VT terminal, sound
  player, and Tek emulator. Keeps `cpmemu.exe` console-only.
- **Match Z80pack where free or cheap, not as a goal.** Interop wins
  (disk images, ported binaries, tooling) matter, but don't compromise
  the design chasing parity.
- **Config format will outgrow flat key=value.** Move CPMEMU.CNF to
  sections or profile files before the next wave of cards.
- **Card discoverability via monitor command.** Add a `CARDS` / `L`
  command that lists registered cards, port/memory claims, and
  connection status before the card count grows meaningfully.
- **Novel designs get a design-doc spike first.** Sound card especially;
  same discipline used for the initial control-protocol design.

## Additional items (not yet phased)

- **Save/restore state.** Snapshot CPU + RAM + per-card state for
  regression tests, debugging, and long CP/M sessions. Fits naturally
  after Phase 2's card abstraction lands.
- **Real-time clock card.** Tiny work; CP/M 3 DATE wants it. Natural
  Phase 5 sidecar.
- **Printer card.** Centronics or ASR-33 stream captured to a file.
  Useful for WordStar etc.
- **Config profiles.** Sections or separate profile files; likely a
  prerequisite to Phase 3/4 if the card count grows meaningfully before
  then.
