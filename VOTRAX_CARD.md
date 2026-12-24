# Votrax SC-01 Speech Card - Spec and Design (DRAFT)

Status: **draft for review, spec and design only, no code** (2026-12-24).

Decisions still open are marked **[DECIDE]**, each with a
recommendation. Facts not yet confirmed are marked **[VERIFY]**.
Decisions Neil has already made are marked **(decided)**.

Companion document: [SPEECH_CARD.md](SPEECH_CARD.md) (SP0256-AL2). This
card reuses its companion-process design, and section 9 compares the
two.

Sources are the OCRed documents in `Votrax\`:

| Short name | File | Notes |
|---|---|---|
| DS | `redcedar_sc01.pdf` | SC-01 data sheet, Votrax 1980. The cleanest OCR |
| DS-A | `riana_sc01.pdf` | The same data sheet; its phoneme table keeps code, symbol and duration on one line |
| DS-10 | `redcedar_Poor10PageSc01.pdf` | The same data sheet, plus a 10th page of application circuits |
| (dup) | `redcedar_sc01jpeg.pdf` | The same data sheet again |
| DICT | `riana_sc01-dictionary.pdf` | *Phonetic Speech Dictionary for the SC-01*, Votrax 1981, about 1400 words |
| SURVEY | `nasa_19820011964.pdf` | NASA CR / SRI International, Nov 1981: market survey of speech products, SC-01 included |

No SC-01**A** data sheet was found. Everything below is from the SC-01
sheet. MAME supports both parts (section 5.4).

---

## 1. Goal

An S-100 speech card built around the **Votrax SC-01** phoneme
synthesizer (Votrax, Troy, Michigan, 1980).

- **(decided) Emulator-only.** Neil has no SC-01 chips, so there is no
  board build. The card is still specified as buildable period hardware
  (section 8), so that the emulated card behaves like one that could
  have existed.
- **(decided) A separate card** from the SP0256-AL2 speech card. Both
  can be fitted in the same machine.

---

## 2. The chip: SC-01 facts (DS)

### 2.1 What it is

- A single 22-pin CMOS chip that "phonetically synthesizes continuous
  speech, of unlimited vocabulary, from low data rate inputs".
- **64 phonemes** selected by a 6-bit code. About **70 bits per second**
  of data gives continuous speech.
- **Two inflection pins (I1, I2)**: "Inflection Level Setting ...
  instantaneously sets pitch level of voiced phonemes." This gives four
  pitch levels per phoneme, which the SP0256 does not have.
- The **master clock** comes from an on-chip RC oscillator (720 kHz for
  standard timing), or from an external clock on MCX. "Varying clock
  frequency varies voice and sound effects. As clock frequency
  decreases, audio frequency decreases and phoneme timing lengthens."
- **No input buffer.** The chip holds one phoneme. A/R asks for the next
  one as the current one times out (2.4).
- **No reset pin.** Power-up reset only; when A/R is tied to STB, a
  0.01 uF capacitor on TP3 ensures it.
- Votrax also sold a separate microcomputer system for English text to
  phonemes (DS, "Automatic Operations"). There is no companion chip
  like GI's CTS256A.

### 2.2 Pinout (22-pin DIP, DS Figure 3) [VERIFY numbering]

| Pin | Name | Function |
|---|---|---|
| 1 | Vp | Supply, +7 to +14 V |
| 2 | I2 | Inflection, high bit (CMOS level, see 2.3) |
| 3 | I1 | Inflection, low bit (CMOS level) |
| 4 | NC | No connection |
| 5 | TP3 | Test point; 0.01 uF here gives the power-up reset when A/R is tied to STB |
| 6 | TP2 | Test point: leave open |
| 7 | STB | Strobe: phoneme code latched on the **rising** edge |
| 8 | A/R | Acknowledge/Request output |
| 9-11, 12-14 | P5, P4, P3, P2, P1, P0 | Phoneme code (5 V compatible, latched) |
| 15 | MCX | Master clock external input |
| 16 | MCRC | Master clock RC: tie to MCX for the internal clock; ground it when using an external clock |
| 17 | TP1 | Test point: leave open |
| 18 | Vg | Ground |
| 19 | NC | No connection |
| 20 | CB | Class B amplifier current source |
| 21 | AF | Audio feedback (for a transistor amplifier) |
| 22 | AO | Audio output |

The numbering is read from the footprint drawing: pins 1-11 run down
the left side and 12-22 run up the right. The OCR of that drawing is
rough, so check against MAME's pin notes or a photo.

### 2.3 Electrical (DS, Ta 0-70 C, Vp 7-14 V)

| Item | Value |
|---|---|
| Vp | 7-14 V normal; 20 V absolute maximum |
| Supply current | about 9.1 mA typ at Vp = 9 V (18 mA listed with the Class B amp connected) |
| P0-P5, STB | "5 volt compatible", latched |
| I1, I2 | Logic 0 at 0.2 x Vp or below, logic 1 at **0.8 x Vp** or above: **not TTL compatible** at Vp = 12 V |
| MCX | Logic 1 at 4.6 V or above; 40:60 to 60:40 duty |
| Digital outputs (A/R) | Logic 1 at Vp - 0.5 V: **swings to Vp**, so it needs level shifting to TTL |
| Master clock | 720 kHz typ; f = 1.25 / RC (R 6.5 k minimum, C about 300 pF) [VERIFY the OCR values] |
| AO | 0.18-0.26 x Vp peak-to-peak, DC-biased; 90 ohm internal series limit |
| Class B bias | About 3.5 mA idle at Vp = 12 V, R5 = 40 ohm |

### 2.4 Timing (DS Table 3, at 720 kHz)

| Item | Min | Typ | Max | Unit |
|---|---|---|---|---|
| Input set-up time (P to STB) | 450 | | | ns |
| STB width | 200 | | | ns |
| STB low before its rising edge | 72 master clock periods (**100 us** at 720 kHz) | | | |
| STB to A/R propagation | | | 500 | ns |
| A/R width (A/R tied to STB) | | 1.3 | 2 | us |
| A/R rise and fall time (30 pF) | | | 100 | ns |
| **Time from A/R request to STB service** | **0** | | **500** | **us** |
| Phoneme duration | 47 | 107 | 250 | ms |

The input hold time did not survive the OCR.

**A/R behaviour (DS):** A/R "acknowledges receipt of phoneme data
(signal goes from high to low one master clock cycle following active
edge of STB signal). Also indicates timing out of old phoneme
concurrent with request for new phoneme data (signal goes from low to
high)." So **A/R high = request (ready); low = busy**.

DS: "If external phoneme timing is desired, phoneme requests can be
ignored. However, best speech is realized with internal timing."

The **500 us service window** is the key constraint for this design.
There is no buffer, so the next phoneme must arrive within half a
millisecond of the request (section 5.2).

### 2.5 Phoneme table (DS Table 1; codes in hex)

| Code | Symbol | ms | Example | | Code | Symbol | ms | Example |
|---|---|---|---|---|---|---|---|---|
| 00 | EH3 | 59 | jack**e**t | | 20 | A | 185 | d**ay** |
| 01 | EH2 | 71 | **e**nlist | | 21 | AY | 65 | da**y** |
| 02 | EH1 | 121 | h**ea**vy | | 22 | Y1 | 80 | **y**ard |
| 03 | PA0 | 47 | no sound | | 23 | UH3 | 47 | miss**io**n |
| 04 | DT | 47 | bu**tt**er | | 24 | AH | 250 | m**o**p |
| 05 | A2 | 71 | m**a**de | | 25 | P | 103 | **p**ast |
| 06 | A1 | 103 | m**a**de | | 26 | O | 185 | c**o**ld |
| 07 | ZH | 90 | a**z**ure | | 27 | I | 185 | p**i**n |
| 08 | AH2 | 71 | h**o**nest | | 28 | U | 185 | m**o**ve |
| 09 | I3 | 55 | inh**i**bit | | 29 | Y | 103 | an**y** |
| 0A | I2 | 80 | inh**i**bit | | 2A | T | 71 | **t**ap |
| 0B | I1 | 121 | **i**nhibit | | 2B | R | 90 | **r**ed |
| 0C | M | 103 | **m**at | | 2C | E | 185 | m**ee**t |
| 0D | N | 80 | su**n** | | 2D | W | 80 | **w**in |
| 0E | B | 71 | **b**ag | | 2E | AE | 185 | d**a**d |
| 0F | V | 71 | **v**an | | 2F | AE1 | 103 | **a**fter |
| 10 | CH | 71 | **ch**ip | | 30 | AW2 | 90 | s**a**lty |
| 11 | SH | 121 | **sh**op | | 31 | UH2 | 71 | **a**bout |
| 12 | Z | 71 | **z**oo | | 32 | UH1 | 103 | **u**ncle |
| 13 | AW1 | 146 | l**aw**ful | | 33 | UH | 185 | c**u**p |
| 14 | NG | 121 | thi**ng** | | 34 | O2 | 80 | f**o**r |
| 15 | AH1 | 146 | f**a**ther | | 35 | O1 | 121 | ab**oa**rd |
| 16 | OO1 | 103 | l**oo**king | | 36 | IU | 59 | y**ou** |
| 17 | OO | 185 | b**oo**k | | 37 | U1 | 90 | y**ou** |
| 18 | L | 103 | **l**and | | 38 | THV | 80 | **th**e |
| 19 | K | 80 | tri**ck** | | 39 | TH | 71 | **th**in |
| 1A | J | 47 | **j**udge | | 3A | ER | 146 | b**ir**d |
| 1B | H | 71 | **h**ello | | 3B | EH | 185 | g**e**t |
| 1C | G | 71 | **g**et | | 3C | E1 | 121 | b**e** |
| 1D | F | 103 | **f**ast | | 3D | AW | 250 | c**a**ll |
| 1E | D | 55 | pai**d** | | 3E | PA1 | 185 | no sound |
| 1F | S | 90 | pa**ss** | | 3F | STOP | 47 | no sound |

The durations agree across DS, DS-A and DICT. The bold letters mark
the underlined parts of DS's example words, as far as the OCR shows
them.

DS footnotes: **T must precede CH** to produce the CH sound, and **D
must precede J** to produce the J sound. DS (one copy) prints the two
pairings the other way round, which is an obvious misprint.

Pauses: PA0 (03h, 47 ms), PA1 (3Eh, 185 ms) and STOP (3Fh). MAME notes
that the two pauses are "hard-wired on the die, not an actual part of
the rom". Use STOP or a pause to end an utterance, so the chip stops
cleanly.

---

## 3. Host interface (emulated card)

### 3.1 Ports **[DECIDE]**

Recommended: **one port, `B6h`**, next to the SP0256 card (`B4h`/`B5h`).
Jumper-selectable on a real board.

| Port | Dir | Meaning |
|---|---|---|
| base | OUT | bits 0-5 = phoneme code P0-P5; bits 6-7 = inflection I1 (bit 6), I2 (bit 7) [VERIFY which inflection bit MAME's `inflection_w` treats as I1]; the write latches the byte and then strobes STB |
| base | IN | status, below |

| Status bit | Meaning |
|---|---|
| 0 | A/R: **1 = request (ready for the next phoneme)**; 0 = busy (same sense as the pin) |
| 6 | 1 = card present and companion connected |
| 7 | Reads 0, so a missing card (FFh) can be told apart |

One byte carries both phoneme and pitch. That is how most period
SC-01 boards worked, and it makes the host code very short.

Since the chip has no reset pin, there is no control port. To silence
the card, write STOP (3Fh).

### 3.2 Writing one phoneme (8080)

```
; Speak phoneme A (bits 0-5) at inflection B (0-3). Trashes A, B.
SAYPH:  PUSH PSW
SAYW:   IN   VTX_BASE
        RRC                     ; A/R -> carry
        JNC  SAYW               ; A/R low: still busy
        MOV  A,B
        RRC
        RRC                     ; inflection into bits 6-7
        ANI  0C0H
        MOV  B,A
        POP  PSW
        ANI  3FH
        ORA  B
        OUT  VTX_BASE           ; latch + STB
        RET
