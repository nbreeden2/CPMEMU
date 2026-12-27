# Digitalker Speech Card - Spec and Design (DRAFT)

Status: **draft for review, spec and design only, no code** (2026-12-27).

Decisions still open are marked **[DECIDE]**, each with a
recommendation. Facts not yet confirmed are marked **[VERIFY]**.
Nothing has been decided yet, so there are no **(decided)** marks.

Companion documents: [SPEECH_CARD.md](SPEECH_CARD.md) (SP0256-AL2),
[VOTRAX_CARD.md](VOTRAX_CARD.md) (SC-01) and
[TMS5220_CARD.md](TMS5220_CARD.md) (TMS5220). This card reuses their
companion-process design. Section 10 compares all four.

Sources, kept in `Digitalker\` (untracked, like `TMS5220\`):

| Short name | File or place | Notes |
|---|---|---|
| DS | `DT1050_Dec80.pdf`, text in `OCR\DT1050_Dec80.txt` | *DT1050 DIGITALKER Standard Vocabulary Kit*, National Semiconductor, December 1980. Pinout, timing, commands and the master word list. The main source |
| MAME | `MAME\digitalk.cpp`, `.h` | MAME's Digitalker device (Olivier Galibert, BSD-3). The codec and ROM format |
| SKTF | quoted in MAME's header | *Smith-Kettlewell Technical File*, Vol 6 No 1, Winter 1985: a pin-by-pin description |
| ARC | archive.org/details/digitalker | ROM images: SSR1/2/5/6, DT1052, Jameco JE520 and others. No licence stated |
| DAA | github.com/frindaddy/digitalker-audio-archive | Every word of most ROMs, recorded through a real MM54104 (Digichiver hardware) |
| DVSS | `CPM\` (from bitsavers) and github.com/MarkD833/Digitalker-Digital-Voice-Selection-Software | National's DTSW-500 vocabulary software for CP/M: program and archive disks, plus Mark D.'s user guide |
| SB | smbaker.com/?p=2768 | Scott Baker's 2021 Digitalker board (ATmega, I2C, serial) |

The DT1050 data sheet refers to a separate MM52164 (speech ROM) data
sheet. That one was not found [VERIFY]. MAME's pin list numbers the word
inputs the other way round from DS. This document follows DS: **SW1 is
the LSB** (pin 15) and **SW8 the MSB** (pin 8).

---

## 1. Goal

An emulated S-100 card carrying a National Semiconductor MM54104
Digitalker speech processor (SPC) and its word ROMs. The host CPU writes
a word number; the card speaks that word, a whole recorded word, and
signals when it has finished. A program speaks a phrase by sending words
one after another.

| Decision | Recommendation |
|---|---|
| Card | Separate card, its own ports and companion instance **[DECIDE]** |
| Vocabulary | A ROM socket holding one 16 KB word set, DT1050 (SSR1 + SSR2) by default; optionally several sets on a bank latch (6.6) **[DECIDE]** |
| ROM images | User-supplied, as for the TMS6100 and SC-01 (6.6). Shipping the archive.org images is Neil's call **[DECIDE]** |
| Real hardware | Not known whether Neil has chips **[DECIDE]**. Section 9 gives board notes |
| Text-to-speech | **Not possible**: the chip can only say the words in its ROM. Host software speaks numbers and phrases from the word list (3.3) |

This is the odd one out among the four speech cards. The others build
speech from small pieces (allophones, phonemes or LPC frames). The
Digitalker plays back whole words, recorded from a real voice and
compressed. It sounds the most natural of the four, but it can say
nothing outside its ROM.

---

## 2. The chip: MM54104 facts (DS, MAME)

### 2.1 What it is

- An N-channel MOS speech processor, about 1980, using Forrest Mozer's
  waveform compression, licensed to National Semiconductor around
  1978-79.
- It reads compressed speech from up to 16 KB of ROM ("128k bits"),
  decodes it and drives an analog output. An external filter and
  amplifier drive the speaker.
- The kit: DS names the **DT1050**, an MM54104 plus two MM52164 8 KB
  ROMs, **SSR1 and SSR2**. "A highly intelligible male voice." Male,
  female and child voices were possible on other ROMs.
- Discontinued: National stopped around 1990 (DAA).

### 2.2 Pinout (40-pin DIP, DS page 5)

| Pin | Name | Dir | Meaning |
|---|---|---|---|
| 1, 2 | OSC IN, OSC OUT | | 4 MHz crystal, or an external clock on OSC IN |
| 3 | /CS | in | Chip select, low. Needed only during a command (2.4) |
| 4 | /WR | in | Write strobe. Latches SW1-8; the command runs on the **rising** edge |
| 5 | /ROMEN | out | ROM enable, for switching the ROMs' power in low-power designs |
| 6 | INTR | out | High when a speech sequence has finished (2.4) |
| 7 | CMS | in | Command select (2.4) |
| 8-15 | SW8 (MSB) ... SW1 (LSB) | in | The word number. Unused inputs tied to VSS |
| 16-19, 21-24 | RDATA 1-8 | in | Data from the speech ROM |
| 20 | VSS | | Ground |
| 25-38 | ADR 0 (LSB) ... ADR 13 (MSB) | out | ROM address, 14 bits = 16 KB |
| 39 | SPEECH OUT | out | Analog speech |
| 40 | VDD | | **+7 to +11 V** |

The two MM52164 ROMs (24-pin, +5 V) share ADR 0-12; ADR 13 drives CS1
of the pair, so SSR1 is the low 8 KB and SSR2 the high 8 KB [VERIFY
against DS page 6, which is hard to read in the scan].

### 2.3 Electrical and timing (DS page 2)

| Item | Value |
|---|---|
| VDD | 7-11 V, 45 mA |
| Logic | TTL compatible: VIL 0.8 V, VIH 2.0 V; VOH 2.4 V; VOL 0.4 V at 1.6 mA |
| Clock | 3.92-4.08 MHz external (DS); "maximum is 5 MHz" (MAME). Clock input high is 5.5 V minimum, so an external clock needs more than TTL levels |
| Speech output | 2 V peak to peak at VDD = 11 V; silence sits at 0.45 x VDD; load of 50 kohm or more |
| CMS valid to /WR rising (tAW) | 350 ns min |
| /CS low to /WR rising (tCSW) | 310 ns min |
| Data valid to /WR rising (tDW) | 50 ns min |
| CMS hold after /WR (tWA) | 50 ns min |
| Data hold after /WR (tWD) | 100 ns min |
| /WR width (tWW) | 430 ns min |
| /WR to speech out (tWSS) | 410 us |
| ROM access needed (tRED) | 2 us |

### 2.4 Commands and INTR (DS page 3)

There are only two commands. Both are given by a /WR pulse while /CS is
low; CMS picks which:

| CMS | On the rising edge of /WR |
|---|---|
| 0 | **Reset INTR and start the word** whose number is on SW1-8 |
| 1 | **Reset INTR only** |

- **INTR** "goes high at the completion of any speech sequence. It is
  reset by the next valid command. It is also reset at power up." SKTF
  says the same: low while a word is loaded and spoken, high again when
  it ends.
- Starting a word **while one is playing** starts the new one at once.
- There is **no status register** and nothing to read. The CPU learns
  that a word has ended only from INTR, which the card must bring to an
  input port or an interrupt line.
- CMS = 1 exists for interrupt-driven systems: it clears a pending
  interrupt when the program has nothing more to say.

**MAME disagrees on two points** [VERIFY in phase 0]:

1. MAME **sets** INTR (high) on a CMS = 1 command, where DS says it
   resets it.
2. MAME starts with INTR **high** at power-up, where DS says it is reset.

If "reset" in DS means "made high" (INTR as an active-low request), the
two agree; the wording of DS ("goes high at the completion") suggests
not. The card design below follows **DS**: INTR low after power-up and
after CMS = 1. See open question 6.

### 2.5 The DT1050 word list (DS Table I)

144 addresses, 00h-8Fh. "Address 143 is the last legal address ...
Exceeding address 143 will produce pieces of unintelligible invalid
speech data."

| Range | Contents |
|---|---|
| 00h | THIS IS DIGITALKER |
| 01h-1Fh | ONE to NINETEEN, TWENTY to NINETY (14h-1Bh), HUNDRED 1Ch, THOUSAND 1Dh, MILLION 1Eh, ZERO 1Fh |
| 20h-39h | The letters A to Z |
| 3Ah-3Fh, 40h, 48h-8Fh | Words, alphabetical: AGAIN, AMPERE, AND, AT, CANCEL, CASE, CENT ... VOLT, WEIGHT |
| 41h, 42h | 400 Hz and 800 Hz tones |
| 43h-47h | Silences of 20, 40, 80, 160 and 320 ms |
| 81h | "SS": makes the word before it plural |

The vocabulary suits instruments: units (VOLT, AMPERE, GALLON, DEGREE,
PERCENT, the two tones), states (READY 7Fh, ERROR 51h, DANGER
4Ch, ON 73h, OFF 72h, HIGH, LOW, UP, DOWN) and connectives (IS 60h, THE
8Ah, OF 71h, AND 3Ch). The full table is in `OCR\DT1050_Dec80.txt`.

DS on phrasing: insert silences between words. Put 80 ms before a word
starting with K, T, P, B, D or G, and 40 ms after a word ending in one.

### 2.6 Speech data: the ROM format (MAME)

MAME's notes, from reverse engineering. Kevin Horton single-stepped a
real chip; Galibert worked from resynthesised samples.

- The ROM starts with a table of **16-bit big-endian** pointers, one per
  word: word n's segment list is at `ROM[2n]:ROM[2n+1]` (14 bits). So a
  ROM can hold up to 256 words.
- A word is a list of **3-byte segments**, little-endian:
  `MMAAAAAA AAAAAAAA ERRRSSSS` (byte 2, 1, 0).
  - M: mode 0-3. A: data address. R: repeat count 1-8. S: number of
    waveforms 1-16. E: last segment of the word.
  - A = 0 is a silence of 5.12 ms x (R+1) x (S+1).
- Modes:
  - **0 and 2, voiced** (9 bytes per waveform): volume (3 bits), pitch
    (5 bits, about 80-200 Hz) or a pitch change, and 32 samples of
    2-bit ADPCM. The 128-sample period is rebuilt by mirroring and
    zeroing: mode 0 keeps the odd harmonics, mode 2 the even ones.
  - **3, unvoiced** (33 bytes per waveform): 128 samples of ADPCM.
  - **1: unknown.** No dumped ROM is known to use it. MAME logs it and
    skips the segment.
- After the last segment, MAME adds a closing silence. Its comment says
  8.192 ms; its code plays 81920 samples, which is **81.92 ms** at the
  1 MHz rate [VERIFY in phase 0 against DAA recordings].
- MAME raises INTR at the **start** of that closing silence, so INTR
  comes slightly before the sound has fully ended [VERIFY].

### 2.7 Audio output (DS page 7)

- The output wants a band-pass shape: a low end at about **200 Hz**
  (100 Hz for a low male voice, 300 Hz for a female or child voice),
  and a top cutoff of **6-8 kHz**. A small speaker can supply the low
  end itself.
- DS shows a "minimum filter" and a fuller op-amp filter, both into an
  LM386.
- MAME runs its stream at **clock / 4 = 1 MHz**, holding each sample
  value for the pitch-scaled interval. The companion resamples to the
  sound device's rate and applies the DS filter (6.4).

---

## 3. Host interface (emulated card)

### 3.1 Ports **[DECIDE]**

Recommended: **`BAh` and `BBh`**, after the SP0256 (`B4h`/`B5h`),
Votrax (`B6h`) and TMS5220 (`B8h`/`B9h`) cards. Jumper-selectable on a
real board.

| Port | Dir | Meaning |
|---|---|---|
| BAh (base) | OUT | Say word n: latch n on SW1-8 and pulse /WR with CMS = 0 |
| BAh | IN | Card status, below (the same byte as base+1) |
| BBh (base+1) | IN | Card status, below |
| BBh | OUT | Card control, below |

**Card status (IN base or base+1):**

| Bit | Meaning |
|---|---|
| 0 | INTR: 1 = the last word has finished (or nothing has been said since a reset) |
| 1 | 1 = speaking (the inverse of bit 0, for convenience) |
| 2 | 1 = a ROM image is loaded |
| 3-5 | The selected ROM bank, if banks are used (6.6) |
| 6 | 1 = card present and companion connected |
| 7 | Reads 0, so a missing card (FFh) can be told apart |

Reading status changes nothing. INTR is reset only by a command, as on
the chip.

**Card control (OUT base+1):**

| Bit | Meaning |
|---|---|
| 0 | 1 = pulse /WR with CMS = 1: **reset INTR only** (2.4) |
| 3-5 | ROM bank 0-7, if banks are used (6.6) **[DECIDE]** |
| 1, 2, 6, 7 | Write 0 |

Bit 0 is self-clearing: writing 01h issues the command once.

### 3.2 Speaking a phrase (8080)

```
; Say a phrase. HL = list of word numbers, ended by FFh.
; Polled; uses A. Returns when the last word has finished.
SAYPH:  MOV  A,M
        CPI  0FFH
        RZ                      ; end of the list
        OUT  DTK_BASE           ; say it: INTR goes low
        INX  H
