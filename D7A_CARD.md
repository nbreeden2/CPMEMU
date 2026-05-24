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
(A1-A7).

### Bipolar vs unipolar voltage mode

Each analog channel (ADC and DAC) is independently jumpered for
one of two voltage ranges on real D+7A hardware:

- **Bipolar** — signed 8-bit, **-2.5V to +2.5V**. Byte `0x80` =
  **0V** (mid-scale). `0x00` = -2.5V, `0xFF` = +2.5V. The natural
  mode for AC audio: silence sits at `0x80` and the waveform
  swings symmetrically around it.
- **Unipolar** — unsigned 8-bit, **0V to +5V**. Byte `0x00` = 0V
  (rail-to-rail bottom), `0xFF` = +5V. Used when the program
  outputs a positive-only signal — DC control voltage, raw 0-255
  unsigned PCM, lab outputs that drive a positive-only actuator.
  AC audio in unipolar mode still works (program writes around
  `0x80` for a +2.5V DC bias; a DC-blocking cap on the speaker
  removes the bias), but the silence point is the program's
  convention rather than the card's.

The byte value on the bus is the same in both modes — what changes
is the **voltage interpretation**. Since cpmemu has no actual
voltages (we render to audio devices and widget readouts), what
matters for us is:

- **Audio playback:** the **center point** for AC signals. Both
  modes typically center on `0x80` for AC content, so the same
  `(byte - 128)` recentering works for both. The player's mixing
  math (Section 8) treats this as default.
- **Non-audio use** (DC measurement / DC output / paddle reads):
  the player may need a per-channel mode hint so its slider/LED
  readout shows volts correctly. A future polish item.

For **first cut**, the player assumes **bipolar / center=0x80**
for every audio channel. This is the dominant convention for
MUSIC/SPEECH and the closest to "just works." Per-channel mode
config is in the open-questions list.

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

cpmemu's card is **dumb** — it forwards every CPU port access as a
typed event over TCP, with no audio policy on the bus side. All
audio routing / mixing / sample-rate decisions live in the player,
where they can be changed without rebuilding the emulator.