```

On real hardware this polling loop has **500 us** to see A/R rise and
write the next phoneme (2.4). On a 2 MHz 8080 that is about 1000
cycles, which is plenty for a tight loop. It is not enough for a
program that only checks between other work, such as a game's main
loop. Such programs used A/R as an interrupt instead (DS Figure 10:
"The A/R signal generates an interrupt request for each new phoneme").
The emulated card should offer that as an option: a jumper to an S-100
VI line [DECIDE 10].

---

## 4. Host-side text-to-speech

The SC-01 has no companion chip, so text-to-speech runs on the host
CPU. The same plan applies as for SPEECH_CARD.md Card A:

- **Phrase tables** written by hand for prompts and games.
- **A letter-to-sound translator** (`SAY.COM`) based on the 1976 NRL
  rules. These are generally treated as public domain, as a US
  Government work. Later implementations and third-party versions are
  not automatically public domain, so we write our own from the
  report. It needs an NRL-to-SC-01 phoneme mapping table, which is our
  own work.
- A single `SAY.COM` could drive either card, with one mapping table
  per chip.

**DICT** (Votrax, 1981) gives the Votrax phoneme spelling of about 1400
words. It is very useful for testing the translator's output and
tuning the mapping. It is Votrax copyright, so use it as a
**reference, not as data shipped in our software**. Shipping its word
list would need a rights check [VERIFY].

The SC-01 has 64 phonemes, but DICT's introduction says Votrax built
them from "the 45 basic speech sounds". The extra codes are length
variants (EH, EH1, EH2, EH3 and so on), as with the SP0256's doubled
allophones.

---

## 5. Emulation design

### 5.1 Process split

The SP0256 pattern, with its own instance:

```
 cpmemu.exe (votrax.c)               speech-player.exe --chip sc01
 ---------------------               -----------------------------
 OUT base  ---- PHONEME frame ----->  MAME votrax core (SC-01 / SC-01A)
 IN  base  <--- cached status         40 kHz samples -> resample
            <--- STATUS frame ------  -> SDL3 audio stream -> speakers
