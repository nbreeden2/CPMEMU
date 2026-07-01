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

**Step 4 — both MIDI and SID playback live.** PLAY a `.mid` slot
renders through FluidSynth + a SoundFont (with a GB-style
track-name → channel/program pre-processor); PLAY a `.sid` slot
shells out to `sidplayfp.exe` looping until STOP. WAV slots are
still stub-acked; format-format swap (MIDI ↔ SID) is seamless —
each renderer quiets the other before the new song starts.

| Step | Adds | Done |
|---|---|---|
| 2a | TCP server, cart loader, frame protocol, dispatch stub | ✅ |
| 2b | MIDI playback via FluidSynth + track-name pre-processor | ✅ |
| 4  | SID playback via libsidplayfp / sidplayfp.exe | ✅ |

## Prerequisites

- Python 3.10+
- For MIDI: the native FluidSynth 3.x library (Windows: a copy of
  `libfluidsynth-3.dll` and friends — see [FluidSynth setup](#fluidsynth-setup)).
- For MIDI: a General-MIDI SoundFont (`.sf2`). Recommended:
  - **GeneralUser GS** — high-quality, MIT-style license, ~30 MB:
    <https://schristiancollins.com/generaluser.php>
  - **TimGM6mb** — 5.7 MB, GPL2, used in the original MuseScore.
  - Any GM SoundFont with at least programs 80 (Square Lead), 81
    (Saw Lead), and a populated drum kit on bank 128 will work.
- For SID: `sidplayfp.exe` from the libsidplayfp project — see
  [SID setup](#sid-setup). Stand-alone, no extra DLLs needed; ~2.5 MB.

## Setup

From this directory:

```
python -m venv .venv
.venv\Scripts\python -m pip install -r requirements.txt
```

This installs `pyfluidsynth` (ctypes binding) and `mido` (SMF
parser, used to rewrite tracks before playback).

### FluidSynth setup

`pyfluidsynth` is a thin ctypes wrapper that loads `libfluidsynth-3.dll`
at import time. We don't install FluidSynth system-wide — instead,
drop it into a project-local folder:

1. Download the latest Windows release zip from the
   [FluidSynth GitHub releases](https://github.com/FluidSynth/fluidsynth/releases)
   (e.g., `fluidsynth-vX.Y.Z-win10-x64-cpp11.zip`).
2. Extract so the layout is:
   ```
   sound-player/.fluidsynth/
       bin/
           libfluidsynth-3.dll
           SDL3.dll
           sndfile.dll
           fluidsynth.exe
       include/
       lib/
   ```
3. Drop your `.sf2` SoundFont anywhere convenient (e.g.
   `sound-player/.fluidsynth/yourfont.sf2`); it's referenced via
   `--soundfont` at runtime.

`audio.py` adds `.fluidsynth/bin/` to the DLL search path before
`import fluidsynth` so the library loads without any system install.

`pyfluidsynth` 1.3.4 has a hardcoded `os.add_dll_directory(
'C:\\tools\\fluidsynth\\bin')` that explodes on import if the
folder doesn't exist; `audio.py` monkey-patches that call to swallow
the FileNotFoundError so the project-local layout works regardless.

The whole `.fluidsynth/` folder and `*.sf2` files are gitignored —
they're per-developer setup.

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
of crashing — same posture as the SoundFont-missing case.

`.sidplayfp/` is gitignored.

## Running

```
.venv\Scripts\python sound_player.py ^
    --cart carts\tetris ^
    --soundfont .fluidsynth\yourfont.sf2
```

With `-v` for per-frame trace + track-name → channel/program
mapping logs:

```
.venv\Scripts\python sound_player.py ^
    --cart carts\tetris ^
    --soundfont .fluidsynth\yourfont.sf2 ^
    -v
```

CLI:

```
--cart DIR        cart directory (required, unless --list-drivers).
                  Scanned for slot files 0.<ext>..15.<ext>.
--soundfont SF2   SoundFont path for MIDI. Without this, .mid slots
                  reply NOW_STOPPED.
--audio-driver D  FluidSynth audio driver (default: dsound on Windows;
                  see --list-drivers for alternatives compiled in).
--gain G          FluidSynth master gain (0.0..10.0; default 2.0).
                  Lower if it clips, higher if too quiet.
--sidplayer EXE   Path to sidplayfp.exe for SID playback. Default
                  looks in .sidplayfp/sidplayfp.exe. Missing file ⇒
                  .sid slots reply NOW_STOPPED.
--list-drivers    Probe FluidSynth audio drivers, print which are
                  compiled into this libfluidsynth-3.dll, and exit.
--host HOST       bind host (default: 127.0.0.1)
--port PORT       bind port (default: 13751; one above
                  dazzler-display's 13750 to avoid collision)
--verbose, -v     debug logging
```

## Standalone .exe (no Python needed)

For distribution to end users, the whole player can be frozen into a
single `sound-player.exe` with **no Python, no venv, and no per-user
native setup** — FluidSynth, a default SoundFont, and `sidplayfp.exe`
are all bundled inside.

```
install.bat        (once — creates .venv, and reminds you to drop in
                    .fluidsynth\ + .sidplayfp\ + a .sf2 per the setup above)
build-exe.bat      (installs PyInstaller if needed, runs the spec)
```

Output: `dist\sound-player.exe` (~32 MB, onefile). Smoke-test it with
`dist\sound-player.exe --list-drivers`. The frozen exe takes the same CLI
flags as the script; `--soundfont` and `--sidplayer` default to the
bundled copies, so `sound-player.exe --cart carts\tetris` just works.

The build is driven by [`sound_player.spec`](sound_player.spec), which
bundles the FluidSynth DLLs under `.fluidsynth/bin/`, the first `.sf2`
found in `.fluidsynth/` as the default SoundFont, and `.sidplayfp/
sidplayfp.exe`. Path resolution for both the script and the frozen exe
goes through [`respath.py`](respath.py) (`sys._MEIPASS` when frozen).

> **License note for redistribution:** whatever SoundFont you bundle
> carries its own license — e.g. `TimGM6mb.sf2` is GPL-2. Ship the
> matching license text in the distribution's `LICENSES/` folder.

## Track-name pre-processor

The Game Boy Korobeiniki MIDI we test against carries six tracks
named `Square 1 (Fade)`, `Square 2 (Fade)`, `Wave`, `Noise`,
`Square 1 (Normal)`, `Square 2 (Normal)`, but every event lives on
MIDI channel 0. Rendered straight through any GM SoundFont, that
plays back as a single piano voice — wrong.

`audio.py` rewrites each MIDI before handing it to FluidSynth:

| Track name pattern | New channel | GM program |
|---|---|---|
| `Square 1*` / `Square 2*` | next free | 80 (Lead 1, square) |
| `Wave` | next free | 81 (Lead 2, sawtooth) |
| `Noise` | 9 (drum bus) | drums (note pitch picks kit voice) |
| anything else | next free | unchanged |

Each track gets its own MIDI channel; a `program_change` event is
inserted at the start of each non-drum track. The result is six
distinct voices that approximate the GB hardware on stock GM. You
can swap in a chiptune-flavoured SoundFont (Furnace, Famicom, etc.)
without touching the player — the channel/program plumbing stays
the same, the SoundFont just changes how each program sounds.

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

Length-prefixed binary frames, big-endian. See SOUND_CARD.md §6.1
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