```
cpmemu (8080 side)                              d7a-player (host side)
─────────────────────────────────                ──────────────────────────────
cromemco_d7a_card.c                              maintains last_dac[7],
  port_out(18h..1Fh, byte):                      last_digital_out.
    if digital port:                             Loads its own config:
      store last_digital_out                       audio_left  = 1, 3
      send DIGITAL_OUT msg               ───▶      audio_right = 1, 3
    if analog port:                                sample_rate = 8000
      store last_analog_out[N]                   On ANALOG_OUT(N, byte):
      io_add_wait(20)        ; 5µs at 4 MHz       update last_dac[N]
      send ANALOG_OUT msg                ───▶    (no audio side-effect)

                                                 Audio thread, independently
                                                 ticking at sample_rate Hz:
                                                   read current last_dac[]
                                                   mix L = avg(left set) - 128
                                                   mix R = avg(right set) - 128
                                                   (optional one-pole IIR LPF)
                                                   push S16 LR frame to SDL3
                                                 → mirrors how the real DAC +
                                                 cap pair worked: DAC latches
                                                 the byte continuously, cap
                                                 and speaker integrate.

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

**The D+7A DACs are 8-bit. The wire protocol carries 8-bit
per-channel events. All audio routing and mixing happens on the
player side; cpmemu sends raw per-port writes and is otherwise
ignorant of "audio".**

### Why mixing lives in the player, not cpmemu

Real D+7A hardware had **no audio mixer on the card** — the seven
DAC outputs were just seven voltage lines on the back panel. If
you wanted "DAC A1 + DAC A3 averaged into a speaker," you wired
A1 and A3 into a passive summing network and ran the output to
the speaker. Which channels were audio and how they were combined
was a *cabling* decision, not a *card* decision.

The emulator mirrors that. cpmemu's card forwards every CPU port
write as an `ANALOG_OUT(channel, byte)` event over TCP. The
player keeps a `last_dac[7]` table updated on every event, and
its own config describes the "cabling":

```
# d7a-player config (player-side, NOT in cpmemu's CNF)
audio_left  = 1, 3        # sum DACs A1 + A3, averaged
audio_right = 2, 4        # sum DACs A2 + A4, averaged
sample_rate = 8000        # the program's expected write rate
```

That puts the "Sum A1 with A3" decision exactly where it belongs:
in the thing that knows what cabling the user has in mind. A
different program with different cabling expectations gets a
different player config; cpmemu doesn't change.

### From event to mixed sample — timer-driven, not event-driven

ANALOG_OUT messages **just update** `last_dac[]`. They do not
themselves emit audio samples. A separate audio thread inside
the player runs at the configured `sample_rate` (e.g. 8 kHz)
and on each tick:

1. Read current `last_dac[]` (atomic snapshot).
2. Left sample = `(sum(last_dac[L1..Ln]) - 128 * N) / N`, where
   N is the size of the left mix-set. Recenters around 0 and
   averages instead of summing — mirrors how a passive summing
   network would have behaved on real hardware (no clipping
   if both DACs are at full-scale).
3. Same for right sample.
4. Optional one-pole IIR low-pass filter (Section 8.3 below).
5. Push one S16 stereo frame to the SDL3 audio device.

**Why timer-driven, not event-driven:** PLAYZ80 / SAY's CPU
loop writes A1, settles 5µs, writes A3, all within a ~10µs
window per audio sample. If we emitted one mixed sample per
incoming ANALOG_OUT message, we'd produce a burst of two
samples ~5µs apart per audio frame (200 kHz of intermediate-
state garbage) and the "between-writes" sample would be wrong
(A1 updated, A3 still old). Real hardware doesn't see this
because the DAC latches the byte continuously and the speaker
+ cap integrate over a much longer time window. Sampling at
the audio rate on a separate clock matches that integration
behaviour exactly.

Promotion from 8-bit signed centered to whatever the SDL3 audio
device wants (S16, F32, U8) happens at the device-push boundary.
For S16, multiply by 256. For F32, divide by 128.0. The wire
protocol does not commit to a device format.

### Optional one-pole IIR low-pass filter

Real D+7A audio wiring put a small smoothing cap at the speaker
side of the resistor sum, forming an RC low-pass. That cap did
**two** jobs:

- Smoothed quantization steps between consecutive DAC bytes
  (so e.g. 0x80 → 0x81 came out as a soft curve rather than a
  hard step).
- Smoothed any sub-sample-period jitter (the 5µs gap between
  A1 and A3 writes, plus other CPU-loop variations).

Pure averaging math (`(A + B) / 2`) does **only the resistor
summing** part, not the smoothing. Period-correct audio wants
the smoothing too. We model it with a one-pole IIR filter, one
multiply-add per sample:

```
out = out * (1 - α) + in * α
```

where α controls the cutoff. α=1.0 = no filtering (raw passthru).
α=0.5 = aggressive smoothing. For a target cutoff `fc` at sample
rate `fs`: α ≈ `fc / (fc + fs/2π)`.

Player config: `audio_lowpass_hz = 4000` (cutoff in Hz) or
`audio_lowpass_hz = off`. **Default off** so the first cut
plays the raw bit-perfect mix and we can hear whether the
result sounds reasonable before guessing at a cap value. Turn
it on if PLAYZ80 sounds too "edgy" or too digital-crackly.

### Sample-rate matching

The program writes samples at *its* loop rate (e.g. 8 kHz). The
player's audio device runs at *its* sample rate (e.g. 8 kHz or
48 kHz). Three scenarios:

1. **Program rate == device rate** (both 8 kHz): one mixed sample
   per ANALOG_OUT message that touches an audio channel. Trivial.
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

| Cmd | Name           | Direction      | Payload                          |
|-----|----------------|----------------|----------------------------------|
| 01  | RESET          | cpmemu → player| (none) — clear all state          |
| 02  | DIGITAL_OUT    | cpmemu → player| u8 byte                          |
| 03  | DIGITAL_IN     | player → cpmemu| u8 byte                          |
| 04  | ANALOG_OUT     | cpmemu → player| u8 channel (1-7), u8 byte (DAC)  |
| 05  | ANALOG_IN      | player → cpmemu| u8 channel (1-7), u8 byte (ADC)  |
| 06  | HELLO          | both           | u16 protocol_version             |

**Note: no PCM_SAMPLE.** The protocol carries **raw 8-bit
per-channel DAC events**. The player owns audio mixing (Section 8)
— it maintains `last_dac[7]` and computes a mixed sample to push
to its audio device whenever an ANALOG_OUT touches a channel
in its configured mix-set. This means:

- The card emulation is dumb — just forwards CPU writes.
- "Sum A1 with A3 to mono", stereo separation, scope-trace
  visualisation, raw WAV capture — all are player-side concerns
  configurable without rebuilding cpmemu.
- HELLO carries protocol version only; no sample rate. cpmemu
  has no audio knowledge to advertise.

Reconnect / drop semantics: identical to `sound-player`. cpmemu
buffers nothing during a disconnect; events emitted while the
player is down are lost. On reconnect, cpmemu re-sends the
current `last_analog_out[]` (7 ANALOG_OUT messages, one per
channel) and `last_digital_out` (one DIGITAL_OUT) so the player
widgets and `last_dac[]` resync.

---

## 12. Configuration

cpmemu-side CNF — bus-level only, no audio knobs:

```
D7A                = on            ; card-level enable (default off)
D7A_PORT_BASE      = 18            ; first port (digital); analog A1..A7 at +1..+7
D7A_HOST           = 127.0.0.1     ; player TCP host
D7A_PORT_TCP       = 13753         ; player TCP port
D7A_DIG_IN_DEFAULT = 00            ; digital-in value when player isn't connected (hex byte)
```

If `D7A = on` but `CPU_SPEED` is unset/unlimited, log the
audio-timing warning from Section 5.

Player-side config (lives next to `d7a-player.exe`, e.g.
`d7a-player.cnf`):

```
# Which DAC channels (1-7) feed each audio output. Comma-separated
# list; channels are averaged (not summed) so the output stays in
# range no matter how many channels are mixed. Empty list = output
# disabled. Defaults match PLAYZ80.COM and SAY.COM: A1 + A3 averaged,
# same content on both ears (mono via stereo).
audio_left  = 1, 3
audio_right = 1, 3

