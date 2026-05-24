# CPMEMU Cromemco D+7A I/O — Design Notes

*Status: design notes only, no code written. Drafted for Phase C7
of the Cromemco roadmap (see `[[project-cromemco-imsai-cards]]`
in project memory).*

The Cromemco **D+7A I/O** is an S-100 card that bridges the
8080/Z80 bus to the analog world: 1 byte-wide digital port, 7
analog input channels (ADCs), and 7 analog output channels (DACs).
On real hardware, the analog channels drove things like
synthesized music (paired DACs into a mixer + speaker), speech
synthesis, lab data acquisition, slider/paddle game controls, and
contact-closure relays for the digital side.

cpmemu's existing path for analog-out programs is **post-hoc**:
capture the byte stream with `MON> LOGIO`, convert the resulting
file to a `.wav` offline, play it back. That works for testing
correctness but the iteration loop is slow, and there's no path
at all for analog *inputs*. This doc spells out the **real-time**
implementation: an S-100 card on cpmemu's side, a separate
`d7a-player` native process for audio I/O and digital-pin UI,
TCP between them.

---

## Contents

1. [Goals](#1-goals)
2. [Non-goals](#2-non-goals)
3. [Hardware overview](#3-hardware-overview)
4. [Port map](#4-port-map)
5. [Real-time timing model](#5-real-time-timing-model)
6. [The 5µs settling wait state](#6-the-5%C2%B5s-settling-wait-state)
7. [Architecture](#7-architecture)
8. [Audio mixing path](#8-audio-mixing-path)
9. [Digital I/O path](#9-digital-io-path)
10. [Analog input path](#10-analog-input-path)
11. [Wire protocol](#11-wire-protocol)
12. [Configuration](#12-configuration)
13. [Open questions](#13-open-questions)
14. [Implementation order](#14-implementation-order)
15. [References](#15-references)

---

## 1. Goals

- **Real-time analog-out audio playback.** Run MUSIC.COM,
  SPEECH.COM, or any period D+7A audio program with
  `CPU_SPEED = 4` and hear the output live, at correct pitch,
  with no offline conversion step.
- **Period-correct timing.** Each analog port access on real
  D+7A hardware imposes a 5µs settling wait. The emulator
  honours that — the program's timing loops produce the same
  sample rate they would on iron.
- **Behavior-compatible at the bus level.** Any period software
  that drives ports 18-1F (the standard D+7A address range)
  should run unchanged. Software that *doesn't* depend on the
  D+7A still works as before (card is opt-in via CNF).
- **External player process, native Windows.** Same pattern as
  `dazzler-display`, `tek-display`, `sound-player`,
  (planned) `sdi-display`. Drop the binary, point cpmemu at it.
- **Extensible beyond audio.** The same card supports the
  digital port and the analog inputs without an architectural
  rewrite — those just become additional message types over the
  same TCP channel.

## 2. Non-goals

- **Not a synthesis engine.** The D+7A is dumb hardware — a
  DAC. The CPU drives every sample. We don't add MIDI playback,
  software synths, or anything the original program didn't ask
  for. Compare with the existing **chiptune sound card**
  (port B0 → `sound-player`) which IS an event-driven synthesis
  abstraction — different card, different concept, lives
  alongside this one.
- **Not unlimited-CPU friendly.** `CPU_SPEED = 4` (or whatever
  the original target machine's clock was) is **required** for
  audio I/O to sound correct. The emulator does not attempt to
  resample around a free-running CPU. Bus-level programs that
  don't touch the analog ports are unaffected. Speech / music
  / live analog programs simply require the CPU clamp — this is
  noted in `[[arch-principles]]` as period-correct user
  responsibility.
- **No physical-hardware bridge.** Even though "talk to a real
  +/-10V analog line" is the card's original purpose, we don't
  expose a USB-DAQ pipe or similar. The wire protocol could
  accommodate one later; out of scope for first cut.
- **Not bit-exact analog timing.** The 5µs wait is modeled as
  T-state padding (20 cycles at 4 MHz), which is the granularity
  that matters for the program loops. Sub-µs settling-curve
  details that aren't observable at the bus aren't reproduced.

---

## 3. Hardware overview

Single S-100 card. Three sub-units share the bus interface:

- **8-bit digital port** — bidirectional. One byte read returns
  the state of 8 input lines; one byte write drives 8 output
  lines. On the original card these were typically wired to
  panel switches/LEDs, relay outputs for control applications,
  or to a parallel-printer-style external device.
- **7-channel DAC** — one analog output port per channel, each
  taking an 8-bit value that the DAC converts to a voltage
  (typically 0 to +10V or -10V to +10V, jumper-configurable).
- **7-channel ADC** — one analog input port per channel, each
  read returning an 8-bit sample of the current input voltage.
  ADC conversion takes a few microseconds — hence the **5µs
  settling wait state** discussed in Section 6.

The card decodes a contiguous 8-port window. Per the
cromemcosim default wiring used elsewhere in the Cromemco
roadmap:

| Card-relative offset | Function       |
|----------------------|----------------|
| +0                   | Digital port   |
| +1                   | Analog 1 (A1)  |
| +2                   | Analog 2 (A2)  |
| +3                   | Analog 3 (A3)  |
| +4                   | Analog 4 (A4)  |
| +5                   | Analog 5 (A5)  |
| +6                   | Analog 6 (A6)  |
| +7                   | Analog 7 (A7)  |

Each analog port serves dual semantics — **IN reads the ADC**
for that channel, **OUT writes the DAC** for that channel. Same
port address; physical lines are separate.

Default port base is **0x18**, giving ports 18 (digital), 19-1F
(A1-A7). Configurable.

---

## 4. Port map

Concrete port assignments for the default `0x18` base:

| Port | Direction | Function                                                |
|------|-----------|---------------------------------------------------------|
| 18h  | OUT       | Write digital output byte (8 lines)                     |
| 18h  | IN        | Read digital input byte (8 lines)                       |
| 19h  | OUT       | Write DAC A1 (8-bit unsigned, voltage scale per jumper) |
| 19h  | IN        | Read ADC A1 (8-bit sample of current input voltage)     |
| 1Ah  | OUT       | Write DAC A2                                            |
| 1Ah  | IN        | Read ADC A2                                             |
| 1Bh  | OUT       | Write DAC A3                                            |
| 1Bh  | IN        | Read ADC A3                                             |
| 1Ch  | OUT       | Write DAC A4                                            |
| 1Ch  | IN        | Read ADC A4                                             |
| 1Dh  | OUT       | Write DAC A5                                            |
| 1Dh  | IN        | Read ADC A5                                             |
| 1Eh  | OUT       | Write DAC A6                                            |
| 1Eh  | IN        | Read ADC A6                                             |
| 1Fh  | OUT       | Write DAC A7                                            |
| 1Fh  | IN        | Read ADC A7                                             |

There's no "control register" in the D+7A's port surface —
configuration (voltage range, single-ended vs differential, ADC
sample-and-hold timing) was done with on-card jumpers and the
host-side cabling. Nothing to emulate there.

---

## 5. Real-time timing model

The whole real-time story depends on **the CPU clock matching
the program's expectations**. On a real Cromemco, the program's
output loop took a known number of cycles per sample; if the
clock was 4 MHz, the inner loop running at e.g. 500 cycles/sample
produced 8 kHz audio. The 4 MHz clock IS the sample-rate clock.

In cpmemu:

- **Default CPU mode** is `CPU_SPEED = unlimited`. The host runs
  the CPU as fast as it can. A 500-cycle loop completes in
  ~100ns on a modern host → "8 kHz" samples come out at hundreds
  of kHz, audio plays at >40x speed, totally wrong.
- **For D+7A real-time:** the profile MUST set `CPU_SPEED = 4`
  (or whatever the target clock was — 4 MHz is the standard
  Cromemco). The CPU then runs at exact 4 MHz wall-clock, the
  program's output loop produces samples at the rate its author
  intended, and the emulator simply passes those samples
  straight to the audio device.

**Enforcement:** the D+7A card init reads `g_config.cpu_speed`.
If it's 0 (unlimited) and any analog port is going to be used,
log a prominent stderr warning at startup:

```
d7a: CPU_SPEED is unlimited - analog port timing will be wrong.
     For real-time audio set CPU_SPEED = 4 in your profile.
```

Doesn't refuse to install (the digital port is fine at any
clock), just warns. Period-correct user responsibility per
`[[feedback-period-correct-user-responsibility]]`.

---

## 6. The 5µs settling wait state

Every analog port access — IN or OUT — on real D+7A hardware
inserts a **5µs settling delay** on the bus. The CPU is held in
WAIT state until the ADC has converted (for IN) or the DAC has
slewed to the new voltage (for OUT). This is part of the card's
documented bus protocol, not a software polling loop.

At 4 MHz, 5µs = **20 T-states**. So an `IN A,(N)` to an analog
port takes the normal 11 T-states + 20 wait = **31 T-states**
total; `OUT (N),A` takes 11 + 20 = 31 T-states.

**Why this matters:** period software counted on the wait state
to space out its samples. If we leave it out, a tight
`OUT-INC-JNZ` loop runs ~50% faster than on real iron, and the
sample rate climbs proportionally — even with `CPU_SPEED = 4`.

### Implementation sketch

`cpu.c`'s IN/OUT instruction handlers currently hard-code
`t = 11` or `t = 12`. The cleanest minimal change:

1. Add a globally-readable `g_io_wait_states` (int) in `io.c`.
   `io_in()` and `io_out()` clear it on entry, set it before
   returning if the card dispatch added wait states.
2. Each IN/OUT case in `cpu.c` adds `g_io_wait_states` to `t`
   after the call.
3. The D+7A card's `port_in`/`port_out` for analog ports calls
   a tiny helper `io_add_wait(20)` (or `io_add_wait_us(5)` —
   either spelling works) to bump the global.

That gives any card a way to add wait states without touching
cpu.c. The MMU, RTC, CP-A, and other zero-wait cards don't
opt in; they keep the existing 11/12 T-state baseline.

### Alternative considered

Make every s100 card's `port_in`/`port_out` return the wait
count via a separate signature. Cleaner but touches every card
in the tree. Rejected on cost; the global-side-channel is local
and reversible.

---

## 7. Architecture

```
cpmemu (8080 side)                              d7a-player (host side)
─────────────────────────────────                ──────────────────────────────
cromemco_d7a_card.c
  port_out(18h..1Fh, byte):
    if digital port:
      store last_digital_out
      send DIGITAL_OUT msg                ───▶  update digital-panel widget
    if analog port:
      store last_analog_out[N]
      io_add_wait(20)        ; 5µs at 4 MHz
      if N in audio-out channel pair:
        compute mixed PCM sample
        send PCM_SAMPLE msg               ───▶  buffered FIFO (~50ms)
                                                 │
                                                 ▼
                                                 SDL3 audio device,
                                                 8 kHz default (CNF).
                                                 Audio thread pulls
                                                 samples from FIFO,
                                                 under-runs emit silence.

  port_in(18h..1Fh):
    if digital port:
      return last_digital_in (from player)
    if analog port:
      io_add_wait(20)        ; 5µs at 4 MHz
      return last_analog_in[N] (from player)
```

Three independent paths share the same TCP channel:
1. **Analog-out → audio.** The most-used path. Section 8.
2. **Digital I/O.** Section 9.
3. **Analog-in.** Section 10.

The player process owns the audio device, the digital panel
widget, the analog-input widgets. cpmemu's side is small —
8 last-written-out bytes + 8 last-read-in bytes + dispatch.

Same lifecycle as the existing sibling processes: the player is
launched independently (manually or via a launcher batch file
the user keeps). cpmemu reconnects on demand; if the player
isn't running, port writes are silently dropped and port reads
return last-known values (`0x80` = mid-voltage initially).

---

## 8. Audio mixing path

### Which DAC channels are audio?

The MUSIC/SPEECH corpus typically used **two of the seven DACs**
as a stereo (or mono-via-summing) audio source. Which two is
program-specific. Make it a CNF choice:

```
D7A_AUDIO_L = 1     ; DAC A1 → left audio channel
D7A_AUDIO_R = 2     ; DAC A2 → right audio channel
```

Defaults to `1` and `2` (matches most period programs). Set
either to `0` to skip that channel; same value for both means
mono (the byte is sent to both ears).

DAC channels not used for audio still operate as DACs from the
program's perspective (writes update `last_analog_out[N]`); they
just don't contribute to the audio stream.

### From byte to PCM

D+7A DAC bytes are **8-bit unsigned, mid-scale = 0x80**
(typical convention; the actual zero-volt point on real hardware
depends on jumpers, but software treats 0x80 as silence). Per
sample:

```c
int16_t left  = ((int)last_analog_out[D7A_AUDIO_L] - 128) << 8;
int16_t right = ((int)last_analog_out[D7A_AUDIO_R] - 128) << 8;
```

Each time the audio L or R channel gets written by the CPU, emit
one PCM_SAMPLE message carrying the most-recent (left, right)
pair. The audio device's sample rate (Section 12) determines
how the player consumes them.

### Sample-rate matching

The program writes samples at *its* loop rate (e.g. 8 kHz). The
player's audio device runs at *its* sample rate (e.g. 8 kHz or
48 kHz). Three scenarios:

1. **Program rate == device rate** (both 8 kHz): one PCM message
   per audio frame. Trivial.
2. **Program rate < device rate** (program 8 kHz, device 48 kHz):
   the player upsamples by **sample-and-hold** — each incoming
   sample is repeated 6 times. Acceptable for the period sound
   quality the source produced.
3. **Program rate > device rate** (program 16 kHz, device 8 kHz):
   the player downsamples — every other sample dropped, or simple
   averaging. Aliasing is possible but again period-acceptable.

For first cut, match player device rate to program rate (both
8 kHz, configurable). Resampling is a polish item.

---

## 9. Digital I/O path

The digital port (offset +0) is bidirectional but the two
directions are independent — writing the output latch does not
affect the input read.

### Output side

CPU writes a byte → card stores `last_digital_out`, sends
`DIGITAL_OUT(byte)` to the player. Player renders 8 LEDs in a
widget showing the latched state. Same idea as the IMSAI
`CP-A` LEDs but per-bit and visually distinct.

### Input side

Player's UI exposes 8 toggle buttons or switches; user clicks to
flip a bit. Player sends `DIGITAL_IN(byte)` to cpmemu whenever
the value changes. cpmemu's card stores it as `last_digital_in`.
CPU read returns that value.

If the player isn't connected, `last_digital_in` defaults to
`0x00` (or whatever the CNF default specifies — `D7A_DIG_IN_DEFAULT`
for "card pulled into known state when no player attached").

### Snapshot

Digital state is 2 bytes per card. Snapshot serializes both
sides.

---

## 10. Analog input path

Each ADC channel returns the current input voltage as an 8-bit
sample. Without an external feed, what does "input voltage"
mean for an emulator?

Three sources, in order of usefulness:

1. **Player-side widget.** A slider per ADC channel (0-255 range,
   labeled with the rough voltage equivalent). Useful for games
   that read joysticks/paddles. The player pushes `ANALOG_IN(N,
   byte)` to cpmemu whenever a slider moves.
2. **Synthetic generator.** A small script in the player
   (sine/square/triangle wave at a configurable frequency, ramp,
   constant) feeding a chosen ADC channel. Useful for shaking
   out program correctness when you don't want to wiggle a slider
   by hand.
3. **File playback.** A CSV/raw-byte file of timestamped samples
   that the player streams into the ADC. Useful for replaying
   captured real-world sensor traces. Defer until a real use
   case appears.

For first cut: all ADC channels return `0x80` (mid-voltage)
unless a player widget overrides. Sliders are S2 work.

The 5µs settling wait applies on reads too — `IN A,(1Fh)` takes
the full 31 T-states even if the value hasn't changed.

---

## 11. Wire protocol

TCP, default port **13753** (one above `sdi-display`'s 13752,
which itself is one above `sound-player`'s 13751). Little-endian,
length-prefixed messages.

| Cmd | Name           | Direction      | Payload                            |
|-----|----------------|----------------|------------------------------------|
| 01  | RESET          | cpmemu → player| (none) — clear all state            |
| 02  | DIGITAL_OUT    | cpmemu → player| u8 byte                            |
| 03  | DIGITAL_IN     | player → cpmemu| u8 byte                            |
| 04  | ANALOG_OUT     | cpmemu → player| u8 channel (1-7), u8 byte          |
| 05  | ANALOG_IN      | player → cpmemu| u8 channel (1-7), u8 byte          |
| 06  | PCM_SAMPLE     | cpmemu → player| i16 left, i16 right (host-endian)  |
| 07  | HELLO          | both           | u16 protocol_version, u32 sample_rate |

`PCM_SAMPLE` is a derived message — cpmemu's card synthesises
it from the audio-channel writes per Section 8. The player
doesn't need to mix; it just plays the samples. This keeps the
client (player) thin and the audio policy (which channels are
audio, mono vs stereo, mixing formula) on the cpmemu side where
it's CNF-driven.

If the player wants raw per-channel ANALOG_OUT for scope/meter
visualisation, those are sent in addition to PCM_SAMPLE.

Reconnect / drop semantics: identical to `sound-player`. cpmemu
buffers nothing during a disconnect; samples emitted while the
player is down are lost. On reconnect, cpmemu re-sends the
current `last_analog_out[]` and `last_digital_out` so the
widgets resync.

---

## 12. Configuration

```
D7A           = on               ; card-level enable (default off)
D7A_PORT_BASE = 18               ; first port (digital); analog A1..A7 at +1..+7
D7A_HOST      = 127.0.0.1        ; player TCP host
D7A_PORT_TCP  = 13753            ; player TCP port
D7A_AUDIO_L   = 1                ; DAC channel feeding audio left (1..7, 0=off)
D7A_AUDIO_R   = 2                ; DAC channel feeding audio right (1..7, 0=off)
D7A_SAMPLE_RATE = 8000           ; PCM sample rate sent to player (Hz)
D7A_DIG_IN_DEFAULT = 00          ; digital-in value when player isn't connected (hex byte)
```

If `D7A = on` but `CPU_SPEED` is unset/unlimited, log the
audio-timing warning from Section 5.

If `D7A_AUDIO_L` and `D7A_AUDIO_R` are both `0`, the audio path
is disabled entirely (no PCM_SAMPLE messages). Useful for
non-audio D+7A workloads (lab data acquisition, control output).

---

## 13. Open questions

1. **Which port base does period software actually use?** The
   plan-doc memory entry says cromemcosim uses ports 24-31
   (`0x18`-`0x1F`). Confirm against the MUSIC/SPEECH source
   listings or by tracing what those programs OUT to. If
   `0x18` is right, the default config above matches.
2. **DAC zero-point.** 0x80 = silence is convention for 8-bit
   unsigned audio; verify against an actual MUSIC.COM trace
   that silence is `0x80` (not `0x00`). The card might
   bias-shift internally.
3. **Stereo vs mono mixing for the speaker.** The user notes
   that on real hardware "two voltages are mixed and sent to a
   speaker" — so mono summing might be more period-accurate
   than stereo separation. CNF should allow
   `D7A_AUDIO_MIX = stereo | mono-sum | mono-avg` to let the
   user choose.
4. **Audio buffer policy.** What buffer depth in d7a-player?
   Too shallow (e.g. 10ms) means small CPU pauses cause audible
   gaps. Too deep (e.g. 500ms) means perceptible
   user-input-to-sound latency. Start at ~50ms, make it CNF.
5. **What about the digital "control byte"?** Some D+7A
   variants reserved certain digital-out bits for ADC channel
   selection (the chip used a multiplexer; one byte to the
   digital port latched the ADC channel, then the analog port
   was read). The standard Cromemco D+7A doesn't work this way
   — it has 7 dedicated analog ports — but verify before
   shipping.
6. **CPU_SPEED sanity check.** What's the actual sample rate
   of the MUSIC.COM / SPEECH.COM programs on the disk? Some
   may want 4 MHz × something-other-than-500 cycles, yielding
   a different rate. If they're not all 8 kHz, the
   `D7A_SAMPLE_RATE` CNF gives the user a knob; if they're
   wildly different from 8 kHz, we may want to auto-detect by
   timestamping the first N samples and inferring rate.

---

## 14. Implementation order

| Phase  | Scope                                                                                          |
|--------|------------------------------------------------------------------------------------------------|
| C7.1   | `cromemco_d7a_card.c` — s100 card claiming 8 ports. Loopback: analog OUT stores byte; analog IN reads back stored byte (echoes). Digital both directions echo via stored bytes. No external process yet. `MON> CARD` lists it. |
| C7.2   | 5µs settling wait state implementation: `g_io_wait_states` in io.c, cpu.c IN/OUT instructions add it, D+7A analog port handlers call `io_add_wait(20)`. Verifiable by tracing a tight `OUT-INC-JNZ` loop and confirming each iteration takes ~62 T-states vs. ~32 without the wait. |
| C7.3   | `d7a-player/` skeleton — native Windows SDL3 binary, sibling layout to `dazzler-display/`. TCP listen, accept connect, log received messages to stdout. No audio device yet. |
| C7.4   | Wire protocol from Section 11 — HELLO/RESET/DIGITAL/ANALOG/PCM_SAMPLE. cpmemu side sends ANALOG_OUT on every DAC write; player just logs. |
| C7.5   | Audio device in d7a-player — SDL3 audio queue, 8 kHz default, plays PCM_SAMPLE messages live. **Milestone: MUSIC.COM with CPU_SPEED=4 sounds right in real time.** |
| C7.6   | Digital I/O panel in d7a-player — 8 LEDs (output), 8 toggle buttons (input). |
| C7.7   | Analog input sliders in d7a-player — 7 sliders, ANALOG_IN messages when moved. |
| C7.8   | Snapshot serialize/deserialize for the card's 16 bytes of state. |
| C7.9   | Profile additions — `cromemco.cnf` or a sibling `cromemco-music.cnf` with `D7A = on`, `CPU_SPEED = 4`, a MUSIC.COM disk image. End-to-end: launch profile → music plays. |
| (later)| Synthetic-waveform generator in player (sine/square/triangle at configurable freq). |
| (later)| File-playback into ADC channels (replay captured sensor traces). |
| (later)| Auto-detect sample rate from inter-write timing if `D7A_SAMPLE_RATE` is unset. |

C7.1-C7.5 is the meaningful first delivery (audio playback
works). C7.6-C7.9 fills in the corners. The (later) items defer
until a specific user need surfaces.

---

## 15. References

- **Existing sibling-process precedents in this repo:**
  - [`SOUND_CARD.md`](SOUND_CARD.md) — concrete TCP wire
    protocol with framed messages, drop-and-reconnect handling,
    versioning. The audio-buffer story applies here too.
  - [`SDI_CARD.md`](SDI_CARD.md) — same architectural shape
    (s100 card + sibling SDL3 process via TCP). The SDI doc and
    this one are deliberately parallel.
  - [`dazzler-display/`](dazzler-display/) — already-shipped
    external display process; reference for SDL3 setup, install
    batch file, sibling layout.
  - [`sound-player/`](sound-player/) — already-shipped external
    audio process. **Different model** (event-driven note
    commands vs. PCM stream), but the lifecycle and TCP
    framing are useful references.
- **Project memory:**
  - `[[project-cromemco-imsai-cards]]` — Cromemco roadmap;
    C7 entry now points here.
  - `[[arch-principles]]` — separate-process I/O pattern,
    period-correct user responsibility (justifies the
    `CPU_SPEED = 4` requirement instead of resampling around
    unlimited CPU).
  - `[[feedback-period-correct-user-responsibility]]` — direct
    quote from the user supporting the "real hardware had this
    constraint, we model it" stance.
- **Cromemco D+7A documentation:** none currently in the
  `D:\VisualStudio\CPMEMU\Cromemco\manual\` tree. The
  cromemcosim source `iodevices/cromemco-d+7a.c` (when
  inspected) and the period Cromemco datasheets are the
  reference. Acquiring a D+7A user manual would help nail down
  Section 13 open questions before shipping.
- **Period software:** MUSIC.COM / SPEECH.COM on the
  Cromemco-corpus disks. The first wins come from running these
  and verifying the audio matches expectations (`CPU_SPEED=4`
  + audio enabled + ear test).
