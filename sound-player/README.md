# sound-player

CPMEMU sound-card audio renderer. Listens on a TCP socket for the
emulator's sound card to connect and decodes the wire protocol from
[SOUND_CARD.md](../SOUND_CARD.md). Loads a *cart* — a directory of
song files indexed `0.<ext>` .. `15.<ext>` — at startup; cpmemu's
`OUT 80h, 0x1n` arrives here as a `PLAY n` frame, and the player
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

**Step 2a — skeleton, no audio yet.** The TCP server, the wire
protocol, and the cart loader all work end-to-end. Every `PLAY`
just *logs* "would play `0.mid`" and acknowledges. Audio decoders
are wired in later steps:

| Step | Adds |
|---|---|
| 2a (this) | TCP server, cart loader, frame protocol, dispatch stub |
| 2b | MIDI playback via FluidSynth + a chiptune SoundFont |
| 4  | SID playback via libsidplayfp |

## Prerequisites

- Python 3.10+
- No third-party packages for Step 2a (stdlib only).

## Setup

From this directory:

```
python -m venv .venv
.venv\Scripts\python -m pip install -r requirements.txt
```

`requirements.txt` is empty for Step 2a. The venv is created so
later steps can drop pyfluidsynth / sounddevice in without polluting
the system Python.

## Running

```
.venv\Scripts\python sound_player.py --cart carts\tetris
```

With `-v` for PING/PONG and per-frame trace logging:

```
.venv\Scripts\python sound_player.py --cart carts\tetris -v
```

CLI:

```
--cart DIR     cart directory (required) — scanned for 0.<ext>..15.<ext>
--host HOST    bind host (default: 127.0.0.1)
--port PORT    bind port (default: 13750)
--verbose, -v  debug logging
```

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
| → cpmemu | 0x80 | `NOW_PLAYING` | u8 slot |
| → cpmemu | 0x81 | `NOW_STOPPED` | — |
| → cpmemu | 0x82 | `PONG` | — |

Single-client, localhost-only — same posture as `mcp-bridge` and
`dazzler-display`.