# Source sample rate (Hz). The audio thread reads last_dac[] at
# this rate and emits one mixed L/R frame per tick - matches the
# program's expected loop rate. 8000 is typical for MUSIC.COM-era
# audio. Player will up/down-sample to the system audio device's
# native rate (typically 48000).
sample_rate = 8000

# SDL3 audio output device buffer depth in milliseconds. Smaller
# = lower latency, more vulnerable to underruns. Default 50ms.
audio_buffer_ms = 50

# Optional one-pole IIR low-pass filter on each mixed sample,
# modeling the cap that real D+7A wiring placed at the speaker.
# Smooths DAC quantization steps and any sub-sample-period
# jitter. Cutoff in Hz (typical: 3000-6000 for period audio),
# or "off" to play the raw mix. Default off - turn on if
# PLAYZ80 sounds too edgy.
audio_lowpass_hz = off

# Per-channel voltage mode (bipolar/unipolar) - see Section 3.
# Default bipolar matches the conventional MUSIC/SPEECH setup.
# Override per-channel if your program is using a different jumper.
dac_mode_default = bipolar
# dac_mode_5 = unipolar       ; example: DAC 5 is in unipolar mode
```

For non-audio D+7A workloads (lab data acquisition, control
output) the player can be launched with `audio_left =` (empty)
and `audio_right =` (empty) — events still flow for widget/scope
display but no sound is produced.

---

## 13. Open questions

1. ~~**Which port base does period software actually use?**~~
   **Confirmed by user (2026-05-24):** `PLAYZ80.COM` (music) and
   `SAY.COM` (voice) on the period Cromemco disks both target
   DAC channels **A1 and A3** of the 7-channel set (A1..A7),
   summed to a single mono speaker on the back panel. That
   matches the cromemcosim default port base `0x18` (so A1 sits
   at port 0x19 and A3 at 0x1B) and pins the default player mix
   to `audio_left = 1, 3 / audio_right = 1, 3` (same content
   on both ears = mono via stereo). Port base for non-PLAYZ80
   software still worth verifying if other programs show up.
2. **DAC zero-point per voltage mode.** In bipolar mode `0x80`
   = 0V is unambiguous. In unipolar mode the program-side
   convention (DC-biased AC around `0x80` vs raw `0x00`-based
   unsigned PCM) varies. Verify against an actual MUSIC.COM
   byte trace — if it's centered around `0x80`, our bipolar
   default-center math works for both modes.
3. **Per-channel voltage mode wiring.** Section 3 introduces
   the bipolar/unipolar split; the player config sketch in
   Section 12 has `dac_mode_default` and per-channel overrides.
   For the C7.5 first cut, **bipolar-everything is fine** —
   the SUM-A1-A3 mixing math `(byte - 128)` is the same for
   bipolar and "AC content in unipolar." Revisit if a program
   demands true per-mode handling (e.g. DC voltage measurement).
4. **Audio buffer policy.** What buffer depth in d7a-player?
   Too shallow (e.g. 10ms) means small CPU pauses cause audible
   gaps. Too deep (e.g. 500ms) means perceptible
   user-input-to-sound latency. Start at ~50ms, make it player-
   config.
4a.**LPF cutoff tuning.** If the raw mix sounds too edgy /
   crackly, enable the IIR LPF. The right cutoff depends on
   the original cap value (which we don't know — varies by
   build). Probably between 3000 and 6000 Hz. The ear is the
   judge; experiment with `audio_lowpass_hz = N` until PLAYZ80
   sounds period-correct.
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
   a different rate. The player's `sample_rate` config gives
   the user a knob; if programs vary wildly, the player could
   later auto-detect by timestamping the first N events.

---

## 14. Implementation order

| Phase  | Scope                                                                                          |
|--------|------------------------------------------------------------------------------------------------|
| C7.1   | `cromemco_d7a_card.c` — s100 card claiming 8 ports. Loopback: analog OUT stores byte; analog IN reads back stored byte (echoes). Digital both directions echo via stored bytes. No external process yet. `MON> CARD` lists it. |
| C7.2   | 5µs settling wait state implementation: `g_io_wait_states` in io.c, cpu.c IN/OUT instructions add it, D+7A analog port handlers call `io_add_wait(20)`. Verifiable by tracing a tight `OUT-INC-JNZ` loop and confirming each iteration takes ~62 T-states vs. ~32 without the wait. |
| C7.3   | `d7a-player/` skeleton — native Windows SDL3 binary, sibling layout to `dazzler-display/`. TCP listen, accept connect, log received messages to stdout. No audio device yet. |
| C7.4   | Wire protocol from Section 11 — HELLO/RESET/DIGITAL/ANALOG. cpmemu side sends ANALOG_OUT (and DIGITAL_OUT) on every CPU write; player decodes and logs semantically. No mixing or audio yet. |
| C7.5a  | SDL3 + player config skeleton. Pulls in SDL3 dependency (same shape as dazzler-display), parses `d7a-player.cnf`, opens an SDL3 audio device, plays silence. No mix yet. Validates the build + config plumbing in isolation. |
| C7.5b  | Mix engine and playback. Audio thread ticks at `sample_rate`, reads `last_dac[]`, computes mixed L/R per `audio_left`/`audio_right` config, optional IIR LPF, pushes S16 frames to SDL3. **Milestone: MUSIC.COM with CPU_SPEED=4 sounds right in real time.** |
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