SAYW:   IN   DTK_BASE
        ANI  01H                ; INTR
        JZ   SAYW               ; still speaking
        JMP  SAYPH

; "THE TIME IS TWELVE THIRTY"
PHTIME: DB   8AH, 8BH, 60H, 0CH, 15H, 0FFH
```

- **Starting a word interrupts the one before**, so the program must
  wait for INTR before sending the next. A program that sends too
  early cuts words short. That's the chip's behaviour, not a card fault.
- Silences (43h-47h) are words too, so pauses go in the list.
- An **interrupt-driven** version (INTR on an RST, 6.5) lets a game
  keep running while it talks. When the phrase ends, the handler writes
  01h to base+1 (CMS = 1) to clear the interrupt.

### 3.3 Speaking numbers (host software)

No text-to-speech is possible, but numbers are. A routine turns a value
into DT1050 words: 1234 becomes ONE THOUSAND TWO HUNDRED THIRTY FOUR
(01h 1Dh 02h 1Ch 15h 04h). With POINT (7Ah) and MINUS (6Dh), and the
units, an 8080 program can read out a measurement: "MINUS TWELVE POINT
FIVE VOLT SS". Phase 3 (12) writes this routine, and a `DTALK.COM` that
takes words by name:

```
A>DTALK THE TIME IS TWELVE THIRTY
A>DTALK 1234 VOLT
```

`DTALK` looks the names up in a table built from DS Table I. With
another ROM set it needs that set's word list.

---

## 4. Vocabulary ROMs

### 4.1 What exists (ARC, DAA)

| Set | Size | Contents |
|---|---|---|
| SSR1 + SSR2 (DT1050) | 2 x 8 KB | The standard kit, 2.5. Male voice |
| SSR5 + SSR6 | 2 x 8 KB | More National vocabulary. "Science/math focus" (DAA). Word list not in hand [VERIFY] |
| DT1052 | 2 KB | 0-9 and POINT. Probably a demo |
| Jameco JE520 | 4 x 8 KB | The JE520 card for the Apple II and C64 |
| RS Type 2, Type 4 | 8 KB each | RS Components (UK), British accent |
| Sensaphone | 16 KB | Autodialer. "Not quite compatible": endian changes in some tables (SB) |
| Elevator, Genesis alarm, Duofone | 4-32 KB | Commercial products |
| Scorpion, Harem, Face Off | various | Zaccaria Scorpion pinball, I.G.R. Harem; Face Off "cannot get to work with digitalker IC" (ARC) |

National's SSR3 and SSR4 may never have existed (DAA). Word lists exist
only for the National sets; DAA names the other sets' words by ear.

### 4.2 DTSW-500: National's CP/M vocabulary software (DVSS)

National sold a CP/M package for building **custom** vocabulary ROMs
from a library of 654 stock words and sounds ("500 highly intelligible
English words in a male speaking voice"). Both disks survive on
bitsavers, and are in `Digitalker\CPM\`:

| Disk | Files |
|---|---|
| Program | ALIST.COM, VLC.COM, VLE.COM, IBUILD.COM, IBURN.COM, DVSSBT.OVR, CRCK.COM, and a VERIFY job (VERIFY.SUB/.VOC/.WRK/.ROM) |
| Archive | STDARC.DAT (208 KB, the word library), STDARC.IDX |

- Both are **256,256-byte 8" single-density** images, the same format
  as the IMSAI's FIF drives, so they should mount in CPMEMU as they are
  [VERIFY].
- Mark D. ran the package under RunCPM. It picks words from the library
  and builds ROM images. It cannot encode new recordings: that tool is
  lost.
- IBURN probably drives a PROM programmer [VERIFY what it expects].
  IBUILD's output may be a file we can load straight into the card.
- So a user could build their own Digitalker vocabulary **under real
  CP/M, inside CPMEMU, with National's own tools**, and then load it
  into the emulated card. That fits this project well.
- Licence: National's (now TI's) software, no licence stated. Shipping
  the disks is the same question as the ROMs **[DECIDE]**.

### 4.3 Our own vocabulary **[DECIDE]**

The decoder is fully known, so an **encoder** can be written: take a
recorded word, find pitch periods, choose modes and quantise against
MAME's tables, then check by decoding. That gives a ROM set we own and
can ship, in a voice of our choosing, with our own words (CP/M, IMSAI,
DIRECTORY, ...). It is a substantial piece of work: phase 5 (12),
optional. The DAA recordings give a target to compare quality against.

---

## 5. Period context

- DS is dated December 1980, so a Digitalker card fits an S-100 system
  from 1981 on, like the TMS5220 and SP0256 cards.
- Period uses:
  - the **Jameco JE520** card for the Apple II (JE520-AP) and C64
    (JE520-CM);
  - the **Arfon** speech board for the Nascom, reviewed in INMC 80 News
    (late 1981): "good value for money and great fun to use", though
    words "sometimes" sound "slightly wrong" when strung together;
  - Sensaphone autodialers, alarm panels, elevators;
  - Zaccaria's Scorpion pinball and I.G.R.'s Harem arcade game. Stern's
    Mazer Blazer appears to use it, but its speech ROMs are undumped.
- This doc found **no S-100 Digitalker card**. One is plausible: DS
  calls the chip "COPS and MICROBUS compatible" and shows bus
  interfaces, and the bus side is simpler than any of the other three.
- Modern boards: Scott Baker's (2021, ATmega with I2C, serial and Wi-Fi;
  a 512 KB flash holds many ROM sets, bank-selected on A14-A17), and
  Digichiver (an RP2354 emulates the ROMs and records the output).

---

## 6. Emulation design

### 6.1 Process split

The pattern from the other speech cards, with its own instance:

```
 cpmemu.exe (digitalker.c)            speech-player.exe --chip digitalker
 -------------------------            -----------------------------------
 OUT base   ---- SAY word -------->   MAME digitalker core
 OUT base+1 ---- RESET_INTR / BANK ->  + ROM image(s) (user-supplied)
 IN  base   <--- local INTR latch      1 MHz samples -> filter -> resample
            <--- END (seq) --------    -> SDL3 audio stream -> speakers
