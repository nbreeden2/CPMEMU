# CPMEMU Sound Card — Design Specification

*Status: draft for discussion. Nothing is built from this yet.*

The Phase 3 sound card is, in essence, a **stripped-down Commodore 64
audio section on an S-100 card**: a slave 65C02 + a SID chip + a
ROM cartridge holding up to 16 pre-burned songs. The CP/M-side 8080
talks to it through one byte at one port — start a song by index
(once or looping), stop, and poll for end-of-song. That's it. The
card has no dependency on CP/M memory, no DMA, no protocol
negotiation. From the 8080's perspective it behaves exactly like a
printer port that happens to make music.

This is a card that could be physically built today (65C02 + 6581/8580
+ EPROM + 8255-class S-100 latch) and we hold the emulated card to
the same constraints.

---

## Contents

1. [Goals](#1-goals)
2. [Non-goals](#2-non-goals)
3. [Architecture](#3-architecture)
4. [Bus interface](#4-bus-interface)
5. [Cartridge model](#5-cartridge-model)
6. [Audio player and TCP protocol](#6-audio-player-and-tcp-protocol)
7. [Behavior edge cases](#7-behavior-edge-cases)
8. [Hardware-side notes](#8-hardware-side-notes)
9. [Open questions](#9-open-questions)
10. [References](#10-references)

---

## 1. Goals

- **Authentic 1980s sound** without burning the 8080's ~2 MHz cycle
  budget on synthesis. Slave-processor card model — same shape real
  S-100 SID cards used.
- **Trivial CP/M-side API.** Three operations, one byte each: stop,
  play song N once, play song N looping. A read tells you whether
  a song is still playing and in which mode. Inline assembly fits in
  a handful of bytes. No driver, no buffer, no state machine on the
  8080 side.
- **Cartridge metaphor.** Songs live in firmware (the cart). The
  CP/M program asks for "song 3" and the cart firmware knows what
  song 3 is. Format details (SID vs MIDI vs WAV) are entirely a
  cart concern; the bus does not see them.
- **External audio program** that connects over TCP and renders the
  actual audio. Avoids dragging SDL_audio + libsidplayfp into the
  emulator core — same architecture as `dazzler-display`.
- **Day-one demo target — Tetris/Korobeiniki**, on a `tetris` cart
  whose slot 0 is `korobeiniki-tetris-theme.mid` (SMF1, GB
  voicings). Slot 1 onward can hold the SID variants.

## 2. Non-goals

- **No DMA, no pointers, no length detection.** The 8080 never
  hands the card a memory address. The card never reads CP/M RAM.
- **No real-time synth API.** The 8080 cannot drive SID registers
  at sample rate. Don't try.
- **No load step.** Songs are pre-burned in the cart; play is
  instant. No BUSY bit, no error register, no timeouts.
- **No volume, pause, tempo, or metadata commands on the bus.**
  The cart's voicing is the cart's. Host adjusts host volume.
- **No multi-card setup.** One sound card per cpmemu instance. The
  protocol leaves room to add a second base port later, but day-one
  is single.
- **No tracker formats** (MOD/XM/IT/S3M). Sample-based formats with
  bundled banks don't fit the cart-firmware idiom and add tooling
  that doesn't pay for itself. SID and MIDI cover the use case.
- **No save-state for in-flight playback.** A cpmemu snapshot
  resumes silently; CP/M re-issues the play if it wants audio.

---

## 3. Architecture

```
 CP/M program        cpmemu                       Audio player
                  (S-100 emulation)            (separate TCP-client
                                                    program)
   ┌─────────┐    ┌──────────────────┐         ┌─────────────────┐
   │ OUT B0h │ ─→ │  sound card      │ ──TCP─→ │ cart loader     │
   │ IN  B0h │ ←─ │  (one-byte       │   sock  │ + format dispatch│
   └─────────┘    │   command/status)│         │ (SID, MIDI, WAV)│
                  └──────────────────┘         │ → sounddevice    │
                                               └─────────────────┘
                                                       │
                                              cart dir on host:
                                              carts/tetris/
                                                  0.mid
                                                  1.sid
                                                  2.sid
                                                  ...
```

Three independent processes:

1. **CP/M program / 8080 firmware** — writes a single byte to one
   S-100 port to start (once or looping) or stop a song; reads the
   same port to poll the current playing state.
2. **cpmemu sound card emulation** — registers one port (default
   B0h), translates the bus byte into a TCP frame, mirrors the
   currently-acknowledged state on the read side. Keeps no song
   data of its own.
3. **Audio player** — owns the cart directory, the synth libraries,
   and the audio device. Does the actual rendering.

The card and the player are decoupled: either can be restarted
without rebooting CP/M; the card silently drops audio if the player
is unreachable, the same way the FIF card silently returns
`NOT_READY` when fdcServer is down.

**Integration into cpmemu's S-100 layer.** The card registers a
standard `s100_card_t` with three callbacks: `.port_in` and
`.port_out` for the single bus port, plus `.reset` so the card stops
playback when MON> `R` is pressed or `cpu.reset` fires over the
control protocol. The reset callback is the same code path as
receiving STOP on the bus — see [§7](#7-behavior-edge-cases).

---

## 4. Bus interface

The card claims **one port, default `B0h`**, configurable in
`CPMEMU.CNF` as `SOUND_PORT=B0`. Not memory-mapped.

### 4.1 Write

One byte. Bit 4 is the play/stop bit, bit 5 is the loop modifier,
lower nibble is song index.

```
   bit:  7  6  5  4   3  2  1  0
        ┌──┬──┬──┬──┬──┬──┬──┬──┐
        │ 0  0 │lp│cmd│  song #  │
        └──┴──┴──┴──┴──┴──┴──┴──┘
         ^^^^^  ^   ^   ^^^^^^^^^
         must   │   │   0..15
         zero   │   │
                │   command bit (1 = play, 0 = stop)
                loop modifier (only meaningful with bit 4 = 1)
```

| Byte    | Meaning |
|---------|---------|
| `0000_xxxx` | **STOP** — stop playback. Bits 5 and 0..3 ignored. |
| `0001_nnnn` | **PLAY ONCE** — play song `nnnn` (0..15) through to its end, then auto-stop. |
| `0011_nnnn` | **PLAY LOOP** — play song `nnnn` (0..15) on repeat until STOP. |
| anything with bits 7..6 nonzero | **must be zero**; current firmware ignores the write |

Bits 7..6 are spec'd `must be zero` (not `reserved`) so a future card
revision can use them without compatibility worries — no software
that sets them to 1 today should expect those bits to keep their
meaning tomorrow.

**PLAY always starts at the song's beginning.** There is no resume
or pause concept: the cart's replay engine is reinitialized on every
PLAY. Stopping (via STOP, end of a once-mode song, an empty slot, an
S-100 RESET, or a player disconnect) discards play state; the next
PLAY for the same song starts the song over from bar 1.

### 4.2 Read

The same port. Read returns the currently-acknowledged playing state:

| Byte    | Meaning |
|---------|---------|
| `0000_xxxx` | playback stopped or once-mode song reached its end (bit 5 and lower nibble undefined; treat as zero) |
| `0001_vvvv` | song `vvvv` is playing in **once** mode (will auto-stop at end) |
| `0011_vvvv` | song `vvvv` is playing in **loop** mode (until STOP) |

The status mirrors the command space: read reports the most recent
write that the audio player has acknowledged. There is no separate
busy/error/connected bit. If you wrote `0x12` and the player is
running with a cart whose slot 2 is populated, a subsequent read
returns `0x12` until the song ends; if you wrote `0x32` (loop mode),
reads return `0x32` until you write a STOP. If the slot is empty (or
the player is offline, or the player crashed mid-song, or a once-mode
song reached its end), the read drops back to `0x0X`.

**End-of-song polling.** In once mode, a CP/M program can wait for
the song to finish by polling `IN SOUND_PORT` and watching for bit 4
to clear — no STOP write required. The card flips bit 4 to 0 the
moment the player reports the song done.

### 4.3 CP/M-side library (sketch)

```
        ; Play song A (0..15) once; auto-stops at end. Trashes A.
SPLAY1: ANI  0FH               ; clamp to song range
        ORI  10H               ; PLAY-once
        OUT  SOUND_PORT
        RET

        ; Play song A (0..15) on a loop. Trashes A.
SPLAYL: ANI  0FH               ; clamp to song range
        ORI  30H               ; PLAY-loop
        OUT  SOUND_PORT
        RET

        ; Stop playback. Trashes A.
SSTOP:  XRA  A
        OUT  SOUND_PORT
        RET

        ; Read current state into A. Bit 4 set ⇒ playing,
        ; bit 5 set ⇒ loop mode, low nibble ⇒ song index.
SSTAT:  IN   SOUND_PORT
        RET

        ; Block until the current once-mode song ends. Trashes A.
SWAIT:  IN   SOUND_PORT
        ANI  10H
        JNZ  SWAIT
        RET
```

A handful of CP/M routines, no buffer, no FCB.

---

## 5. Cartridge model

### 5.1 On real hardware

A physical cart is a small PCB containing an EPROM (or flash) that
holds the song data plus the 65C02 replay code that walks it. The
cart edge connector mates with a slot on the sound card; the
65C02's address/data lines reach into the cart through that
connector. Power-on reset of the slave processor reads from the
cart, indexes its song table, and waits for the S-100 latch.

Carts are **physically swappable**. The user picks a cart suited
to the software they're running. There's no "cart store" protocol
on the bus — the bus has no idea a swap happened.

### 5.2 In the emulator

A cart is a **directory on the host** containing 0..16 song files
named by their slot index:

```
sound-player/carts/tetris/
    0.mid      ← korobeiniki-tetris-theme.mid  (renamed for slot)
    1.sid      ← Tetris_Korobeiniki.sid
    2.sid      ← Tetris_GB.sid
    3.sid      ← Tetris_plus.sid
    ...
```

Files are named `<slot>.<ext>` where `<slot>` is `0`–`15` and
`<ext>` tells the player which decoder to use (`.sid` → libsidplayfp,
`.mid` → FluidSynth, `.wav` → straight PCM playback). Missing slots
are simply absent files; the player treats them as empty.

The audio player is launched with `--cart <dir>` pointing at the
directory. **Swapping carts** = stop the player, relaunch with a
different `--cart`. cpmemu doesn't need to know.

The repo ships at least one cart in `sound-player/carts/` for the
demo case. Users can curate their own carts by dropping files into
a directory of their choice.

---

## 6. Audio player and TCP protocol

cpmemu's sound card connects out to a TCP server hosted by the
audio player. Default `127.0.0.1:13751` (one above DAZZLER's 13750
so both cards can be active without colliding). Configurable in
`CPMEMU.CNF` as `SOUND_HOST` and `SOUND_PORT_TCP` (kept distinct
from the bus port name). Connect attempt on first activity; on
failure, the card ignores writes and returns `0x00` on reads.
Reconnect on next activity.

### 6.1 Wire protocol

Same length-prefixed binary framing as elsewhere in the project,
big-endian:

```
┌──────────┬──────────┬─────────────────┐
│ length   │ frame    │ payload         │
│ (u16 BE) │ type     │ (length - 1     │
│          │ (u8)     │  bytes)         │
└──────────┴──────────┴─────────────────┘
```

Frame types — cpmemu → player:

| Code | Name | Payload | Meaning |
|---|---|---|---|
| 0x01 | PLAY | u8 song (0..15), u8 flags | Start the cart's song N. Flags bit 0 = 1 → loop forever; bit 0 = 0 → play once and auto-stop. Other flag bits reserved (must be zero). |
| 0x02 | STOP | — | Stop playback |
| 0x03 | PING | — | Connection check |
| 0x04 | CART_QUERY | — | Ask the player to describe its current cart |

Frame types — player → cpmemu:

| Code | Name | Payload | Meaning |
|---|---|---|---|
| 0x80 | NOW_PLAYING | u8 song, u8 flags | Player has started song `song`. Flags bit 0 echoes the mode (1 = loop, 0 = once) so the card's read register reports it back to CP/M. |
| 0x81 | NOW_STOPPED | — | Player has stopped (explicit STOP, empty slot, decoder error, **or once-mode song reached its end**) |
| 0x82 | PONG | — | Reply to PING |
| 0x83 | CART_INFO | see below | Reply to `CART_QUERY` — what the cart contains |

`CART_INFO` payload layout:

```
  u8  n_slots                     count of populated slots (0..16)
  for each slot:
      u8  slot_index              0..15
      u8  format_code             0=unknown, 1=MIDI, 2=SID, 3=WAV
      u8  name_len                bytes following (≤ 32)
      u8  name[name_len]          UTF-8 / ASCII filename, no NUL terminator
```

Empty slots are simply omitted; the receiver iterates `n_slots`
entries. Names are truncated to 32 bytes if a real filename is
longer (avoids needing a larger receive buffer on cpmemu's side).

The card's read register is driven by `NOW_PLAYING` / `NOW_STOPPED`:
the latest such message is what `IN B0h` returns. The flags byte in
`NOW_PLAYING` populates bit 5 (loop mode) of the read register; bit 4
follows the play/stopped state. cpmemu does not infer state — it
reflects the player. End-of-song in once mode is a player-driven
event: when the renderer sees the song reach its end, it emits
`NOW_STOPPED`, which clears the read register to `0x00` without any
write from the 8080.

That's the entire protocol. No song bytes on the wire, no format
tags, no error codes — empty slots and decoder failures both surface
as `NOW_STOPPED`.

### 6.2 The audio player itself

Reference implementation is a Python program in `sound-player/`,
parallel to `dazzler-display/` and `mcp-bridge/`.

Stack:
- TCP server, single concurrent client (cpmemu).
- Cart-directory loader: on `--cart`, scans for `0.<ext>` ..
  `15.<ext>` and pre-loads what's there into per-slot decoder
  state. Missing slots silently absent.
- Per-format decoders:
  - `.sid` → `pylibsidplayfp` or shell out to `sidplayfp`
  - `.mid` → `pyfluidsynth` with a bundled chiptune SoundFont
    (so files like the GB Korobeiniki render with their authored
    square/wave/noise voicings, not General-MIDI piano)
  - `.wav` → straight PCM playback
- One PCM output thread (`sounddevice` or `pyaudio`), one TCP
  receive thread, a small ring buffer between them.
- On `PLAY n` for a missing/un-decodable slot: send `NOW_STOPPED`
  and emit no audio.

CLI sketch:
```
sound-player --cart carts/tetris --port 13751 --soundfont chiptune.sf2
```

Single-client, localhost-only. Same posture as the rest of the
project's TCP-client programs.

---

## 7. Behavior edge cases

| Situation | What happens |
|---|---|
| 8080 writes `0x12` (PLAY-once) for empty slot 2 | Card forwards `PLAY 2, flags=0` to player. Player halts any currently-playing song, then sends `NOW_STOPPED` because slot 2 is empty. Read returns `0x00`. **A PLAY for a missing slot is destructive to whatever was playing before** — same as a STOP write, plus the NOW_STOPPED ack. |
| 8080 writes `0x32` (PLAY-loop) for empty slot 2 | Same as above — empty slot ⇒ stop current song and reply `NOW_STOPPED` regardless of mode. Read returns `0x00`. |
| 8080 writes `0x12` while player is offline | Card has no live socket; write is discarded. Read returns `0x00`. |
| **Once-mode song reaches its end** | Renderer detects end-of-song, emits `NOW_STOPPED`. Card's read register flips bit 4 to 0 (state ⇒ `0x00`) without any write from the 8080. CP/M can poll for this. |
| Player connection drops mid-song | Card flips state to stopped. Read returns `0x00`. Next write triggers reconnect attempt. |
| 8080 writes `0xFF` (top 2 bits set) | Spec'd "must be zero". Card ignores the write. Read still returns the previous state. |
| 8080 writes `0x05` (stop with garbage in bit 5 / low nibble) | Treated as STOP. Lower nibble and bit 5 of a stop are "don't care". |
| `cpu.pause` from monitor / control protocol | Audio keeps playing (real-time, decoupled from emulator tick). |
| **S-100 RESET** (front-panel button or MON> `R`) | Card stops playback, sends STOP to player, status returns to `0x00`. Identical effect to receiving STOP on the bus. Wired through the card's `.reset` callback (see §3); MON> `R` propagates via `s100_reset_all()`, which the control protocol's `cpu.reset` already calls. |
| cpmemu is restarted (not the player) | Player notes the disconnect, halts audio. New cpmemu connects in, no song playing. 8080 must re-issue PLAY if it wants audio. |
| Player is restarted (not cpmemu) | Card sees the disconnect, flips to stopped, reconnects on next write. |
| `cpmemu` save-state / restore | Card emerges with state stopped. CP/M code is responsible for re-issuing PLAY if it cares. |

---

## 8. Hardware-side notes

The emulated card is calibrated to a buildable real-world card:

| Real component | Role |
|---|---|
| **65C02 (or 65C816)** | Slave processor; runs the SID replay loop |
| **6581 or 8580 SID** | The actual synth chip |
| **27C256 EPROM (or flash)** | Cartridge; holds song data + replay code |
| **Cart edge connector** | Physical swap path |
| **74LS373 / 8255** | S-100 bus latch; the one-byte port surface |
| **Audio output jack** | Out to a speaker / amp |

Power-on, the 65C02 boots from the cart, idles waiting for the
S-100 latch to indicate a play command. On `OUT B0h, 0x1n` (PLAY-
once) or `OUT B0h, 0x3n` (PLAY-loop) the 8080 latches the byte; the
slave reads it on its next poll, looks up song `n` in its cart table,
records the loop bit, and starts the replay engine. When the replay
engine signals end-of-track, the slave checks the loop bit: if set,
it restarts the song from the top; if clear, it halts playback and
clears bit 4 of the "now playing" register so a polling 8080 sees
the song has ended. On `OUT B0h, 0x0X` the slave halts playback
unconditionally and parks the SID at zero-volume.

The status read works the same way in reverse: the slave keeps a
"now playing" register exposed to the S-100 latch; the 8080 reads
it and gets `0x00` (idle / song ended), `0x1n` (once mode), or
`0x3n` (loop mode) mirroring the cart's actual state.

The real card cannot be in `BUSY` (no DMA), cannot fail to load
(songs are ROM), and cannot have a malformed input (bus byte is
2 bits constrained, 4 bits enumerated, with a single mode bit on
top). The emulator preserves these invariants.

---

## 9. Open questions

1. **Default cart for the demo.** Cart name `tetris/`, slot 0 =
   `korobeiniki-tetris-theme.mid`, slot 1+ = the HVSC SID variants.
   Trivial to populate from `cpmemu/sound/songs/`. No code work
   needed beyond a copy + rename.
2. **Default chiptune SoundFont for MIDI playback.** Need to pick
   a small (<2 MB), permissively licensed chiptune SF2 to ship in
   `sound-player/soundfonts/`. Search results pending; if nothing
   suitable surfaces, we synthesize one from a few square / saw /
   triangle / noise patches by hand, which is a half-day's work.
3. **Player implementation language.** Python for v1 (matches
   `dazzler-display` precedent and we've already wired up that
   shape). C with SDL_audio is an option later if anyone cares
   about not having a Python runtime on the host.

---

## 10. References

- Standard MIDI File specification (SMF 1.0):
  <https://midi.org/standard-midi-files-specification>
- FluidSynth: <https://www.fluidsynth.org/>
- pyfluidsynth: <https://github.com/nwhitehead/pyfluidsynth>
- High Voltage SID Collection: <https://www.hvsc.c64.org/>
- libsidplayfp: <https://github.com/libsidplayfp/libsidplayfp>
- DeepSID online player: <https://deepsid.chordian.net/>
- Project precedent: `CONTROL_PROTOCOL.md` (spec format),
  `dazzler-display/` (separate-program TCP-client pattern),
  `mcp-bridge/` (Python-side audio-player template).
- Roadmap entry: `PLAN.md` § Phase 3.
- Memory: `memory/sound_card_notes.md`.

---

*Open for review. Once this is settled, implementation order is:*
1. *Stub `cpmemu/src/sound.c` registering port B0h, hard-wired
   echo-back of writes (no TCP yet) — verifies bus integration.*
2. *`sound-player/` skeleton: TCP server, cart loader, MIDI
   playback path against the GB Korobeiniki MIDI.*
3. *Wire cpmemu ↔ player; end-to-end smoke test from CP/M asm.*
4. *Add SID path via libsidplayfp, validated against the corpus
   in `cpmemu/sound/songs/`.*
5. *Polish: reconnect handling, monitor command for cart info,
   docs.*
