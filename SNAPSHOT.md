# CPMEMU Snapshot — Save / Restore Design

*Status: shipped through commit 10a79e6 (Phase 5). Snapshot framework,
six per-card hooks, MMU banks, and MCP bridge tools are all in place.
A snapshot captures the complete state needed to resume any practical
CP/M workload mid-execution.*

A **snapshot** is the cpmemu equivalent of a save state in a console
emulator: a complete capture of the emulated machine at one instant,
written to a folder on the host filesystem, restorable later. The
program running inside CP/M doesn't notice that it was saved and
resumed; from its perspective the CPU just kept executing.

Three places where snapshots earn their keep:
1. **Long debug sessions.** Save state at end of day, resume tomorrow
   from exactly where you left off.
2. **Bug repros.** When something weird happens, snapshot the moment,
   share the folder with a collaborator, they restore and see the
   exact same buggy state.
3. **Regression tests.** Save a known-good post-boot state once, then
   automated test runs restore that state, exercise some change, and
   compare results — without having to re-boot CP/M every iteration.

---

## Contents

1. [Goals](#1-goals)
2. [Non-goals](#2-non-goals)
3. [Folder layout](#3-folder-layout)
4. [manifest.txt format](#4-manifesttxt-format)
5. [cpu.bin layout](#5-cpubin-layout)
6. [ram.bin layout](#6-rambin-layout)
7. [mmu.bin layout](#7-mmubin-layout)
8. [card-*.bin layout and per-card conventions](#8-card-bin-layout-and-per-card-conventions)
9. [Invocation: MON>, control protocol, MCP](#9-invocation-mon-control-protocol-mcp)
10. [Versioning and forward/backward compatibility](#10-versioning-and-forwardbackward-compatibility)
11. [What's NOT in a snapshot](#11-whats-not-in-a-snapshot)
12. [Adding snapshot support to a new card](#12-adding-snapshot-support-to-a-new-card)
13. [Known limitations / future work](#13-known-limitations--future-work)

---

## 1. Goals

- **Complete machine state.** Restoring a snapshot puts the emulator
  into an identical configuration to when it was saved: CPU registers,
  all RAM (including alternate MMU banks), and per-card internal
  state. CP/M programs resume mid-execution without noticing.
- **Forward-portable file format.** Snapshots taken with an older
  cpmemu load cleanly on newer builds. New format sections that
  older builds don't understand are silently ignored rather than
  failing the whole restore.
- **Plain folder on disk.** No vendored ZIP library, no custom
  binary container — each snapshot is a folder containing a few
  text and binary files. Inspect with `ls` / `type` / Notepad,
  move with `xcopy`, zip with whatever the user prefers.
- **One snapshot per folder.** No multi-slot management built into
  the emulator. The OS filesystem is the snapshot manager: name
  folders whatever you want, keep as many around as disk allows,
  rename / delete / archive with normal tools.
- **Three equivalent invocations.** MON> commands for interactive
  use, control-protocol RPCs for scripts, MCP tools for Claude.
  All three call the same underlying `snapshot_save` /
  `snapshot_restore` functions in `cpmemu/src/snapshot.c`.

## 2. Non-goals

- **Not a cross-machine portable format.** Snapshots are tied to the
  cpmemu version and the host filesystem layout (DCDD drives store
  absolute host paths). Moving a snapshot between machines may
  require fixing up paths or matching ROM configurations; nothing
  in the format prevents it but nothing assists either.
- **Not a save-state slot manager.** No UI for picking a slot or
  rotating snapshots; the user manages folders directly.
- **Not for capturing peripherals' external processes.** sound-player,
  dazzler-display, tek-display, and fdcServer each run in their own
  process with their own state. Snapshot captures the bus-visible
  state that cpmemu owns; the external processes reconnect / re-render
  on the next event after restore.
- **Not transactional.** A failed mid-save snapshot can leave a
  partial folder. Caller should treat the operation as "all or
  nothing at the folder level" — if save reports an error, delete
  the folder and try again. Restore is single-pass: a failure may
  leave RAM partially overwritten with whatever was read so far,
  but never RAM and cards partially restored from different
  snapshots.
- **Not authenticated.** No checksum, no signature. Anyone with
  the folder can modify it. Same threat model as the rest of cpmemu
  (local developer tool).

---

## 3. Folder layout

A snapshot is a directory containing up to five kinds of file:

```
<snapshot_folder>/
    manifest.txt                  text, always present
    cpu.bin                       binary, always present
    ram.bin                       binary, always present (65,536 bytes)
    mmu.bin                       binary, present if MMU code path linked
    card-DCDD.bin                 binary, per registered card with a hook
    card-CP-A.bin
    card-DAZZLER.bin
    card-SOUND.bin
    card-SIO-2.bin
    card-88-2SIO.bin
    ...                           (one card-*.bin per card listed in manifest)
```

Card section files have names of the form `card-<NAME>.bin`, where
`<NAME>` exactly matches the card's `s100_card_t.name` field (as
shown by `MON> CARDS`). Names may contain hyphens (CP-A, 88-2SIO);
that's fine on every modern filesystem.

The folder is created if it doesn't already exist. If it does exist,
its contents are overwritten without prompt. Files for cards that
aren't currently registered are not written; the manifest's `cards=`
line records which were.

---

## 4. manifest.txt format

Plain UTF-8 text, CRLF line endings, key=value, one per line. Lines
are processed individually; order doesn't matter. Unknown keys are
silently ignored. Example:

```
version=2
cpmemu=0.5
saved=2026-05-23T09:30:14
cards=DCDD,CP-A,DAZZLER,SOUND,88-2SIO
```

| Key | Required | Meaning |
|---|---|---|
| `version` | yes | Snapshot manifest version (currently 2). See §10 for the upgrade rules. |
| `cpmemu` | informational | The cpmemu version that wrote the snapshot. Not validated. |
| `saved` | informational | ISO-8601 timestamp of when the snapshot was written, local time. |
| `cards` | yes | Comma-separated list of card names whose state files appear in the folder. May be empty (no cards have hooks installed). |

Other keys may appear in future versions. They will be optional and
old builds will skip them.

---

## 5. cpu.bin layout

Fixed 38-byte layout, explicit little-endian throughout. The format
is host-independent (we write each multi-byte value as a byte
sequence rather than as a memcpy of a struct) so the same snapshot
loads on any platform a future cpmemu build runs on, regardless of
native byte order.

| Offset | Size | Field |
|--------|------|-------|
| 0x00   | 2    | `pc` |
| 0x02   | 2    | `sp` |
| 0x04   | 1    | `a` |
| 0x05   | 1    | `f` |
| 0x06   | 2    | `bc` (b in high byte, c in low byte) |
| 0x08   | 2    | `de` |
| 0x0A   | 2    | `hl` |
| 0x0C   | 2    | `ix` |
| 0x0E   | 2    | `iy` |
| 0x10   | 2    | `af'` (shadow set) |
| 0x12   | 2    | `bc'` |
| 0x14   | 2    | `de'` |
| 0x16   | 2    | `hl'` |
| 0x18   | 1    | `i` (interrupt vector high byte) |
| 0x19   | 1    | `r` (memory-refresh counter) |
| 0x1A   | 1    | `im` (interrupt mode 0..2) |
| 0x1B   | 1    | `iff1` |
| 0x1C   | 1    | `iff2` |
| 0x1D   | 1    | `halted` (0 or 1) |
| 0x1E   | 8    | `cycles` (uint64, total T-states executed) |

Total: 38 bytes.

The flag-decode string (`SZ5H3PNC`) shown by `MON> REGISTER` is
not stored; it's derived on demand from the `f` byte.

---

## 6. ram.bin layout

Raw 65,536-byte dump of `g_mem[]`. No header, no padding. Offset
in the file equals address in the 16-bit address space.

ROM regions are written verbatim (RAM and ROM share the address
space; cpmemu distinguishes them via a write-protect bitmap in
`g_rom_bits`). On restore, the bytes overwrite `g_mem` directly,
including ROM regions. If the snapshot's ROM bytes don't match the
current profile's ROM, behaviour gets confusing fast — restoring
across mismatched ROM configurations is documented as a hazard,
not a supported workflow.

The write-protect bitmap itself (`g_rom_bits`) is not snapshotted.
It's set by the `ROM=` load at startup and stays in sync with whatever
the user's current profile has loaded. `g_prot_bits` (from the
`PROTECT` monitor command) is also not snapshotted, for the same
reason — config-time vs runtime distinction.

---

## 7. mmu.bin layout

Captures the Z80pack-style banked memory state: the current bank
selector plus the contents of banks 1..`MMU_MAXSEG`-1. Bank 0 is
the view in `g_mem` and is already in `ram.bin`, so it is not
duplicated here.

mmu.bin is optional. If the file is absent (Phase 1 or Phase 2
snapshots, or any future build that chooses not to capture banks),
restoring clears `g_selbnk` to 0 and zeroes all alternate banks.

Header (3 bytes):

| Offset | Size | Field |
|--------|------|-------|
| 0x00   | 1    | `version` (currently 1) |
| 0x01   | 1    | `g_selbnk` (currently selected bank, 0..`MMU_MAXSEG`-1) |
| 0x02   | 1    | `bank_mask` — bit `i` set iff bank `i` follows in the body |

Body: for each bit set in `bank_mask`, a contiguous `MMU_SEGSIZ`-byte
(0xC000 = 49,152 bytes) blob, in ascending bank order. Bit 0 of
`bank_mask` is unused (bank 0 is in `g_mem`).

A profile that doesn't use the MMU produces a 3-byte mmu.bin
(version=1, selbnk=0, mask=0). CP/M 3 with bank 1 populated produces
3 + 49,152 = 49,155 bytes. All seven alternate banks populated:
3 + 7 × 49,152 = 344,067 bytes. The sparse bitmap means the file is
only as large as the actually-used banks.

---

## 8. card-*.bin layout and per-card conventions

Each card with snapshot support writes its own `card-<NAME>.bin`
file. The file format is entirely card-specific — there is no
shared envelope beyond the convention that the **first two bytes
are a little-endian uint16 version word**. That way each card can
evolve its own snapshot format without invalidating snapshots of
unrelated cards.

Restore-side behaviour for version mismatch is the card's call.
The current implementations all follow the same conservative
pattern: log "version N unsupported; state unchanged" to stderr
and return without touching the card's state. That keeps the rest
of the restore working; the user gets a one-line warning and the
card stays in its current state (which may be the default
post-init state, which is usually fine).

Currently-implemented cards (each at version 1 unless noted):

### card-DCDD.bin (v2)

Captures complete drive subsystem state — mount info AND runtime
position:

| Size | Field |
|------|-------|
| 2 | version (2) |
| 1 | `g_selected` (0xFF for -1, otherwise drive index 0..3) |
| 1 | `g_interrupts_enabled` |
| — | 4 × per-drive block (below) |

Per-drive block:

| Size | Field |
|------|-------|
| 1 | mounted (bool) |
| 1 | readonly (bool) |
| 2 | path length (uint16 LE; 0 if not mounted) |
| N | full host path of the mounted disk image (variable, no NUL) |
| 2 | `current_track` (uint16 LE) |
| 1 | `head_loaded` (bool) |
| 1 | `sector_counter` (0..31) |
| 1 | `phase` (0..3, sNEWSEC pulse model) |
| 1 | `data_offset` (0..136 within current sector) |
| 1 | `write_enabled` (bool) |

NOT snapshotted: the host-side `FILE*`, `tracks_per_disk`
(re-derived from file size at mount), and the cached track buffer
(invalidated on restore and lazy-reloaded on next access).

On restore, the deserialize logic reconciles each drive: unmount
what shouldn't be mounted, mount what should, leave matching
mounts alone. After successful reconciliation, `dcdd_persist()`
fires so `DCDD.disks.cnf` matches the post-restore state.

### card-CP-A.bin (v1)

Three bytes: version (2 LE) + the data-switches register byte
(`g_switches`). LEDs have no persistent state of their own —
they reflect the most recent `OUT FFh` write only.

### card-DAZZLER.bin (v1)

Six bytes: version (2 LE) + enable flag (1) + mode register (1) +
framebuffer base address (2 LE). The framebuffer pixels live in
`g_mem` at `fbbase` and are already captured by `ram.bin`.

### card-SOUND.bin (v1)

Three bytes: version (2 LE) + the bus-visible state register
byte. The TCP connection to sound-player is transient and re-bound
on the next tick.

### card-SIO-2.bin / card-88-2SIO.bin (v1 each)

Per-card per-channel state. SIO-2:

| Size | Field |
|------|-------|
| 2 | version (1) |
| — | 2 × per-card block (below) |

Per-card block (SIO-2):

| Size | Field |
|------|-------|
| 1 | active (bool, was this card slot wired in the snapshot's config) |
| 1 | port_base (so restore can refuse to apply to a card at a different base) |
| 1 | last_card_control (SIO-2 only; diagnostic) |
| 3 | channel A: has_pending (1) + pending_rx (1) + last_control (1) |
| 3 | channel B: same shape |

88-2SIO is identical except the card-level `last_card_control`
byte is absent (the 6850 has no card-level control register).

NOT snapshotted: the backend pointer, baud configuration, and
the QPC-relative `tx_ready_at` (which would be meaningless after
restore — it's a host wall-clock tick). On restore, `tx_ready_at`
is reset to 0 so TxRDY/TDRE goes back to "asserted immediately".

### Not currently snapshotted

- **PTR-300** — minimal state, and the auto-FF timer field is
  wall-clock-dependent (low value to preserve).
- **modem backend** — state lives inside an SIO channel as a
  backend, not on the `s100_card_t` interface. Would need a
  separate hook mechanism.
- **APU (Am9511)** — chip context is in upstream Z80pack code we
  vendor verbatim; reaching into it would require an upstream API
  extension (see [APU_CARD.md](APU_CARD.md) for the "no upstream
  patches" rationale).
- **FIF** — no meaningful persistent state.
- **RTC** — reads host clock; nothing to save.

---

## 9. Invocation: MON>, control protocol, MCP

Three equivalent ways to drive a snapshot:

### MON> commands

```
MON> SAVE folder        snapshot to ./folder/ (or absolute path)
MON> RESTORE folder     restore from a prior snapshot folder
```

`SAVE` minimum prefix is 2 chars (`SA`); `RESTORE` is 4 (`REST`)
because the shorter forms collide with `RESET` and `REGISTER`.
See [MONITOR.md](MONITOR.md) for the full command reference.

### Control-protocol JSON-RPC

```
{"jsonrpc":"2.0","id":1,"method":"emulator.save",
 "params":{"path":"foo"}}
→ {"jsonrpc":"2.0","id":1,"result":{"path":"foo"}}

{"jsonrpc":"2.0","id":2,"method":"emulator.restore",
 "params":{"path":"foo"}}
→ {"jsonrpc":"2.0","id":2,"result":{"pc":256,"sp":65535,"cycles":12345}}
```

### MCP bridge tools

For scripted use from Claude:

```python
await emulator_save(path="foo")
await emulator_restore(path="foo")
```

All three paths funnel into the same `snapshot_save` /
`snapshot_restore` functions in `cpmemu/src/snapshot.c`. There's
no behavioural difference; pick whichever fits the workflow.

---

## 10. Versioning and forward/backward compatibility

Two layers of version numbers:

1. **Manifest version** (`version=` in manifest.txt). Bumps when
   the overall file layout changes in a way an old reader can't
   safely ignore. Currently at 2. Old (1) and current (2) both
   load.
2. **Per-card version** (first uint16 in each `card-*.bin` file).
   Bumps when one card's snapshot format changes. Each card's
   number is independent. A new field on DCDD doesn't invalidate
   APU snapshots.

Compatibility rules:

- **Old snapshot, new cpmemu** (forward compatibility): always
  works. The new cpmemu may have card hooks the old snapshot
  doesn't carry data for; those cards keep their current state.
  The MMU file may be missing; banks get zeroed.
- **New snapshot, old cpmemu**: works for fields the old version
  understands; new card sections it doesn't recognize trigger a
  per-section warning and skip. The manifest version check refuses
  unknown versions entirely (we'd need to bump manifest version to
  break a new build's reader on an old build).
- **Same major version, different card-version**: per the card
  convention, version-mismatched sections log a warning and skip.

The general posture is "best-effort restore" — never fail the
whole restore for a partial-incompatibility. The user gets
warnings on stderr; non-critical state stays at whatever the
current cpmemu's defaults are.

---

## 11. What's NOT in a snapshot

Deliberately out of scope, with rationale:

- **Disk image files.** Host filesystem owns them. CP/M re-opens
  through the BIOS / BDOS path naturally on resume. If a disk
  changed between snapshot and restore, CP/M's cached directory
  structures may be inconsistent — same hazard as hot-swapping
  a real disk under a running CP/M.
- **TCP peer connections.** Sockets can't be serialized
  meaningfully. Sound-player / dazzler-display / tek-display /
  fdcServer reconnect on next tick. Modem peers redial via the
  comm program's normal flow.
- **The host wall clock.** RTC reads live; not a snapshot
  concept.
- **Memory-protection bitmaps** (`g_rom_bits`, `g_prot_bits`,
  `g_watch_bits`). Config-time, set by the loaded ROM and the
  user's `PROTECT` commands. Re-applied at next cpmemu startup
  from the same profile. Runtime PROTECT changes are lost across
  save/restore — known limitation, low impact.
- **CPU personality + trap mode.** Z80 vs 8080 mode and the trap
  setting are config-time (set in the profile, runtime-changeable
  via `MON> MODE`). Snapshot doesn't carry them; they keep their
  current values across restore. If you snapshot in 8080 mode and
  restore on a Z80 boot, the CPU executes the snapshotted bytes
  as Z80.
- **The placeholder SIO card's backend.** When the proper
  SIO-2 / 88-2SIO cards aren't configured, cpmemu installs a
  placeholder card that wires all four port pairs to one
  console backend. That backend isn't snapshotted.

---

## 12. Adding snapshot support to a new card

Two new function pointers on `s100_card_t` (in `s100.h`), both
optional:

```c
void (*serialize)  (FILE *f);
void (*deserialize)(FILE *f);
```

The convention each implementor follows is:

1. **Pick a per-card version number** starting at 1. Bump when the
   format changes.
2. **First two bytes of the serialized output are the version**,
   little-endian (low byte first).
3. **Layout the rest however makes sense for the card.** Use
   explicit byte writes for multi-byte values (don't `fwrite` a
   struct); keeps the format host-independent.
4. **On deserialize**, read the version first. If it doesn't
   match what this build understands, print a one-line warning
   to stderr and return without touching the card's state.
5. **Only snapshot RUNTIME state**, not config-time state.
   Config-time state comes from the profile / CNF file and is
   already in place when the restore runs.

After the hooks are written, register them in the card's
`s100_card_t` initializer:

```c
static s100_card_t mycard = {
    .name        = "MYCARD",
    .port_in     = mycard_port_in,
    .port_out    = mycard_port_out,
    /* ... existing hooks ... */
    .serialize   = mycard_serialize,
    .deserialize = mycard_deserialize,
};
```

The snapshot framework discovers the hook automatically — no
registration step beyond that. The card's name lands in the
manifest's `cards=` line on the next save, and the restore-side
machinery looks up the card by name in the same registry.

---

## 13. Known limitations / future work

- **Modem state** isn't snapshotted (lives inside SIO backends
  rather than on `s100_card_t`). Adding it would need either a
  parallel "backend snapshot" interface, or a refactor of the
  modem from backend to card.
- **APU chip context** isn't snapshotted (in upstream Z80pack
  code). Adding it cleanly needs an upstream API extension
  (`am_serialize` / `am_deserialize`) so we keep the "no upstream
  patches" stance.
- **Memory-protection bitmaps** are not preserved across restore
  (see §11).
- **No compression.** A fully-populated mmu.bin is ~340 KB. If
  snapshot sizes become a problem, vendoring miniz and switching
  to compressed file formats would be straightforward.
- **No file-level integrity check.** A truncated card-*.bin file
  is detected per-card (each read short-circuits with a warning),
  but a corrupt cpu.bin or ram.bin would happily be loaded as-is.
  A trailing CRC32 per file would catch this; not yet done.

---

*CPMEMU snapshot subsystem shipped 2026-05-23, Neil Breeden & Claude.*