```

- **Companion:** the same `speech-player.exe`, a fourth instance with
  `--chip digitalker` **[DECIDE]**. Recommended TCP **13757**, the next
  free port after 13754-13756.
- **cpmemu side:** `digitalker.c` holds the two ports, the INTR latch,
  the bank number and the CNF keys.

### 6.2 INTR without round trips

This chip is easier than the TMS5220 (TMS5220_CARD.md 6.2): there is
nothing to read but INTR, and cpmemu knows exactly when INTR falls.

- **OUT base (say a word):** cpmemu sends SAY with a sequence number and
  **clears INTR at once**. The next IN sees "speaking" with no wait.
- **OUT base+1 bit 0 (CMS = 1):** cpmemu sends RESET_INTR and clears
  INTR at once.
- **END from the companion:** carries the sequence number of the word
  that ended. cpmemu sets INTR **only if it is the latest SAY**. An END
  for a word that was cut short by a newer one is ignored.
- IN never blocks. If the companion is gone, INTR is set after a
  timeout (500 ms [DECIDE]) so polling programs don't hang, and status
  bit 6 shows it disconnected.

### 6.3 When END is sent: chip time

- The companion runs the chip **W ms ahead** of the audio being played
  (`DIGITALKER_WINDOW_MS`, recommended 20), with the audio device
  setting the pace, as for the TMS5220 (TMS5220_CARD.md 6.3).
- END is sent when the **decoder** reaches the point where the chip
  raises INTR, not when the speaker does. So the host sends the next
  word while the last W ms of the previous one are still playing, and
  the new word is decoded straight after it. Phrases join with no
  extra gap, as on the real chip.
- Sending END only when the audio has finished would add the audio
  buffer's latency (tens of ms) to every gap between words. That would
  be audible in long phrases.

### 6.4 Engine: MAME digitalk.cpp

| Item | From MAME (`src/devices/sound/digitalk.cpp`, `.h`) |
|---|---|
| Licence | `// license:BSD-3-Clause`, copyright Olivier Galibert |
| Origin | Reverse engineered from Kevin Horton's resynthesised samples (Scorpion) and single-stepping work |
| ROM | The vocabulary only. The codec tables (`pcm_levels`, `delta1`, `delta2`, `pitch_vals`) are in the source |
| Clock | Stream rate = clock / 4 (1 MHz at 4 MHz) |
| Interface | `data_w`, `cs_w`, `cms_w`, `wr_w`, `intr_r`. Starts on /WR rising with /CS low |
| Known gaps | Mode 1 unsupported; the closing-silence length and INTR polarity questions (2.4, 2.6) |