```

- **Companion:** the same `speech-player.exe` as the SP0256 card, run
  as a second instance with `--chip sc01`. There is one program to
  build and package, and each card gets its own process and TCP port
  **[DECIDE]**. Recommended TCP **13755**, which is free in the GUIDE.md
  port map.
- **cpmemu side:** `votrax.c` holds the port, the conservative A/R cache
  and the CNF keys.

### 5.2 The 500 us problem, and the service window

The SP0256 has a one-deep buffer, so a cache that is late by a
fraction of a millisecond costs nothing (SPEECH_CARD.md 7.2). The SC-01
has **no buffer** and a **500 us** service limit. A localhost round trip
on Windows usually fits in that window, but not always (scheduling,
and Nagle's algorithm if it isn't disabled). Late service would make
the emulated chip stretch phonemes at random. That is a bug in the
emulator, not behaviour of the chip.

**Design: the companion renders ahead and holds a service window.**

1. The companion keeps the chip **W ms ahead** of the audio actually
   playing (recommended W = 20 ms, CNF `VOTRAX_WINDOW_MS`). The audio
   device still sets the pace (pull model), so nothing drifts.
2. When A/R rises *in chip time*, the companion **stops advancing the
   chip at that instant** and sends STATUS (A/R = 1) to cpmemu. Audio
   keeps playing from the W ms already rendered.
3. If the next PHONEME frame arrives before the audio catches up to the
   chip, the companion applies it at the instant A/R rose. To the chip,
   that is service at 0 us, so speech is seamless and repeatable.
4. If the audio catches up first (the host was really late, by more
   than W), the chip runs on, exactly as a real chip with an ignored
   request does. The late phoneme is applied when it arrives.

What changes for the host:
- A/R rises up to W ms earlier in wall-clock time than the sound
  implies. Programs that pace on A/R don't notice.
- Audio latency is about W + one audio chunk (about 30 ms).
- A program that services A/R between 0.5 ms and W ms late gets
  perfect speech, where a real chip might have stretched a phoneme.
  This is a deliberate softening for emulator latency. Setting
  `VOTRAX_WINDOW_MS = 0` gives the strict 500 us behaviour [DECIDE 10].

### 5.3 A/R cache in cpmemu

- **On OUT base:** cached A/R = 0 at once (the pin falls one master
  clock after STB), and a PHONEME frame with a sequence number is sent.
- **On STATUS (A/R = 1, seq = n):** clear only if n matches the latest
  write. The cache can only be late to say "ready", never early.
- **Companion absent:** A/R reads 1 and bit 6 reads 0, and writes are
  dropped.
- **Write while A/R = 0** (breaking the data sheet): forwarded anyway.
  The chip core does what the chip does: per MAME, a new write replaces
  the latched phone. That is period-correct: the user is responsible.
- **Writes less than 100 us apart** (the STB-low minimum, 2.4): also
  forwarded as they come. With phonemes 47 ms or longer, only a buggy
  program does this.

### 5.4 Engine: MAME votrax.cpp

| Item | From MAME (`votrax.cpp`, `votrax.h`) |
|---|---|
| Licence | BSD-3-Clause, copyright Olivier Galibert |
| Parts | SC-01 (`votrsc01`) and SC-01A (`votrsc01a`; a subclass) |
| ROM | 512 bytes. SC-01: `sc01.bin`, CRC 528d1c57, SHA1 268b5884dce04e49e2376df3e2dc82e852b708c1. SC-01A: `sc01a.bin`, CRC fc416227, SHA1 1d6da90b1807a01b5e186ef08476119a862b5e6d |
| Clock | From config: stream rate = clock / 18 (40 kHz at 720 kHz); switched-capacitor clock = clock / 36 |
| Model | Switched-capacitor formant filters from the die, through the bilinear transform; noise level "checked against line-in SC-01-A recordings"; output `vn*0.35` |
| Timing | Phone committed 72 master clocks after a write (matches DS's 72-period STB rule); end of phone `16*(dur*4+1)*4*9+2` clocks later |
| API | `write(data & 0x3f)`, `inflection_w(data & 3)`, `request()` returns A/R, plus an A/R callback |

The Echoshard Python port (MIT) is a readable reference, but not an
engine. It commits writes at once, never drives inflection, and only
renders offline (see the 2026-12-24 analysis).

The engine is extracted from MAME's device framework, as with the
SP0256 core. Both cores go into one `speech-player.exe`. Both are BSD,
so the companion stays permissive.

### 5.5 Clock as a voice control

DS shows two period voice tricks: a potentiometer on MCRC (Figure 6),
and DAC current injection into the clock (Figure 7). Both change pitch
and speed together. The emulated card offers:

- `VOTRAX_CLOCK` (default 720000 Hz) in the CNF;
- **[DECIDE]** optional: a second port, base+1, as a "DAC" setting the
  clock live, for robot voices and sound effects as in DS Figure 7.
  Recommended for a later phase only.

### 5.6 ROMs (decided: not to be assumed public domain)

- `sc01.bin` and `sc01a.bin` must not be assumed to be public domain.
  MAME's BSD-3-Clause licence covers its emulator code, not the ROM
  data. Public-domain status needs a clear dedication by the rights
  holder, and copyright rules vary by jurisdiction.
- So the **user supplies them** in `build\rom\`. The companion checks
  the size (512 bytes) and the CRC, names the expected file and CRC if
  it is missing or wrong, and exits, following the existing ROM
  convention. Nothing is shipped.
- DS's own notice, "Rights for the reproduction and distribution of the
  data contained herein are granted except for the manufacture and
  reproduction of the subject equipment", covers the data sheet's
  contents. It does not cover the chip's ROM.

### 5.7 Configuration

| Key | Default | Meaning |
|---|---|---|
| `VOTRAX` | `off` | Install the card |
| `VOTRAX_BASE` | `B6` | The card's port |
| `VOTRAX_MODEL` | `sc01a` | `sc01` or `sc01a` (picks the ROM file) [DECIDE] |
| `VOTRAX_CLOCK` | `720000` | Master clock in Hz (5.5) |
| `VOTRAX_WINDOW_MS` | `20` | Service window (5.2); 0 = strict 500 us |
| `VOTRAX_INT` | `off` | A/R to an S-100 VI line: `off` or `0`-`7` (3.2) |
| `VOTRAX_HOST` / `VOTRAX_PORT_TCP` | `127.0.0.1` / `13755` | Where the companion listens |
| `VOTRAX_AUTOSTART` | `off` | cpmemu starts the companion (COMPANIONS.md pattern) |

`MON> CARDS` shows `Votrax SC-01` with `[player connected]` or
`[no player]`.

### 5.8 Wire protocol (TCP 13755)

Same framing as the sound and speech cards.

| Code | Dir | Name | Payload | Meaning |
|---|---|---|---|---|
| 0x01 | cpmemu -> player | PHONEME | u8 seq, u8 byte | Host wrote `byte` (phoneme + inflection) |
| 0x02 | cpmemu -> player | CLOCK | u32 Hz | Clock change (5.5) |
| 0x03 | cpmemu -> player | PING | none | Connection check |
| 0x80 | player -> cpmemu | STATUS | u8 seq, u8 status | A/R changed |
| 0x82 | player -> cpmemu | PONG | u8 chip | 3 = SC-01, 4 = SC-01A |

---

## 6. Snapshot, pause and reset

- `MON> SAVE`/`RESTORE`: only the cached status byte, as with the other
  sound cards.
- `MON>` pause: the companion finishes the current phoneme and then
  holds at A/R high. There is no buffer, so it stops within one
  phoneme (250 ms at most).
- `MON> RESET`: the real chip has no reset pin, so the card does
  nothing to the chip. cpmemu sends STOP (3Fh) so the speakers go
  quiet. That counts as the card's power-up state [DECIDE].

---

## 7. Period context

- SURVEY (NASA/SRI, November 1981) lists the SC-01 among commercial
  speech products of the time, and describes portable aids built on
  the SC-01, or on its successor the SC-02. That supports a 1980-81
  date.
- DS states it is "program-compatible with existing Votrax phoneme
  synthesizers", the earlier VS-series boxes. So phoneme strings from
  Votrax's 1970s products carry over.
- The SC-01 is a little older than the SP0256-AL2 (about 1981; Radio
  Shack catalogue by 1984), so it suits an S-100 system of 1980 on.

---

## 8. Hardware notes (a plausible period board)

Not to be built (Neil has no chips), but specified so the emulated card
is honest.

- **Supply:** Vp = +12 V from the S-100 +16 V rail through a 78L12
  regulator. Logic at +5 V from +8 V through a 7805.
- **Data path:** a 74LS374 latches the host byte. P0-P5 drive the chip
  directly ("5 volt compatible"). **I1 and I2 need 0.8 x Vp (9.6 V) for
  a 1**, so they go through open-collector buffers with pull-ups to Vp
  (e.g. a 7406 with 10 k pull-ups to +12 V).
- **STB:** the S-100 write strobe latches the byte. A delayed pulse
  (200 ns or more, rising at least 450 ns after the data settles) then
  drives STB. STB idles low, which meets the 100 us low-time rule as
  long as writes come at least 100 us apart.
- **A/R:** swings to Vp, so a divider or transistor shifts it to TTL.
  It goes to the status buffer (74LS244), and through a jumper to an
  S-100 VI line.
- **Reset:** 0.01 uF on TP3 for power-up (DS).
- **Clock:** RC on MCRC/MCX for 720 kHz, with a trimmer as the "voice"
  pot (DS Figure 6).
- **Audio:** AO is 0.18-0.26 x Vp peak-to-peak and DC-biased. A
  coupling capacitor goes to an LM386 and a 3.5 mm jack. Or use the
  chip's own Class B stage on CB/AF (DS Figure 12).

---

## 9. SC-01 compared with the SP0256-AL2

| | SP0256-AL2 (SPEECH_CARD.md) | SC-01 (this doc) |
|---|---|---|
| Year | About 1981 | 1980 |
| Sounds | 59 allophones + 5 pauses | 64 phonemes, including 2 pauses + STOP |
| Pitch control | None | 2-bit inflection per phoneme |
| Voice control | Fixed 3.12 MHz crystal | RC clock: voice and speed adjustable |
| Host writes | 1 byte (6 bits used) | 1 byte (6 phoneme + 2 inflection) |
| Buffer | One-deep (LRQ) | None (A/R, 500 us service) |
| Supply | +5 V | +7 to +14 V, plus level shifting |
| Text-to-speech | Host rules, or the CTS256A | Host rules only |
| Emulator core | MAME sp0256 (BSD-3) | MAME votrax (BSD-3) |
| ROM | Ships, attributed to Microchip | User-supplied (not assumed PD) |
| Real hardware | Neil has chips: board planned | Emulator-only |

---

## 10. Open questions for Neil

1. Port `B6h`, one port, with inflection in bits 6-7 (3.1)?
2. Share `speech-player.exe` (second instance, `--chip sc01`) on TCP
   13755 (5.1)?
3. Service window of 20 ms by default, with 0 as an opt-in for strict
   500 us (5.2)?
4. Default model SC-01A, which is the later and more common part
   [VERIFY], or SC-01 to match the only data sheet we have (5.7)?
5. A/R to an S-100 interrupt line as a CNF option (3.2)?
6. A later "clock DAC" port for voice effects (5.5)?
7. `MON> RESET` sends STOP to silence the card (6)?
8. Use DICT for testing only, and not ship its word list (4)?

---

## 11. Phases (when development is approved)

| # | Phase | Output |
|---|---|---|
| 0 | Spike | Extract MAME votrax from its framework; render DS's example words to WAV with a user-supplied ROM; confirm inflection bit order |
| 1 | Companion | `--chip sc01` in speech-player.exe: render-ahead, service window, TCP 13755 |
| 2 | cpmemu card | votrax.c: port, A/R cache, CNF keys, MON> CARDS, optional interrupt |
| 3 | Host software | SAYPH routine, phrase tables, SC-01 mapping table for SAY.COM |
| 4 | Docs + packaging | Reference doc, GUIDE.md port map, a profile |
