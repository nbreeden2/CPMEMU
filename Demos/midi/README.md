# MIDI demo — hear the emulated machine play a synth

This is the authentic path for MIDI in cpmemu: the emulated 8080/Z80
writes raw MIDI bytes to a serial port, and cpmemu's `midi:` backend
forwards them to a host MIDI synth (the Windows default GM synth, or
real hardware over USB-MIDI). MIDI is just a UART at 31250 baud, so a
plain serial channel *is* a MIDI port — no software synthesis, no
SoundFont, nothing to license.

There are two ways to get a MIDI port on the machine, and a demo for
each:

| Profile | MIDI port | Program |
|---------|-----------|---------|
| `midi`  | an SIO-2 channel wired to `midi:` (data `24h`, status `25h`, 8251) | `MIDIPLAY` |
| `midi2` | the sound card's **on-board 6850 MIDI UART** (`SOUND_MIDI`, B2/B3) | `MIDPLAY2` |

The second is the period-correct "sound card with a built-in MIDI UART"
(like the AdLib/MPU-401 lineage) - optionally "stuffed" via
`SOUND_MIDI = on`.

> The program is `MIDPLAY2` (8 chars), not `MIDIPLAY2` (9): CP/M
> filenames are 8.3, so a 9-char name gets truncated - and here it
> collided with `MIDIPLAY`, silently running the wrong demo.

## Run it

From `cpmemu\` (start.bat launches fdcServer too, so the disk is served):
```
start.bat --profile midi        (SIO-2 channel)    then  A> MIDIPLAY
start.bat --profile midi2       (on-board 6850)    then  A> MIDPLAY2
```
Either plays a C-major scale (C D E F G A B C) in a square-lead voice
through your default MIDI synth.

`MIDIPLAY.COM` ships on the `A:` disk. If `A> DIR MIDIPLAY` doesn't find
it (e.g. fdcServer was already running with the disk cached), copy it
from here into `cpmemu\build\disks\qpm22d01.unpacked\0\` and reload the
drive (fdcServer `POST /reload`, or restart).

The `midi` profile ([cpmemu/profiles/midi.cnf](../../cpmemu/profiles/midi.cnf))
is the normal machine plus one line: `SIO2B_CHB = midi:` — wiring
SIO-2 card 2, channel B (data port `24h`, status `25h`) to the MIDI
backend. To target a specific device instead of the default, use
`SIO2B_CHB = midi:<index>` (cpmemu prints the device list at startup).

## What it does

`MIDIPLAY.COM` polls the 8251 status for TxRDY and OUTs a program-change
plus note-on/note-off pairs for each scale step, with a ~0.3 s delay per
note (at the profile's 4 MHz). That's exactly what a period MIDI
sequencer did: talk to an external sound module over a serial line.

## Rebuild

`MIDIPLAY.COM` is pre-built and dropped on the `A:` disk. To rebuild
from [MIDIPLAY.ASM](MIDIPLAY.ASM) on CP/M:

```
A> ASM MIDIPLAY
A> LOAD MIDIPLAY
```

(or `M80`/`L80` if you prefer). The source is the reference; the shipped
`.COM` was hand-assembled to the same bytes.

## Change the tune

Edit the `KEYS` table in `MIDIPLAY.ASM` — a list of MIDI note numbers
(middle C = 60) terminated by `0FFH` — and rebuild. Change `PROG` for a
different instrument (e.g. `0` = grand piano).