The engine is extracted from MAME's device framework, as the other
three cores are. All four are BSD-3, so `speech-player.exe` stays
permissive.

After the decoder, the companion applies the DS band-pass (200 Hz to
7 kHz by default, `DIGITALKER_FILTER`), then resamples 1 MHz to the
device rate with a proper low-pass. A plain decimation would alias.

### 6.5 Interrupt

- INTR is level-triggered on the chip. With `DIGITALKER_INT` set, the
  latch drives `cpu_irq()` with the chosen RST byte while INTR is high,
  as the TU-ART card does (`cromemco_tuart_card.c`).
- The handler either sends the next word (which clears INTR) or writes
  01h to base+1 (CMS = 1) to clear it with nothing more to say.
- After power-up INTR is low (DS), so no interrupt fires until the
  first word ends.
- cpmemu's interrupt paths are not yet covered by tests [VERIFY with a
  test program in phase 2].

### 6.6 The ROM socket and banks **[DECIDE]**

- `DIGITALKER_ROM` names the vocabulary: one 16 KB file, or two 8 KB
  files joined low then high (`SSR1.bin+SSR2.bin`). Smaller sets (DT1052
  at 2 KB) are padded with FFh [VERIFY how the chip reads empty ROM].
- **Banks (recommended):** up to 8 sets, `DIGITALKER_ROM = SSR1.bin+
  SSR2.bin@0, SSR5.BIN+SSR6.BIN@1, my.rom@2`, chosen by control bits
  3-5. On a real board that is a latch on the ROM socket's upper address
  lines, as on Scott Baker's board. Without banks, the card holds one
  set and bits 3-5 are ignored.
