# SID Sound Card - Design (DRAFT)

Status: **draft for review, no code yet** (2026-12-23).

Decisions waiting for Neil are marked **[DECIDE]**, each with a
recommendation. Facts not yet checked are marked **[VERIFY]**.

---

## 1. Goal

[SOUND_CARD.md](SOUND_CARD.md) already calls the sound card "a
stripped-down Commodore 64 audio section on an S-100 card: a slave
processor, a SID chip and a ROM cartridge". Today that is only a
picture. The emulated card is really `sound-player.exe` playing files
on the PC: `.sid` through sidplayfp, `.mid` through the Windows synth.

This design makes the picture literal:

- The card has **its own CPU, its own RAM, a real (emulated) SID chip,
  a timer, firmware ROM and a cartridge ROM** of songs.
- The S-100 host talks to it **only through port B0**, using the
  **same command byte as today**. The host CPU never touches the SID.
- **The emulator models the card, not a C64.** Firmware and cartridge
  images that run in cpmemu are meant to run unchanged on a future
  physical S-100 board.

Out of scope for this document: the KiCAD board itself, and sound
other than the SID (the WAV and D+7A paths stay as they are).

---

## 2. What stays the same

| Item | Today | SID card |
|---|---|---|
| Host port | `B0h` (`SOUND_BASE`) | Same |
| Write byte | STOP / PLAY ONCE / PLAY LOOP / PLAY ALL (SOUND_CARD.md 2.1) | Same encoding |
| Read byte | `00` / `1n` / `3n` / `5n` | Same encoding |
| Host software | `OUT B0h` / `IN B0h` | No change: existing programs work |
| Separate process | sound-player.exe on TCP 13751 | A companion process, same port |
| MIDI UART B2/B3 | Planned option | Unchanged; see section 9 |

What changes: the meaning of the byte is decided by **card firmware**
running on the card CPU, not by the PC-side Python code. The host-side
encoding is a contract the firmware follows.

---

## 3. Card block diagram

```
 S-100 bus                          card-local bus (6502)
 ---------                          ---------------------
                +-------------+
 OUT B0h ------>| CMD latch   |---> CMD register   ($DE00 read)
                | + CMD flag  |---> IRQ to card CPU (or polled)
                +-------------+
                +-------------+
 IN  B0h <------| STATUS latch|<--- STATUS register ($DE01 write)
                +-------------+
 RESET  ------> card CPU /RES (power-on, and S-100 reset)  [DECIDE 5.4]

                    +--------+   +-------+   +------+   +-----------+
                    | 6502   |---| RAM   |   | SID  |   | CIA 6526  |
                    | ~1 MHz |   | 64 KB |   | $D400|   | $DC00     |
                    +--------+   +-------+   +------+   +-----------+
                        |                       |
                    +--------+   +-----------+  +--> audio out
                    | FW ROM |   | CART ROM  |       (3.5 mm on bracket)
                    | 8 KB   |   | banked    |
                    +--------+   +-----------+
```

The two latches form a **mailbox**. It works like a parallel printer
port: the host writes a byte, the card sees a "new command" flag,
reads the byte, and the flag clears. The card writes its status byte
whenever it changes, and the host reads that byte at any time. There
is no shared memory, and the card never reads S-100 memory.

---

## 4. Card memory map (6502)

The map copies the C64 wherever SID tunes care about it, so that
standard PSID files play without being relocated:

| Address | Contents | Notes |
|---|---|---|
| `$0000-$CFFF` | RAM | Zero page, stack, tune load area |
| `$D000-$D3FF` | (open) | VIC-II area on a C64; nothing fitted. Reads `$D012` return a stub value [DECIDE 5.3] |
| `$D400-$D41F` | SID | Mirrored through `$D7FF`, as on the C64 |
| `$D800-$DBFF` | RAM | (Colour RAM on a C64; plain RAM here) |
| `$DC00-$DC0F` | CIA 6526 | Timer A = play-routine tick, as on the C64 |
| `$DD00-$DDFF` | (open) | CIA 2 on a C64; not fitted |
| `$DE00` | CMD latch (read) | Reading clears the CMD flag |
| `$DE01` | STATUS latch (write) | Seen by the host at `IN B0h` |
| `$DE02` | Mailbox status (read) | bit 7 = CMD flag pending |
| `$DF00` | Cart bank register (write) | Picks which 8 KB cart bank appears at `$8000` |
| `$8000-$9FFF` | Cart ROM window | Overlays RAM only while the bank is enabled; firmware copies the tune out, then disables it [DECIDE 5.5] |
| `$E000-$FFFF` | Firmware ROM | Can be switched out to RAM after boot [DECIDE 5.5] |
| `$D000-$DFFF` | RAM under I/O | Reachable when I/O is switched out, as with the C64's `$01` |

