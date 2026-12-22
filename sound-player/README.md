# sound-player

CPMEMU sound-card audio renderer. Listens on a TCP socket for the
emulator's sound card to connect and decodes the wire protocol from
[SOUND_CARD.md](../SOUND_CARD.md). Loads a *cart* — a directory of
song files indexed `0.<ext>` .. `15.<ext>` — at startup; cpmemu's
`OUT B0h, 0x1n` arrives here as a `PLAY n` frame, and the player
decodes whatever's in slot `n` and pumps audio.

```
   cpmemu                 sound-player                 host audio
                          (this program)
   ┌─────────┐  ──TCP──→  ┌─────────────┐  ─PCM──→  ┌──────────┐
   │ sound   │   sock     │ format      │   stream  │ speaker  │
   │ card    │            │ dispatch    │           │          │
   └─────────┘  ←──ack──  └─────────────┘           └──────────┘
                                ▲
                         cart directory:
                            0.mid
                            1.sid
                            2.sid
                            ...
```

## Status

**MIDI and SID playback live.** A `.mid` slot is **sequenced out to the
host's MIDI synth via winmm** (with a GB-style track-name →
channel/program pre-processor) — no software synthesis, no SoundFont,
nothing to license. A `.sid` slot shells out to `sidplayfp.exe` looping
until STOP. WAV slots are still stub-acked; format swap (MIDI ↔ SID) is
seamless — each renderer quiets the other before the new song starts.

> MIDI used to render through **FluidSynth + a SoundFont**; that was
> retired in favour of the host synth to drop the GPL/LGPL dependencies.
> `.mid` cart playback is unchanged from the user's point of view — the
> rendering just happens on the OS's MIDI device now.

## Prerequisites

- Python 3.10+ (dev/source runs; the standalone `.exe` needs nothing).
- For MIDI: **nothing** — `.mid` slots play on the host's default MIDI
  synth (the built-in **Microsoft GS Wavetable Synth** on Windows) via
  winmm, an OS API. Point at a different device with `--midi-device N`.