- A bank change takes effect at the next word. Changing bank in the
  middle of a word makes the chip read the new ROM from that point,
  which is what real hardware would do. The user is responsible.
- If a file is missing or the wrong size, the companion names it and
  exits, following the existing ROM convention (`build\rom\`).
- **Not shipped by default:** the archive.org images carry no licence,
  and National's data now belongs to TI. The user supplies them, as for
  the TMS6100 and SC-01 ROMs. Neil may decide to ship them with a
  notice like LICENSES/CROMEMCO.txt **[DECIDE]**.
- With no ROM loaded, status bit 2 is 0 and SAY gives silence followed
  by END, so polling programs still run.

### 6.7 Configuration

| Key | Default | Meaning |
|---|---|---|
| `DIGITALKER` | `off` | Install the card |
| `DIGITALKER_BASE` | `BA` | First of the two ports (3.1) |
| `DIGITALKER_ROM` | (none) | Vocabulary image(s), with banks (6.6) |
| `DIGITALKER_CLOCK` | `4000000` | Oscillator in Hz. A faster clock raises the pitch and speed together |
| `DIGITALKER_WINDOW_MS` | `20` | Render-ahead (6.3) |
| `DIGITALKER_FILTER` | `200-7000` | Output band-pass in Hz (2.7); `off` for the raw DAC |
| `DIGITALKER_INT` | `off` | INTR to the CPU: `off`, or an RST number 0-7 |
| `DIGITALKER_HOST` / `DIGITALKER_PORT_TCP` | `127.0.0.1` / `13757` | Where the companion listens |
| `DIGITALKER_AUTOSTART` | `off` | cpmemu starts the companion (COMPANIONS.md pattern) |

`MON> CARDS` shows `Digitalker speech` with `[player connected]` or
`[no player]`, and `ROM: n banks`.

The prefix `DIGITALKER` is long; `DTALK` or `NSC_SPEECH` are shorter
**[DECIDE]**.

### 6.8 Wire protocol (TCP 13757)

Same framing as the sound and speech cards.

| Code | Dir | Name | Payload | Meaning |
|---|---|---|---|---|
| 0x01 | cpmemu -> player | SAY | u8 seq, u8 word | /WR with CMS = 0 and the word number |
| 0x02 | cpmemu -> player | RESET_INTR | none | /WR with CMS = 1 |
| 0x03 | cpmemu -> player | PING | none | Connection check |
| 0x04 | cpmemu -> player | BANK | u8 bank | ROM bank 0-7 (6.6) |
| 0x05 | cpmemu -> player | CLOCK | u32 Hz | Clock change |
| 0x06 | cpmemu -> player | PAUSE | u8 on | Freeze or release chip time (7) |
| 0x07 | cpmemu -> player | STOP | none | Silence now (card reset, snapshot restore) |
| 0x80 | player -> cpmemu | END | u8 seq | The decoder reached INTR for word `seq` (6.3) |
| 0x82 | player -> cpmemu | PONG | u8 chip, u8 banks | chip 7 = Digitalker (after SP0256 1-2, SC-01 3-4, TMS5220 5-6); banks loaded |

---

## 7. Snapshot, pause and reset

- **`MON> SAVE`/`RESTORE`:** the INTR latch, the last SAY sequence
  number and the bank, as with the other sound cards. The chip's
  internal state is not saved. A restore sends STOP and sets INTR, so a
  word in progress is lost but a polling program carries on.
- **`MON>` pause:** cpmemu sends PAUSE. The companion freezes chip time
  and fades out the audio, and resumes on release **[DECIDE]**. A word
  is atomic, so without this the word would simply finish while the CPU
  is stopped. That is harmless either way, which makes this a weaker
  case than the TMS5220's.
- **`MON> RESET`** (S-100 RESET): the MM54104 has **no reset pin**. On a
  real board the current word plays to its end, and INTR is not
  touched. The emulated card does the same: nothing **[DECIDE]**.
  Power-on (starting cpmemu) leaves INTR low (DS).

---

## 8. Programs and testing

- **Ground truth:** DAA has every word of most ROMs recorded through a
  real MM54104. Phase 0 renders the same words through the extracted
  MAME core and compares them: length, pitch track and spectrum. That
  settles the closing silence (2.6) and finds any decoder errors.
- INTR polarity (2.4) cannot be heard in recordings. It needs a real
  chip, or Digichiver's or Scott Baker's firmware, which drive the pins
  [VERIFY by reading github.com/sbelectronics/digitalker].
- Test programs, in the style of the other cards' tests: say every
  DT1050 word and check that each END arrives; cut a word short and
  check that its END is ignored; an RST-driven phrase.

---

## 9. Hardware notes (a plausible period board)

For a physical card later, and to keep the emulated one honest.

- **Supplies:**
  - SPC: +9 V from the S-100 +16 V rail through a 78L09. The +8 V rail
    is unregulated and can sag towards 7 V under load, the SPC's
    minimum, so it is a poor choice.
  - ROMs and logic: +5 V from +8 V through a 7805.
- **Word latch:** a 74LS374 on the data bus, loaded by the port write,
  drives SW1-8. The S-100 write pulse is too short and too early for the
  SPC's timing (tAW 350 ns, tCSW 310 ns, tWW 430 ns), so the board does
  not wire pWR to /WR directly.
- **Command sequencer:** a small one-shot chain, or a 74LS164 clocked
  from the bus clock, which after a port write:
  1. sets CMS (0 for base, 1 for base+1 bit 0) and pulls /CS low;
  2. after at least 350 ns, pulls /WR low for at least 430 ns;
  3. releases /WR (the command runs) and then /CS.
  The data stays in the 374, so the CPU never waits. No wait states are
  needed, unlike the TMS5220.
- **INTR:** through a 74LS367 buffer onto data bit 0 for the status
  port, and through a jumper to an S-100 VI line or PINT.
- **ROM socket:** two 2364-style 24-pin sockets for MM52164s, or one
  27128 EPROM (16 KB). Banks: a 27512 with a 74LS174 latch on A14-A16,
  loaded from control bits 3-5. The EPROM must be fast enough for tRED
  (2 us), which any period EPROM is.
- **Clock:** a 4.0 MHz crystal, 1 Mohm and 1.5 kohm, 20 pF and 50 pF,
  as DS page 5.
- **Audio:** the DS filter (200 Hz high-pass, 6-8 kHz low-pass) into an
  LM386, a volume pot and a 3.5 mm jack.

---

## 10. The four speech cards compared

| | SP0256-AL2 | SC-01 | TMS5220 | Digitalker (this doc) |
|---|---|---|---|---|
| Year | About 1981 | 1980 | 1981 (5220C 1983) | 1980 |
| Method | Allophone ROM (LPC inside) | Phoneme ROM + formant filters | LPC decoder, no vocabulary | Compressed recorded words |
| What it can say | Anything | Anything | Anything with LPC data | **Only its ROM's words** |
| Host writes | 1 byte per allophone | 1 byte per phoneme | Commands or an LPC stream | 1 byte per **word** |
| Buffer / handshake | One-deep (LRQ) | None (A/R) | 16-byte FIFO | None (INTR at end of word) |
| Quality | Robot voice | Robot voice | Near recorded | **Recorded voice** |
| Supply | +5 V | +7 to +14 V | +5 V and -5 V | +7 to +11 V, ROMs +5 V |
| Speech ROM | Built in | Built in | Optional TMS6100 | **Required**, 16 KB |
| Text-to-speech | Host rules or CTS256A | Host rules | Host rules + our phoneme set | None; numbers and word lists |
| Emulator core | MAME sp0256 (BSD-3) | MAME votrax (BSD-3) | MAME tms5220 (BSD-3) | MAME digitalk (BSD-3) |
| Emulator ROM | Ships, attributed to Microchip | User-supplied | None needed | User-supplied (or ships, [DECIDE]) |
| TCP port | 13754 | 13755 | 13756 | 13757 |

---

## 11. Open questions for Neil

1. A separate card on ports `BAh` (say word, status) and `BBh` (status,
   control) (3.1)?
2. ROM banks: up to 8 sets chosen by control bits 3-5, or one set only
   (6.6)?
3. ROM images: user-supplied, or ship the archive.org National sets
   with a notice like CROMEMCO.txt (6.6)?
4. DTSW-500: put the two CP/M disks on a disk for the card's profile,
   and try building a ROM with it in phase 0 (4.2)? Same licence
   question as 3.
5. Write our own encoder and vocabulary ROM, a voice and words we own
   (4.3)? If so, whose voice?
6. Where DS and MAME disagree on INTR (power-up and CMS = 1), follow DS
   (2.4)?
7. END in chip time with a 20 ms render-ahead, so words join without
   gaps (6.3)?
8. `MON> RESET` does nothing to the chip, as on a real board (7)?
9. CNF key prefix: `DIGITALKER`, `DTALK` or `NSC_SPEECH` (6.7)?
10. Share `speech-player.exe` as a fourth instance on TCP 13757 (6.1)?
11. Do you have MM54104 chips or SSR ROMs, i.e. is a physical board in
    view (9)?

---

## 12. Phases (when development is approved)

| # | Phase | Output |
|---|---|---|
| 0 | Spike | Extract MAME digitalk; render DT1050 words to WAV and compare with DAA; settle the closing silence, ROM order (SSR1 low?), empty-ROM behaviour; read SB's firmware for INTR polarity; mount the DTSW-500 disks in CPMEMU and see what IBUILD and IBURN produce |
| 1 | Companion | `--chip digitalker` in speech-player.exe: SAY/END with sequence numbers, render-ahead, filter and resampler, ROM banks, TCP 13757 |
| 2 | cpmemu card | digitalker.c: ports, INTR latch, banks, CNF keys, MON> CARDS; an interrupt test program |
| 3 | Host software | SAYPH and number-speaking routines; `DTALK.COM` (words by name and numbers) |
| 4 | DTSW-500 | If question 4 is yes: a profile disk with the package, and a recipe for building a ROM and loading it into the card |
| 5 | Own vocabulary | If question 5 is yes: an encoder (recordings to Digitalker data) and a shippable ROM set |
| 6 | Docs + packaging | Reference doc, GUIDE.md port map, a profile |