`$DE00`/`$DF00` are the C64's I/O1/I/O2 expansion areas, which C64
cartridges use for the same kind of job.

**64 KB of RAM** is fitted because PSID load addresses fall anywhere
from `$0400` to `$FFFF`. A fixed ROM at `$E000` would block the few
tunes that load there, which is why the firmware ROM can be switched
out.

### 4.1 Firmware's minimal "KERNAL"

Many PSID tunes, especially those with play address 0, install their
own interrupt handler through the KERNAL vector at `$0314` or the
hardware vector at `$FFFE`. sidplayfp handles this with a small
built-in driver. Our firmware must do the same:
- an IRQ entry that jumps through `$0314`, with a stub that returns
  like the KERNAL's `$EA31`;
- RAM vectors at `$FFFA-$FFFF` once the ROM is switched out.

---

## 5. Decisions

### 5.1 Card CPU **[DECIDE]**

| Option | For | Against |
|---|---|---|
| **NMOS 6502** (recommended) | Runs SID tunes as written, including the undocumented ("illegal") opcodes some of them use. Simple bus. | Out of production: new-old-stock parts only |
| 6510 | Exact C64 CPU; its on-chip port at `$00/$01` gives C64 banking for free | Out of production and scarcer; banking can be done with a register instead |
| WDC W65C02S | In current production | No illegal opcodes; some cycle counts and read-modify-write behaviour differ, so some tunes break |
| Z80 | Matches the host; Neil's toolchain | Every SID tune is 6502 code. A Z80 card can only play music written for it, so the PSID library is lost |

**Recommendation:** an NMOS 6502 in both the emulator and the board,
with banking done by a register (`$DF00` plus an I/O-enable bit)
rather than a 6510's `$01` port. Tunes that write to `$01` to bank
memory then have no effect; such tunes are rare [VERIFY].

### 5.2 Card clock **[DECIDE]**

SID pitch is set by the chip clock, and most tunes are tuned for PAL
or NTSC.