- For SID: `sidplayfp.exe` from the libsidplayfp project — see
  [SID setup](#sid-setup). Stand-alone, no extra DLLs needed; ~2.5 MB.
  Optional — without it, `.sid` slots are silent.

## Setup

From this directory:

```
python -m venv .venv
.venv\Scripts\python -m pip install -r requirements.txt
```

This installs `mido` (the MIDI file parser) — the only Python dependency.
Nothing else is needed for MIDI: playback is sequenced to the host synth
via winmm.

### SID setup

SID playback shells out to `sidplayfp.exe` rather than linking
libsidplayfp directly — the upstream Python binding requires a
from-source build via MSYS2 on Windows, while sidplayfp ships
ready-to-use pre-built binaries. Tradeoff: ~50 ms subprocess
spawn per song, no in-process register tweaks (we don't need any).

1. Download the latest sidplayfp Windows zip from the
   [libsidplayfp/sidplayfp releases](https://github.com/libsidplayfp/sidplayfp/releases)
   (`sidplayfp-X.Y.Z-mingw64.zip` is the right one for 64-bit Python).
2. Extract so the layout is:
   ```
   sound-player/.sidplayfp/
       sidplayfp.exe
       sidplayfp.ini.txt
       (other docs / stilview.exe)
   ```

Default `--sidplayer` looks for `.sidplayfp/sidplayfp.exe`; pass
the flag with an explicit path to use a copy elsewhere. If
sidplayfp.exe is missing, `.sid` slots reply NOW_STOPPED instead
of crashing.

`.sidplayfp/` is gitignored.

## Running

```
.venv\Scripts\python sound_player.py --cart carts\tetris
```

Add `-v` for a per-frame trace + the track-name → channel/program
mapping logs.

CLI:

```
--cart DIR        cart directory (required). Scanned for 0.<ext>..15.<ext>.
--midi-device N   host MIDI output device index for .mid slots (default:
                  the Windows default synth / MIDI_MAPPER).
--sidplayer EXE   Path to sidplayfp.exe for SID. Default .sidplayfp/
                  sidplayfp.exe; missing file ⇒ .sid slots reply NOW_STOPPED.
--host HOST       bind host (default: 127.0.0.1)
--port PORT       bind port (default: 13751; one above dazzler-display's 13750)
--exit-on-disconnect
                  exit when cpmemu disconnects, so the player closes with the
                  emulator however it ends (Ctrl-Break, crash, kill). The
                  distribution's GameNight.bat passes it. Without it the
                  player waits for the next connection (handy when you
                  restart cpmemu during development).
--verbose, -v     debug logging
```

## Standalone .exe (no Python needed)

For distribution to end users, the whole player can be frozen into a
single `sound-player.exe` with **no Python and no venv**. MIDI needs
nothing bundled (it plays on the host's winmm synth); only
`sidplayfp.exe` (for SID) is packaged inside.

```
install.bat        (once — creates .venv, installs mido, checks .sidplayfp\)
build-exe.bat      (installs PyInstaller if needed, runs the spec)
```

Output: `dist\sound-player.exe` (onefile). The frozen exe takes the same
CLI flags as the script; `--sidplayer` defaults to the bundled copy, so
`sound-player.exe --cart carts\tetris` just works. The build is driven by
[`sound_player.spec`](sound_player.spec); path resolution for both the
script and the frozen exe goes through [`respath.py`](respath.py)
(`sys._MEIPASS` when frozen).

> Dropping FluidSynth removed the GPL‑2 SoundFont and LGPL‑2.1
> FluidSynth/libsndfile from the bundle. The one remaining third-party
> binary is `sidplayfp.exe` (GPL‑2) for SID — a separate call if you want
> a fully permissive footprint.

## Track-name pre-processor

The Game Boy Korobeiniki MIDI we test against carries six tracks
named `Square 1 (Fade)`, `Square 2 (Fade)`, `Wave`, `Noise`,
`Square 1 (Normal)`, `Square 2 (Normal)`, but every event lives on
MIDI channel 0. Played straight through any GM synth, that comes out as
a single piano voice — wrong.

`audio.py` rewrites each MIDI before sequencing it to the host synth:

| Track name pattern | New channel | GM program |
|---|---|---|
| `Square 1*` / `Square 2*` | next free | 80 (Lead 1, square) |
| `Wave` | next free | 81 (Lead 2, sawtooth) |
| `Noise` | 9 (drum bus) | drums (note pitch picks kit voice) |
| anything else | next free | unchanged |

Only a file whose notes are all on one channel is rewritten. A file
that already uses several channels (an ordinary General MIDI file, like
the songs in `carts/ChristmasMusic`) is played as it is: rewriting it
would squash its parts together and turn its drums into notes.

Each track gets its own MIDI channel; a `program_change` event is
inserted at the start of each non-drum track. The result is six
distinct voices that approximate the GB hardware on the host's stock GM
synth. Point `--midi-device` at a chiptune-flavoured software synth
without touching the player — the channel/program plumbing stays the
same, the synth just changes how each program sounds.

## Carts

A *cart* is a directory of song files. The filename's stem is the
slot number (0..15); the extension picks the decoder when audio is
wired in. Missing slots are simply absent files — playing one of
them logs "empty" and replies `NOW_STOPPED`.

```
sound-player/carts/tetris/
    0.mid     ← korobeiniki-tetris-theme.mid (Game Boy voicing)
    1.sid     ← (future, e.g., Tetris_Korobeiniki.sid)
    ...
```

Cart directories themselves aren't tracked in git — they're per-user
song collections. The `tetris/` cart in this repo is intentionally
not committed; populate it from the song corpus under
[cpmemu/sound/songs/](../cpmemu/sound/songs/).

## Wire protocol

Length-prefixed binary frames, big-endian. See SOUND_CARD.md §5
for authoritative spec.

| Direction | Code | Frame | Payload |
|---|---|---|---|
| → player | 0x01 | `PLAY` | u8 slot (0..15) |
| → player | 0x02 | `STOP` | — |
| → player | 0x03 | `PING` | — |
| → player | 0x04 | `CART_QUERY` | — |
| → cpmemu | 0x80 | `NOW_PLAYING` | u8 slot |
| → cpmemu | 0x81 | `NOW_STOPPED` | — |
| → cpmemu | 0x82 | `PONG` | — |
| → cpmemu | 0x83 | `CART_INFO` | u8 n + n × { u8 slot, u8 fmt, u8 nlen, u8[nlen] name } |

Single-client, localhost-only — same posture as `mcp-bridge` and
`dazzler-display`.
