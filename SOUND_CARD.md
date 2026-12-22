# CPMEMU Sound Card

The sound card is, in essence, a **stripped-down Commodore 64 audio
section on an S-100 card**: a slave processor, a SID chip and a ROM
cartridge holding up to 16 songs. The CP/M program talks to it
through one byte at one port: it starts a song by number or stops it,
and it reads the same port to see what is playing. The card never
reads CP/M memory and needs no driver. To the 8080 it looks like a
printer port that plays music.

(Windows only for now: the Linux package has no `sound-player` yet, so
on Linux the card makes no sound.)

In cpmemu the card is `sound.c`. The music itself is made by a
separate program, `sound-player.exe`, which holds the cartridge and
drives the PC's audio. The two talk over TCP.

New to the card? Start with the [Quick start](#quick-start). The
numbered sections after it are the reference.

---

## Quick start

1. **Turn the card on in a profile.** Like every card, it is off by
   default:

   ```ini
   SOUND           = on               ; card at port B0
   SOUND_CART      = ..\carts\tetris  ; the player's cartridge folder
   SOUND_AUTOSTART = on               ; cpmemu starts sound-player.exe
   ```

   The shipped **GameNight** profile has these lines already:

   ```
   cpmemu --profile GameNight
   ```

2. **The player.** With `SOUND_AUTOSTART = on`, cpmemu starts the
   player itself with this command line:

   ```
   sound-player.exe --cart <SOUND_CART> --port 13751 --exit-on-disconnect
   ```

   If `SOUND_CART` is not set, the player cannot be started (it has no
   cartridge). To run it by hand instead, use the same command line in
   the cpmemu folder before you start cpmemu, for example
   `sound-player.exe --cart carts\tetris`.

3. **Try it from `MON>`.** No CP/M program is needed:

   ```
   MON> CART
   MON> OUTP B0 30
   MON> INP B0
   MON> OUTP B0 00
   ```

   `CART` lists the songs in the cartridge. `OUTP B0 30` plays song 0
   (the Korobeiniki MIDI in the shipped `tetris` cartridge).
   `INP B0` then reads `30` while it plays, and `OUTP B0 00` stops it.
   If the player is not running, `CART` prints
   `SOUND cart: (no response from sound-player)` and `INP B0` reads
   `00`.

No program on the shipped disks uses the sound card yet. The SDI
Tetris source on `SDI-Tetris.unpacked` has music support (`/MU`,
port B0), but it is switched off (`INCMUS EQU 0`) in the shipped
`TETRIS.COM`.

---

## Contents

1. [Configuration](#1-configuration)
2. [Bus interface](#2-bus-interface)
3. [Cartridges](#3-cartridges)
4. [The sound-player program](#4-the-sound-player-program)
5. [Wire protocol](#5-wire-protocol)
6. [Behaviour in edge cases](#6-behaviour-in-edge-cases)

---

## 1. Configuration

| Key | Default | Meaning |
|---|---|---|
| `SOUND` | `off` | Install the card. |
| `SOUND_BASE` | `B0` | The card's I/O port (hex). `SOUND_PORT` is an older name for the same key. |
| `SOUND_HOST` | `127.0.0.1` | Host where sound-player listens. |
| `SOUND_PORT_TCP` | `13751` | TCP port where sound-player listens. |
| `SOUND_CART` | (none) | Cartridge folder given to the player. A relative path is relative to the profile's folder. |
| `SOUND_AUTOSTART` | `off` | `on` = cpmemu starts sound-player.exe for you. |

At startup cpmemu tries to connect once and prints one of:

```
sound @ B0: connected to player (127.0.0.1:13751)
sound @ B0: no player (will retry) (127.0.0.1:13751)
```

If the player is not there, the card tries again on the next write to
the port. `MON> CARDS` shows the card as `cpmemu SOUND` with
`[player connected]` or `[no player]`.

The sound card can also carry an optional MIDI UART at ports B2/B3
(`SOUND_MIDI = on`). That is a separate output to a real MIDI synth;
see the MIDI section of [GUIDE.md](GUIDE.md).

---

## 2. Bus interface

The card uses **one port, `B0h` by default**. It is not
memory-mapped.

### 2.1 Write

One byte. Bit 4 is play/stop, bit 5 asks for looping, and the low
nibble is the song number. Bit 6 on its own plays the whole cartridge
in turn.

```
   bit:  7  6  5  4   3  2  1  0
        +--+--+--+---+-----------+
        | 0|al|lp|cmd|  song #  |
        +--+--+--+---+-----------+
         |  |  |  |     0..15
         |  |  |  command bit (1 = play, 0 = stop)
         |  |  loop bit (only counts when bit 4 = 1)
         |  all: play the cart in turn (bits 5, 4 must be 0)
         must be 0
```

| Byte    | Meaning |
|---------|---------|
| `0000_xxxx` | **STOP**: stop playback. Bit 5 and bits 0-3 are ignored. |
| `0001_nnnn` | **PLAY ONCE**: play song `nnnn` (0..15) once. See the note below. |
| `0011_nnnn` | **PLAY LOOP**: play song `nnnn` (0..15) over and over until STOP. |
| `0100_nnnn` | **PLAY ALL**: play the cartridge's songs in order, starting at song `nnnn`, each once; after the last, start again at the first. Empty slots are skipped. Runs until STOP or another PLAY. `40h` starts at song 0. |
| `0101_xxxx` to `0111_xxxx`, or bit 7 set | Ignored. The write does nothing. |

**The shipped sound-player loops every song.** It acknowledges a
PLAY ONCE as a loop, so after `OUT B0h,1n` the port reads `3n`, and
the song never ends by itself. Send STOP to end it.

Every PLAY starts the song from the beginning. There is no pause or
resume. A PLAY also stops whatever was playing before, even if the
new slot is empty.

### 2.2 Read

The same port. A read returns the state the player last reported:

| Byte    | Meaning |
|---------|---------|
| `00` | Stopped, the slot is empty, or there is no player. |
| `0001_vvvv` | Song `vvvv` is playing once (the card supports this, but the shipped player never reports it). |
| `0011_vvvv` | Song `vvvv` is playing on a loop. |
| `0101_vvvv` | PLAY ALL is on, and song `vvvv` is the one playing now. |

A write does not change the read value by itself. The value changes
when the player answers. That takes a moment, so a read straight
after a write may still show the old state.

### 2.3 CP/M routines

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

        ; Play the whole cart in turn from song A (0..15), round and
        ; round until STOP. Trashes A.
SPLAYA: ANI  0FH               ; clamp to song range
        ORI  40H               ; PLAY ALL
        OUT  SOUND_PORT
        RET

        ; Stop playback. Trashes A.
SSTOP:  XRA  A
        OUT  SOUND_PORT
        RET

        ; Read current state into A. Bit 4 set = playing,
        ; bit 5 set = loop mode, low nibble = song number.
SSTAT:  IN   SOUND_PORT
        RET
```

A "wait for the song to end" loop (poll until bit 4 clears) never
ends with the shipped player, because it loops every song. To follow
PLAY ALL, read the port: the low nibble changes as each song starts.

From `MON>`: `OUTP B0 40` plays the whole cartridge, `OUTP B0 00`
stops it.

---

## 3. Cartridges

A cartridge is a **folder** holding up to 16 song files, each named
after its slot number:

```
carts\tetris\
    0.mid      Korobeiniki (Game Boy arrangement), MIDI
    1.sid      SID tunes
    ...
    6.sid
```

Files are named `<slot>.<ext>`, where `<slot>` is `0` to `15`. The
extension picks the decoder:

| Extension | Played by |
|---|---|
| `.mid` | The PC's MIDI synth (Windows default, or `--midi-device N`). |
| `.sid` | `sidplayfp.exe`, which is bundled inside sound-player.exe. |
| `.wav` | Not decoded yet. The player reports the slot as playing, but makes no sound. |

A missing slot is an empty slot. To use a different cartridge, point
`SOUND_CART` at another folder (or restart the player with a
different `--cart`). cpmemu doesn't need to know. The package ships
two cartridges: `carts\tetris` and `carts\ChristmasMusic` (Christmas
songs, listed in its `README.txt`; the Christmas profile uses it). Any other file in the folder, such as a `README.txt`,
is ignored.

A `.mid` file whose notes are all on one MIDI channel (the Game Boy
Korobeiniki in `tetris`) gets one channel and instrument per track
before it plays. A file that already uses several channels, as an
ordinary General MIDI file does, is played as it is.

---

## 4. The sound-player program

```
sound-player.exe --cart DIR [--port N] [--host H] [--midi-device N]
                 [--sidplayer PATH] [--exit-on-disconnect] [-v]
```

| Option | Meaning |
|---|---|
| `--cart DIR` | Cartridge folder (required). |
| `--port N` | TCP port to listen on (default 13751). |
| `--host H` | Address to listen on (default 127.0.0.1). |
| `--midi-device N` | MIDI output device number for `.mid` slots (default: the Windows default synth). |
| `--sidplayer PATH` | Use another `sidplayfp.exe` for `.sid` slots. |
| `--exit-on-disconnect` | Exit when cpmemu disconnects. cpmemu adds this when it starts the player. |
| `-v`, `--verbose` | Debug logging. |

The player takes one cpmemu connection at a time. If it cannot play a
slot (empty slot, no MIDI output, no sidplayfp), it answers "stopped".

---

## 5. Wire protocol

cpmemu connects to the player (default `127.0.0.1:13751`). Each frame
has a big-endian length, which counts the type byte plus the payload:

```
+----------+----------+-----------------+
| length   | type     | payload         |
| (u16 BE) | (u8)     | (length - 1     |
|          |          |  bytes)         |
+----------+----------+-----------------+
```

cpmemu to player:

| Code | Name | Payload | Meaning |
|---|---|---|---|
| 0x01 | PLAY | u8 song (0..15), u8 flags | Start song N. Flags bit 0 = 1 asks for a loop; bit 1 = 1 is PLAY ALL from song N (the player then plays the songs in turn, sending NOW_PLAYING as each starts). A player that doesn't know bit 1 loops song N. |
| 0x02 | STOP | none | Stop playback. |
| 0x03 | PING | none | Connection check. |
| 0x04 | CART_QUERY | none | Ask what the cartridge holds (used by `MON> CART`). |

Player to cpmemu:

| Code | Name | Payload | Meaning |
|---|---|---|---|
| 0x80 | NOW_PLAYING | u8 song, u8 flags | Song started. Flags bit 0 = loop, bit 1 = PLAY ALL. The card's read value becomes `0x10 + song`, plus `0x20` if looping or `0x40` for PLAY ALL. |
| 0x81 | NOW_STOPPED | none | Playback stopped (STOP, empty slot, decoder error, or song end). The read value becomes `00`. |
| 0x82 | PONG | none | Reply to PING. |
| 0x83 | CART_INFO | see below | Reply to CART_QUERY. |

`CART_INFO` payload:

```
  u8  n_slots                     number of filled slots (0..16)
  for each slot:
      u8  slot_index              0..15
      u8  format_code             0=unknown, 1=MIDI, 2=SID, 3=WAV
      u8  name_len                length of the name that follows
      u8  name[name_len]          file name, no NUL terminator
```

`MON> CART` prints it like this:

```
MON> CART
SOUND cart: 2 slot(s) loaded
  slot  0  WAV   0.wav
  slot  3  MIDI  3.mid
```

---

## 6. Behaviour in edge cases

| Situation | What happens |
|---|---|
| PLAY for an empty slot | The player stops the current song and answers NOW_STOPPED. The port reads `00`. |
| PLAY or STOP while the player is offline | The card tries to connect. If that fails, the write is lost and the port reads `00`. |
| The player goes away mid-song | The card notices the closed connection and the port reads `00`. The next write tries to reconnect. |
| Write with bit 7 set, or `50`-`7F` (e.g. `FF`, `55`) | Ignored. The port keeps its old value. |
| PLAY ALL on a cartridge with nothing playable | The player answers NOW_STOPPED. The port reads `00`. |
| PLAY ALL reaches a `.wav` slot | WAV is not decoded yet and never ends, so PLAY ALL stays on that slot. |
| PLAY ALL reaches a `.sid` slot | sidplayfp plays it for its default length (3:30), then the next song starts. |
| STOP with other bits set (e.g. `05`) | Treated as STOP. |
| `MON>` pause, or a breakpoint | The music keeps playing. It runs in the player, not on the emulated CPU. |
| `MON> RESET`, or a reset over the control port | The card sends STOP and the port reads `00`. |
| cpmemu exits | The card sends STOP. A player started with `--exit-on-disconnect` exits too. |
| `MON> SAVE` / `RESTORE` | The snapshot holds the card's one-byte read value, which RESTORE puts back. The player is not told, so whatever it is playing keeps playing. |