- **Recommended: PAL, 985,248 Hz** (17.734475 MHz crystal / 18, the
  C64's own figure). Most of the HVSC collection is PAL [VERIFY].
- NTSC-flagged tunes then play about 4% flat. Firmware could
  correct this by changing the CIA tick, but not the pitch. A
  jumper-selectable NTSC crystal (14.31818 MHz / 14) is a hardware
  option.

### 5.3 How much of a C64 to copy **[DECIDE]**

| Level | Fitted | Plays |
|---|---|---|
| A | 6502 + SID + RAM + timer | PSID tunes with VBI (50 Hz) speed |
| **B (recommended)** | A + a real CIA 6526 at `$DC00` | Also PSID tunes with CIA speed, and tunes that set or read the CIA timers themselves |
| C | B + a VIC-II raster stub at `$D011/$D012/$D019/$D01A` | Many RSID tunes, which need raster interrupts |

Level C needs no video chip, only a raster-line counter and its
interrupt. In the emulator that is cheap. On a board it would be a
CPLD or a small counter circuit. **Recommendation:** build B first and
keep C for later.

CIA parts are new-old-stock too. A W65C22 VIA is in current
production, but it is not register-compatible, so CIA-speed tunes
would need patching. Hardware choice: [DECIDE] when the board is
designed. The emulator follows whatever the board fits.

### 5.4 Host reset **[DECIDE]**

Should S-100 RESET (and `MON> RESET`) reset the card CPU, or only send
a STOP?
- **Recommended:** power-on resets the card. S-100 RESET reaches the
  card CPU only through a jumper, on by default. The emulator's
  `MON> RESET` follows the jumper setting (CNF `SOUND_RESET = on|off`).

### 5.5 Cartridge and firmware ROM **[DECIDE]**

- **Cart ROM:** one flash/EPROM image of up to 512 KB in 8 KB banks.
  It holds a 16-slot directory (bank 0) and the song data. The
  firmware copies a tune into RAM at its load address, then calls its
  init routine.
- **Firmware ROM:** 8 KB at `$E000`, switched out once a tune needs
  that RAM.
- **Recommended for the emulator:** the cartridge stays a **folder**
  (`carts\tetris\0.mid ...`) for authors. A build tool packs it into
  the ROM image, `cart.rom`, which is what the emulated card actually
  reads. Same image, same firmware, same result as the board.

### 5.6 Which SID emulation **[DECIDE]**

| Engine | Accuracy | Licence |
|---|---|---|
| **reSIDfp** (from libsidplayfp; recommended) | Best available; 6581 and 8580, measured filter models, combined waveforms | GPL-2+ |
| reSID (Dag Lem; SimCoupe's) | Very good; older 6581 filter model | GPL-2+ |
| `m6581.h` (floooh/chips) | Simpler; weaker on the 6581 filter [VERIFY] | zlib [VERIFY per file] |

The GPL is acceptable because the engine runs in the **companion
process**, never in `cpmemu.exe` (see section 8). Recommendation:
reSIDfp, with the 6581/8580 choice set by the cart or a CNF key.

### 5.7 CPU and CIA emulation

Recommended: `m6502.h` and `m6526.h` from floooh/chips. They are
cycle-stepped, `m6502.h` emulates the NMOS illegal opcodes, and the
project is zlib-licensed [VERIFY per file]. Gate the 6502 core with
Klaus Dormann's 6502 functional test, the way ZEXALL gates the Z80
core.

---

## 6. Firmware (card ROM, v1)

Written in 6502 assembly. Assembler: ca65 (from cc65) or 64tass.
These are build tools only, so their licences do not reach the ROM
[DECIDE which].

Main loop:
1. On power-on: clear the SID, write `00` to STATUS, wait.
2. A new CMD byte arrives (IRQ or poll), decoded exactly as in
   SOUND_CARD.md 2.1:
   - **STOP:** silence the SID (volume 0, gates off), STATUS = `00`.
   - **PLAY n / LOOP n:** look up slot n in the cart directory. If it
     is empty: STOP. Otherwise copy the tune into RAM, call init with
     the PSID start-song number, start the CIA tick, and set STATUS =
     `1n` / `3n`.
   - **PLAY ALL n:** as PLAY, and on song end move on to the next
     filled slot. STATUS = `5n`.
3. Song length: PSID has no length field. Use a per-slot length in
   the cart directory (filled in by the build tool, e.g. from the HVSC
   Songlengths database [VERIFY licence]). Default 3:30, the same as
   today's sidplayfp. On timeout: LOOP restarts the song, ONCE stops,
   ALL moves on.

That makes the shipped behaviour honest: PLAY ONCE really plays once,
which today's player cannot do (SOUND_CARD.md 2.1 note).

---

## 7. Emulator wire protocol

Today cpmemu decodes the B0 byte itself and sends PLAY/STOP frames.
In the SID card model, cpmemu sends the **raw byte** and the card
firmware decodes it. Two new frame types are added to the protocol in
SOUND_CARD.md section 5:

| Code | Dir | Name | Payload | Meaning |
|---|---|---|---|---|
| 0x05 | cpmemu -> card | CMD_LATCH | u8 byte | Host wrote `byte` to B0 |
| 0x06 | cpmemu -> card | CARD_RESET | none | Host reset (if jumpered, 5.4) |
| 0x84 | card -> cpmemu | STATUS | u8 byte | Firmware wrote STATUS; becomes the `IN B0h` value |

On connect the player says which protocol it speaks. The existing
PING/PONG is extended with a u8 capability byte in PONG, where bit 0
= "card model". cpmemu then sends CMD_LATCH to a card-model player and
the old PLAY/STOP to an old one. Old players keep working.

The **read value** of B0 stays cached in cpmemu and is updated by
STATUS frames. That is what happens today, so a read straight after a
write may still show the old status, as on real hardware while the
firmware catches up.

---

## 8. Process and timing

```
 cpmemu.exe  --TCP 13751-->  sound-card companion (native C/C++)
 (sound.c,                    +-- 6502 (m6502)  --+
  no GPL code)                +-- CIA  (m6526)    | stepped together
                              +-- SID  (reSIDfp) -+ on the card clock
                              +-- SDL3 audio stream --> PC speakers
```

- **Native companion, not Python.** A cycle-stepped 6502 and reSIDfp
  together need native speed. SDL3 is already used by every other
  companion, and the Linux port's phase 5 needs a native sound-player
  anyway. **[DECIDE]**: a new `sid-card.exe` next to `sound-player.exe`,
  or a native rewrite of sound-player covering both modes.
  Recommendation: a new exe first, and fold the two together later.
- **Licence boundary.** The companion links reSIDfp, so the companion
  is GPL-2+ and ships with its source. Neil's own code in it is public
  domain, which the GPL allows. `cpmemu.exe` stays free of GPL code,
  and `packaging\licenses\` gets a reSIDfp entry.
- **Timing: pull model.** The audio device asks for N samples. The
  companion runs the card for N x clock / rate cycles, and the SID
  renders those samples. **Card time is defined by the audio clock**,
  so nothing drifts (the D+7A timer-thread lesson). CMD_LATCH bytes are
  applied at the start of the next chunk. The latency is one chunk:
  about 10 ms at 512 samples, 48 kHz.
- **Host CPU speed does not matter.** The card runs on its own clock,
  as the real board would. `MON>` pause and breakpoints do not stop the
  music, the same as today.
- **Snapshots:** `MON> SAVE` keeps only the cached B0 read value, as
  today. The card's own state is not saved. That could be added later
  as a companion-side snapshot.

### 8.1 Configuration

| Key | Default | Meaning |
|---|---|---|
| `SOUND_MODEL` | `player` | `player` = today's sound-player; `sidcard` = start the SID card companion |
| `SOUND_SID` | `6581` | `6581` or `8580` (a cart directory flag can override it) |
| `SOUND_RESET` | `on` | S-100 reset also resets the card CPU (5.4) |

`SOUND_CART` names the cart folder as today. The companion packs it,
or loads `cart.rom` if one is there.

---

## 9. MIDI and the `.mid` slots

The physical card cannot play a `.mid` file through a PC synth. The
options, for later:

1. **MIDI OUT from the card:** the firmware sequences MIDI data from
   the cart through a 6850 UART on the card bus to a DIN socket, to an
   external synth. The emulator sends it to the host MIDI device. This
   overlaps the planned host-side B2/B3 6850 (MIDI serial-port plan);
   both could exist.
2. **MIDI to SID voices:** the firmware plays the MIDI notes on the
   three SID voices. Authentic, but only 3-voice arrangements.
3. **Keep the host shortcut:** in `SOUND_MODEL = player`, `.mid` slots
   keep playing as today.

Recommendation: v1 of the SID card plays **SID tunes only**, `.mid`
stays in `player` mode, and MIDI is decided with the board design.

---

## 10. Physical board notes (for the KiCAD stage)

- **SID supply:** a 6581 needs +12 V and an 8580 +9 V on VDD, both +5 V
  on VCC. These come from the S-100 +16 V rail through a regulator
  jumpered for the chip type. The filter capacitors also differ
  (6581 470 pF, 8580 22 nF) [VERIFY], so jumper or socket them.
- **SID supply chain:** original chips are new-old-stock or pulls.
  Pin-compatible modern replacements: ARMSID, FPGASID, SIDKick-pico,
  SwinSID. The board should not need changes for these [VERIFY each].
- **Audio out:** buffer the SID's AUDIO OUT, AC-couple it to a 3.5 mm
  jack on the bracket. An optional EXT IN for mixing.
- **Mailbox:** two 74LS374 latches, a flip-flop for the CMD flag, and
  decoding for B0 (jumper-selectable base, as with other cards).
- **Clock:** 17.734475 MHz crystal / 18 for PAL (5.2); a socket for the
  NTSC crystal option.
- **Programming the cart:** a flash part (e.g. 39SF040, 512 KB)
  [VERIFY part]. It is programmed off-board at first; in-system
  programming from the host through the mailbox could come later.

---

## 11. Phases

| # | Phase | Output | Proves |
|---|---|---|---|
| 0 | Spikes | reSIDfp builds standalone with MSVC; chips headers build; licences checked file by file | The parts fit our toolchain and licence plan |
| 1 | Card engine | C/C++ library: 6502 + CIA + SID + memory map + mailbox; headless test runner rendering WAV | Klaus Dormann test passes; a hand-written test tune renders correctly |
| 2 | Firmware v1 | 6502 ROM: mailbox, command decode, PSID player, KERNAL stub | PSID tunes from the shipped carts play in the headless runner |
| 3 | Cart builder | Tool: cart folder -> `cart.rom` with directory + song lengths | Shipped `tetris`/`ChristmasMusic` SID slots pack and play |
| 4 | Companion | `sid-card.exe`: SDL3 audio, TCP, pull timing; cpmemu `SOUND_MODEL = sidcard`, CMD_LATCH/STATUS frames | `OUTP B0 31` from MON> plays through speakers; `INP B0` reads `31` |
| 5 | Polish | MON> CART via firmware directory, 6581/8580 switch, docs (this file -> SID_CARD.md reference), packaging + licences | Ships in a release |
| 6 | Later | RSID raster stub (5.3 C), MIDI OUT (9), Linux build | - |
| 7 | Board | KiCAD (Neil) | Same firmware + cart ROM on real hardware |

Each phase is committed and reviewed before the next starts.

---

## 12. Open questions for Neil

1. CPU: NMOS 6502 with register banking (5.1)?
2. Clock: PAL 985,248 Hz, with NTSC as an option (5.2)?
3. C64 level: B (CIA fitted) first, the raster stub later (5.3)?
4. Should S-100 reset reach the card CPU through a jumper (5.4)?
5. reSIDfp in a GPL companion, with cpmemu kept GPL-free (5.6, 8)?
6. A new `sid-card.exe`, or rewrite sound-player natively (8)?
7. Firmware assembler: ca65 or 64tass (6)?
8. v1 plays SID only, with MIDI decided at board time (9)?
