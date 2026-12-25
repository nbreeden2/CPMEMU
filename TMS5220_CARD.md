# TMS5220 LPC Speech Card - Spec and Design (DRAFT)

Status: **draft for review, spec and design only, no code** (2026-12-25).

Decisions still open are marked **[DECIDE]**, each with a
recommendation. Facts not yet confirmed are marked **[VERIFY]**.
Decisions Neil has already made are marked **(decided)**.

Companion documents: [SPEECH_CARD.md](SPEECH_CARD.md) (SP0256-AL2) and
[VOTRAX_CARD.md](VOTRAX_CARD.md) (SC-01). This card reuses their
companion-process design. Section 10 compares all three.

Sources are the OCRed documents in `TMS5220\OCR\`:

| Short name | File | Notes |
|---|---|---|
| DM | `whtech_TMS5220.pdf` | *TMS 5220 Voice Synthesis Processor Data Manual*, TI, preliminary, June 1981 (DM-02). The main source |
| DMC | `whtech_TMS5220C_manual.pdf` | *TMS5220C* data manual, TI. Adds Load Frame Rate, the hardware clear and the ceramic resonator option |
| VSM | `whtech_TMS6100_manual.pdf` | *TMS 6100* (128K-bit speech ROM), TI tentative data, June 1980 |
| TTS | `whtech_TI99_Text-to-Speech.pdf` | *Text-to-Speech (English)* for the TI-99/4A, TI 1982. Allophone-to-LPC approach |
| ECHO | `echo2_Manual.pdf` | Street Electronics *Echo ][* manual: TEXTALKER and the SPEAKEASY phoneme system |
| ECHO12 | `echo2_Textalker_v1.2.pdf` | TEXTALKER v1.2 release notes |
| ART | `whtech_Articles_TI_Speech.pdf` | Collected magazine articles on TI LPC speech |
| CON | `whtech_Speech_in_console.pdf` | A TI-99/4A hobbyist note on moving the speech unit inside the console |

`echo2_TMS5220_datasheet.pdf` is a second scan of the TMS5220 data sheet.
It is locked and could not be OCRed, so DM is used throughout. The
TMS5200 data sheet listed on whtech (`TMC 0285 Speech Synthesis
Processor.pdf`) is an empty file on their server.

TI's bit numbering: DM and DMC number data bits **D0 = MSB, D7 = LSB**.
This document uses the normal convention throughout, **bit 7 = MSB**,
and converts all of TI's tables to it.

---

## 1. Goal

An emulated S-100 card carrying a TI TMS5220 Voice Synthesis Processor
(VSP), with a socket for TMS6100 speech ROMs (VSMs). The host CPU either
streams LPC speech data into the chip, or tells it to speak from the
ROM. Text-to-speech runs on the host: it builds LPC frames from a
phoneme set that we write ourselves.

| Decision | Choice |
|---|---|
| Card | Separate card, its own ports and companion instance **(decided)** |
| Chip | TMS5220 by default; TMS5220C selectable **(decided)** |
| Speech ROM | A TMS6100 socket, with user-supplied ROM images **(decided)** |
| Real hardware | Neil has no TMS5220 chips, so this is emulator-only for now **(decided)**. Section 9 gives board notes only |
| Text-to-speech | An LPC phoneme set, joined on the host as the Echo ][ did **(decided)**. We write our own set (section 5) |

Like the SP0256 card, this chip has **no ROM in the emulator**. The LPC
decoding tables are in the chip's logic, and MAME has them as source
code under BSD-3 (6.4). Only VSM speech data is copyrighted, and that is
optional and user-supplied.

---

## 2. The chip: TMS5220 facts (DM)

### 2.1 What it is

- A P-channel MOS chip in a 28-pin, 600-mil DIP. Supplies are +5 V and
  -5 V only (DM 1.2).
- It decodes **pitch-excited LPC**: a 10-pole lattice filter (the vocal
  tract) driven by a pulse (voiced sounds) or noise (unvoiced sounds).
  The output goes through an 8-bit DAC (DM 1.3, 8).
- Speech data comes **from the CPU** (Speak External, through a 16-byte
  FIFO) or **from up to 16 TMS6100 ROMs** on a 4-bit serial bus
  (Speak). No glue logic is needed for the ROMs (DM 4).
- There is no built-in vocabulary. What it says depends entirely on the
  data it is fed.

**Family** (Wikipedia, *Texas Instruments LPC Speech Chips*; ECHO):

| Part | Year | Notes |
|---|---|---|
| TMS5100 (TMC0280) | 1978 | Speak & Spell. ROM bus only, no CPU bus |
| TMS5200 (TMC0285, CD2501E) | 1980 | Adds the CPU bus and FIFO. Early TI-99/4A Speech Synthesizer; early Echo ][ (ECHO calls it "TMS 5200") |
| **TMS5220** | 1980-81 | New LPC tables. Same pins as the 5200, but not the same behaviour. DM is dated June 1981 |
| **TMS5220C** | 1983 | Drop-in replacement for the 5220. Adds Load Frame Rate and the hardware clear (2.6) |

### 2.2 Pinout (28-pin DIP, DM 11.2 and DMC Table 2-1)

| Pin | Name | Dir | Function |
|---|---|---|---|
| 1 | D0 (TI "DBUS 7") | I/O | Data bus, LSB |
| 2 | ADD1 | O | VSM address bus, LSB |
| 3 | ROMCLK | O | Clock to the VSM (160 kHz at 640 kHz) |
| 4 | VDD | | -5 V |
| 5 | VSS | | +5 V |
| 6 | OSC | I | Oscillator (RC to -5 V, 10 pF to VSS) |
| 7 | T11 | O | Sync |
| 8 | SPEAKER | O | Audio (a current source, 2.7) |
| 9 | I/O | O | Serial data out (test) |
| 10 | PROM OUT | O | Test only |
| 11 | VREF | | Ground (0 V) |
| 12 | D5 (TI "DBUS 2") | I/O | Data bus |
| 13 | D6 (TI "DBUS 1") | I/O | Data bus |
| 14 | D7 (TI "DBUS 0") | I/O | Data bus, MSB |
| 15 | M0 | O | VSM command bit 0 |
| 16 | M1 | O | VSM command bit 1 |
| 17 | /INT | O | Interrupt, active low |
| 18 | READY | O | Transfer complete, **active low** (2.4) |
| 19 | D4 (TI "DBUS 3") | I/O | Data bus |
| 20 | TEST | | Test only, do not connect |
| 21 | ADD8/DATA | I/O | VSM address MSB, and serial data in from the VSM |
| 22 | D3 (TI "DBUS 4") | I/O | Data bus |
| 23 | ADD4 | O | VSM address |
| 24 | D2 (TI "DBUS 5") | I/O | Data bus |
| 25 | ADD2 | O | VSM address |
| 26 | D1 (TI "DBUS 6") | I/O | Data bus |
| 27 | /WS | I | Write select, active low |
| 28 | /RS | I | Read select, active low |

[VERIFY] the pin numbers against the second scan (`echo2_TMS5220_datasheet.pdf`).
DM's pin table OCRed as two interleaved columns. DMC's agrees on the
signal names, but its OCR is garbled where it gives the LSB and MSB.

### 2.3 Clock and timing (DM 2, Appendix A)

| | 8 kHz (DM's reference) | 10 kHz |
|---|---|---|
| OSC (RC) | 640 kHz | 800 kHz |
| ROMCLK | 160 kHz | 200 kHz |
| Sample period | 125 us | 100 us |
| Interpolation interval | 3.125 ms (8 per frame) | 2.5 ms |
| Frame | **25 ms** (40 Hz), 200 samples | 20 ms |

- RC values: R = 120-200 kohm for 8 kHz, 80-100 kohm for 10 kHz. To trim,
  set ROMCLK to 160 kHz on a counter (DM A.1). The operating range is
  576-704 kHz (DM 9.2).
- MAME: output rate = clock / 80 (6.4).
- **DMC:** a mask option allows a ceramic resonator instead: 320 kHz
  gives 8 kHz, 400 kHz gives 10 kHz. A 320 kHz square wave can also be
  fed in (DMC 3.1).

### 2.4 CPU interface (DM 3, 5)

**/RS and /WS** (DM Table 1):

| /RS | /WS | Bus |
|---|---|---|
| H | H | High impedance |
| H | L | Write to the VSP |
| L | H | Read from the VSP |
| L | L | DM: "Illegal condition. Results not predictable." DMC: **hardware clear** (2.6) |

**READY** is a wait request, and it is **low when the transfer is
done**. It goes high 100 ns after /RS or /WS goes low ("cannot yet be
completed"). It goes low again once the data is on the bus (read) or
latched (write). DM calls the chip a "slow memory" device that needs CPU
wait states.

| Cycle (DM Appendix C) | READY high for | Then wait before the next access |
|---|---|---|
| Write a command | 18-26 us | Read and Branch 595 us; Load Address 42 us; Speak 287 us after Load Address, otherwise 56 us; Reset 300 us; Speak External 42 us |
| Write speech data (FIFO) | up to 23 us | 10 us after /WS rises |
| Read status | 6-11 us to valid data | 12 us after /RS rises |
| Read Byte (VSM data) | 320 us, or 440 us after a Load Address | |

If a new command arrives before the last one finishes, READY stays high
until the chip can take it. The CPU just waits. MAME measured 13 us for
a read on a real chip (6.4).

**Registers** (DM 5):
- **Write** goes to the **FIFO** while Speak External is running, and to
  the **command register** at all other times.
- **Read** gives the **data register** if the last command was Read
  Byte, and the **status register** at all other times.

**Status register** (DM 5.4; DM's D0-D2 = bits 7-5):

| Bit | Name | 1 means |
|---|---|---|
| 7 | TS | Talk Status: speaking. Set by Speak at once, or by Speak External once **9 bytes** are in the FIFO. Cleared by the stop frame (at the next frame boundary), by Buffer Empty at once, or by Reset |
| 6 | BL | Buffer Low: the FIFO holds **8 bytes or fewer** ("more than half empty"). Cleared when a 9th byte is loaded |
| 5 | BE | Buffer Empty: the FIFO ran dry during Speak External. TS is cleared and speech **stops at once**, and writes go to the command register again |
| 4-0 | | Not driven (MAME: open bus) [VERIFY what an S-100 board would read here] |

**/INT** goes low (DM 3.3) when:
- TS falls (speech finished);
- BL rises (send more data);
- BE rises (the CPU was too slow). DM footnote: issuing Speak External
  while BE was 0 also raises it.

It goes high again when the status register is read, or on Reset.

### 2.5 Commands (DM Table 2, converted to bit 7 = MSB)

| Byte | Command | Notes |
|---|---|---|
| `x000xxxx` | NOP | On the 5220C, this pattern is Load Frame Rate (2.6) |
| `x001xxxx` (10h) | Read Byte | The next 8 bits from the VSM go to the data register; the next read returns them. 80 us |
| `x010xxxx` (20h) | NOP | Also Load Frame Rate on the 5220C |
| `x011xxxx` (30h) | Read and Branch | The VSM loads a new address from the 2 bytes at the current one (an indirect jump). The VSM can't be used for 240 us. "Will not work with multiple VSM systems" |
| `x100aaaa` (40h) | Load Address | Bits 3-0 = one address nibble to the VSM. Five are needed for a full 20-bit address, least significant first. A dummy read follows automatically |
| `x101xxxx` (50h) | Speak | Speak from the VSM at its current address until a stop frame |
| `x110xxxx` (60h) | Speak External | Purge the FIFO (BL = BE = 1). All writes now go to the FIFO. Speech starts once 9 bytes are in. **Reset is not recognised while it runs** (it would be taken as speech data) |
| `x111xxxx` (70h) | Reset | Stop speaking at once (no fade), clear TS, purge the FIFO, set the I/O paths to defaults, and send a dummy Load Address and dummy read to the VSM |

The commands in this table are the only ones that use the data bus
directly. Everything else comes as speech data through the FIFO.

**Power-up clear** (DM 7) works "95 percent of the time" if the supply
rises to 10 V within 2 ms. It is finished 15 ms later. For a sure
start, DM says to write **nine bytes of FFh, then a Reset**. The FFh
bytes fill the FIFO past the half-way mark if Speak External happens
to be running, and they are harmless commands (FFh = Reset) if it is
not.

### 2.6 What the TMS5220C adds (DMC)

1. **Load Frame Rate** (DMC 2.3.6), on the old NOP codes `x0x0xbcc`:
   - `b` = 0: a fixed frame length set by `cc`: 00 = 200 samples (the
     default after a clear), 01 = 150, 10 = 100, 11 = 50.
   - `b` = 1: a variable rate. Each frame in the data stream starts with
     its own 2-bit rate code.
   - Shorter frames speak faster and need more data per second.
2. **Hardware clear** (DMC 3.2.1, 3.4): /RS and /WS low together "will
   initiate the power-up sequence". DMC 3.4 says to hold both low for
   1 ms at power-on. DMC 2.3.7 calls this "the ultimate form of reset:
   set WS and RS low followed by a Reset Command". It also resets the
   frame length to 200 samples.
3. Reset also clears /INT (DMC 2.3.7).
4. The ceramic resonator option (2.3).
5. Per Wikipedia, a "minor change ... to the way energy values affect
   unvoiced frames". MAME models it (6.4).

### 2.7 Speech data: the LPC frame (DM 8.1, Figure 5, Table 3)

A frame is the target for one frame period (25 ms at 8 kHz). The chip
interpolates toward it 8 times per frame. Fields in order:

| Field | Bits | Notes |
|---|---|---|
| Energy | 4 | 0000 = silence (the frame ends here); **1111 = stop code** (speech ends) |
| Repeat | 1 | 1 = keep the previous K1-K10; only pitch follows |
| Pitch | 6 | 000000 = unvoiced (noise excitation) |
| K1, K2 | 5, 5 | |
| K3-K7 | 4 each | |
| K8-K10 | 3 each | |

| Frame type | Fields present | Bits |
|---|---|---|
| Voiced | all | 50 |
| Unvoiced (pitch 0) | E, R, P, K1-K4 | 29 |
| Repeat (R = 1) | E, R, P | 11 |
| Silent (E = 0) | E | 4 |
| Stop (E = 1111) | E | 4 |

- Average rate for male speech is about 1200 bits/s (DM). A full voiced
  frame every 25 ms would be 2000 bits/s.
- The coded values index the chip's internal parameter ROM. DM's
  "TMS 5220 Coding Table" gives the decoded values: energy up to 7789,
  pitch periods 15-159 samples, K values from -0.97850.
- **Bit order:** the FIFO shifts out "starting with the LSB from the
  First-In byte" (DM 5.2). Each field is read MSB-first. So a byte
  stream for Speak External is the frame bit string packed **LSB-first
  into bytes**. That is the format python_wizard and Talkie produce
  [VERIFY in the phase 0 spike against MAME's FIFO bit reader].
- **Stop frame:** speech fades to zero during that frame and ends at the
  next frame boundary (DM 6.4). The FIFO is cleared when Speak External
  ends (DMC 2.2.2).

The FIFO timing budget follows from this. BL rises with 8 bytes (64
bits) left, which is 1.3 to 16 frames of speech depending on the frame
types. DM's worst case is "completely empty in one more frame period (25
milliseconds)". So the host must answer BL within **25 ms**. That is 50
times the Votrax's 500 us.

### 2.8 Audio output (DM 8.2, 8.3)

- An 8-bit DAC. The lattice output is clipped to the range -128 to +127.
- The output is a **current source of 0-1.5 mA**. TI designed it for the
  external audio input of the SN76489 sound chip (as in the TI-99/4A).
  Through 1.8 kohm it swings 0-2.7 V, resting at 750 uA (half scale) when
  silent. It must be AC-coupled to an amplifier.

### 2.9 The TMS6100 speech ROM (VSM)

- PMOS. 128K bits as 16K x 8. It reads out one bit at a time (or 4,
  a mask option) on ADD8 each time M0 is pulsed. It increments its
  own address after each byte.
- **Address:** 20 bits sent as 5 nibbles, least significant first (one
  Load Address command each). 14 bits address the byte, 4 bits are a
  **mask-programmed chip select ("bank")**, and 2 are ignored. So up to
  16 ROMs share the bus with no select logic. That is 256 KB, "about 30
  minutes of speech" (DM 4).
- **M0/M1:** 00 idle, 01 load address nibble, 10 read (the first read
  after a load is a dummy that starts the fetch), 11 read-and-branch.
- When a read runs past the end of one bank, the next bank's chip takes
  over by itself (VSM 2).
- Clock is 100-200 kHz (160 kHz from the VSP at 8 kHz).
- **Bit order [VERIFY]:** DM 4 says the VSM shifts a byte out "starting
  with the MSB". VSM 2 says data is read "from LSB to MSB". MAME notes
  that bytes read back by Read Byte are bit-reversed compared with the
  ROM. Phase 0 settles this against MAME and a known dump.
- Supply: VSM 3.2 gives VDD around -9 V, but its OCR is garbled. On the
  TI-99/4A speech unit the ROMs run from the VSP's supplies [VERIFY].
  This matters only for a real board.

---

## 3. Host interface (emulated card)

### 3.1 Ports **[DECIDE]**

Recommended: **`B8h` and `B9h`**, after the SP0256 card (`B4h`/`B5h`) and
the Votrax (`B6h`). Jumper-selectable on a real board.

| Port | Dir | Meaning |
|---|---|---|
| B8h (base) | OUT | Chip write (/WS): a command, or FIFO data during Speak External |
| B8h | IN | Chip read (/RS): the status register, or the data register after Read Byte |
| B9h (base+1) | IN | Card status, below |
| B9h | OUT | Card control, below |

**Card status (IN base+1):**

| Bit | Meaning |
|---|---|
| 0 | /INT pin: 1 = interrupt pending (pin low) |
| 1 | Model: 0 = TMS5220, 1 = TMS5220C |
| 2 | 1 = a VSM image is loaded in the socket |
| 6 | 1 = card present and companion connected |
| 7 | Reads 0, so a missing card (FFh) can be told apart |

Reading base+1 does **not** clear the interrupt. Only a chip read on
base does, as on the real pin.

**Card control (OUT base+1):**

| Bit | Meaning |
|---|---|
| 0 | 1 = pulse /RS and /WS low together for 1 ms: the **hardware clear**. On the 5220C it is the documented power-up sequence (2.6). On the 5220 the result is "not predictable" (DM Table 1), and the emulated card does nothing **[DECIDE]** |
| 1-7 | Write 0 |

This port is the one piece of the design that isn't standard. A real
board needs it only for the 5220C's clear, and S-100 RESET could drive
the same logic (8).

### 3.2 Speaking LPC data (8080)

The data is a packed LPC stream ending in a stop frame. Tools pad it
with FFh to at least 16 bytes. Speech only starts once 9 bytes are in
the FIFO, and FFh is harmless (2.5).

```
; Speak LPC data with Speak External. HL = data, DE = length (>= 16).
; Polled; uses A, B. Returns when speech has ended.
SPEXT:  MVI  A,60H
        OUT  TMS_BASE           ; Speak External: FIFO purged
        MVI  B,16               ; first fill; speech starts at the 9th byte
SPX1:   MOV  A,M
        OUT  TMS_BASE
        INX  H
        DCX  D
        MOV  A,D
        ORA  E
        JZ   SPX4               ; all data sent
        DCR  B
        JNZ  SPX1
SPX2:   IN   TMS_BASE           ; b7 TS, b6 BL, b5 BE
        MOV  B,A
        ANI  20H
        JNZ  SPX4               ; BE: speech has ended (stop or underrun)
        MOV  A,B
        ANI  40H
        JZ   SPX2               ; more than 8 bytes queued: wait
        MVI  B,8                ; room for 8 more
        JMP  SPX1
SPX4:   IN   TMS_BASE
        ANI  80H
        JNZ  SPX4               ; wait for TS = 0
        RET
```

- After the stop frame the chip leaves Speak External and purges the
  FIFO. Any padding written after that lands in the command register as
  FFh = Reset, which is harmless.
- If BE rises **before** the stop frame, the host was too slow. The
  rest of the data must not be written: it would be taken as commands.
  The `JNZ SPX4` above handles that.
- [VERIFY in phase 0] whether BE also rises at a normal stop. DMC 2.2.2
  says the FIFO is cleared at termination, so it probably does.
- An **interrupt-driven** version (/INT on BL) lets a game keep running
  while it talks. The 25 ms budget is plenty for that.

### 3.3 Speaking from the VSM (8080)

```
; Speak the phrase at VSM address HL (bank in D, 0-15).
SPVSM:  MOV  A,L
        CALL LDNIB              ; bits 0-3
        MOV  A,L
        RRC
        RRC
        RRC
        RRC
        CALL LDNIB              ; bits 4-7
        MOV  A,H
        CALL LDNIB              ; bits 8-11
        MOV  A,H                ; bits 12-13 + bank bits 0-1
        RRC
        RRC
        RRC
        RRC
        ANI  03H
        MOV  B,A
        MOV  A,D
        RLC
        RLC
        ANI  0CH
        ORA  B
        CALL LDNIB
        MOV  A,D                ; bank bits 2-3 (2 ignored bits = 0)
        RRC
        RRC
        CALL LDNIB
        MVI  A,50H
        OUT  TMS_BASE           ; Speak
        RET
LDNIB:  ANI  0FH
        ORI  40H                ; Load Address
        OUT  TMS_BASE
        RET
```

A real board needs no delays here: READY holds the CPU for the 42 us
each Load Address takes. On a TI-99/4A phrase ROM, the address of a
word comes from a lookup table in the ROM itself, read with Read Byte.

---

## 4. Text-to-speech on the host

The same layers as the other two cards. Only the last layer is
TMS5220-specific.

1. **Text to phonemes:** our own letter-to-sound rules, written fresh
   from the NRL 1976 rules (SPEECH_CARD.md 5). The NRL rules are a US
   Government work and generally treated as public domain. Later
   implementations are not, so we write our own.
2. **Phonemes to a TMS5220 frame stream:** the phoneme set (section 5),
   with stress and pitch contour applied to the energy and pitch
   fields of each frame.
3. **Frames to bytes:** bit-pack and stream with Speak External (3.2).

**Recommended [DECIDE]:** one shared phoneme alphabet for all three
cards (ARPAbet-style symbols), with a mapping table for each chip:
- SP0256-AL2: phoneme to allophone codes;
- SC-01: phoneme to phoneme code + inflection;
- TMS5220: phoneme to LPC frames.

Then one rules engine and one `SAY.COM` front end serve all three
cards.

**Period models (reference only, nothing copied):**
- **ECHO** (Echo ][, TMS5200/5220): TEXTALKER has "close to four
  hundred rules" (over 96% of the 1000 most common words). SPEAKEASY is
  a phoneme layer: one ASCII character per phoneme, stress digits 0-3
  after vowels, pitch levels 1-9, falling/flat/rising contours (`<`, `=`,
  `>`), and pauses `,1`-`,9`. Punctuation sets the final pitch. That is
  a proven design for this chip, so our phoneme layer follows its
  shape.
- **TTS** (TI-99/4A, 1982): allophones, inflection codes and "speech
  contouring algorithms" (its Appendix D), split into XLAT (text to
  allophones) and SPEAK (allophones to LPC).
- Both are copyrighted (TI 1982; Street Electronics). Their software and
  databases are **not to be used**. Only the ideas carry over.

---

## 5. The LPC phoneme set (decided: our own)

### 5.1 What an entry holds

Per phoneme (about 40-45 English phonemes, plus pause lengths):

| Field | Meaning |
|---|---|
| Voicing | Voiced, unvoiced, or mixed (a voiced and an unvoiced segment) |
| K1-K10 targets | One coded set for steady sounds. 2-4 sets in time order for diphthongs, glides and stops (closure, burst, aspiration) |
| Durations | Base length in frames for each segment. Stress scales it |
| Energy | Base energy code for each segment. Stress and volume adjust it |
| Pitch rule | Whether the contour applies (voiced) or pitch = 0 (unvoiced) |

The host makes each frame from the entry. Repeat frames (11 bits) are
used where the vocal tract holds steady, so the data rate stays near
DM's 1200 bits/s. The pitch for each frame comes from the contour, as
SPEAKEASY did.

Joins between phonemes: the chip itself interpolates parameters 8 times
per frame. Setting the first frame of each phoneme to its own target
gives a natural 25 ms glide from the last one, which is much of what
makes joined LPC phonemes sound smooth.

### 5.2 Where the data comes from **[DECIDE]**

All three routes give data we own:

1. **Recorded and encoded (recommended):** record a speaker saying each
   phoneme in a carrier word, cut out the steady part, and encode it with
   **python_wizard** (MIT, `-T tms5220`). The tool is MIT, and the voice
   and the output are ours.
   - Whose voice? Neil's, or a volunteer's, or a public-domain speech
     corpus [DECIDE].
   - python_wizard needs Python 2.7 and SciPy. It runs at build time
     only, not in the shipped product.
2. **Computed from formants:** published formant frequencies and
   bandwidths for English vowels are scientific facts. They can be turned
   into reflection coefficients (K1-K10) mathematically and quantised to
   the chip's tables. This works well for vowels and less well for
   fricatives and stops.
3. **A mix:** formant-derived vowels, recorded consonants.

Either way the set ships with the product as our own work, under the
project's licence.

### 5.3 Tables to quantise against

The decoded energy, pitch and K tables are in DM's "TMS 5220 Coding
Table" and, as source, in MAME `tms5110r.hxx` (BSD-3). The 5220 and
5220C share them. The encoder picks the nearest code per field.

---

## 6. Emulation design

### 6.1 Process split

The pattern from the other speech cards, with its own instance:

```
 cpmemu.exe (tms5220.c)              speech-player.exe --chip tms5220
 ----------------------              --------------------------------
 OUT base   ---- WRITE frame ------>  MAME tms5220 core (5220 / 5220C)
 IN  base   <--- cached status        + VSM images (user-supplied)
            <--- STATUS frame ------  8 kHz samples -> resample
 IN  base   ==== READ (sync) ======>  -> SDL3 audio stream -> speakers
 (when dirty)<== READ_REPLY =======
```

- **Companion:** the same `speech-player.exe`, a third instance with
  `--chip tms5220` or `--chip tms5220c` **[DECIDE]**. Recommended TCP
  **13756**, the next free port after 13754 (SP0256) and 13755 (Votrax).
- **cpmemu side:** `tms5220.c` holds the two ports, the status cache,
  the interrupt latch and the CNF keys.

### 6.2 Reads: cached when clean, synchronous when dirty

The chip's read value depends on state that only the companion knows:
- whether a write was a command or FIFO data;
- how far the FIFO has drained;
- whether the last command was Read Byte.

The SP0256 and Votrax designs only ever cache. Here a plain cache would
sometimes return the wrong register. So:

- **Clean** (every write acknowledged, no Read Byte pending): **IN base
  returns the cached status at once.** The companion pushes a STATUS
  frame on every change of TS, BL or BE, so the cache follows the chip.
  This is the common case: a program polling while speech plays.
- **Dirty** (a write not yet acknowledged, or a Read Byte pending): **IN
  base does a synchronous READ** round trip. It waits for the
  companion's reply, which carries the exact byte the chip puts on the
  bus.
  - The emulated CPU does not advance while it waits. So to the
    program it looks like READY wait states, which the real chip
    inserts here anyway.
  - A localhost round trip is about 0.1-1 ms of wall time. It happens
    once after each burst of writes.
  - If the companion is gone (timeout of 50 ms [DECIDE]), the read
    returns the cache and the card marks itself disconnected.
- **Writes** are never blocked. cpmemu forwards each byte with a
  sequence number.
  - The real chip holds READY when the FIFO is full, or while a command
    is still running.
  - Instead, the companion keeps an unbounded **pending queue** in front
    of the chip. A byte goes in when the chip would have accepted it.
  - This is the same as the CPU waiting on READY, except the emulated
    CPU doesn't lose the time. That only matters to a program that
    times itself by write stalls [VERIFY that no known program does].

### 6.3 FIFO slack: render-ahead and the underrun window

This follows the Votrax service window (VOTRAX_CARD.md 5.2), applied to
the FIFO:

1. The companion runs the chip **W ms ahead** of the audio being played
   (`TMS5220_WINDOW_MS`, recommended 20). The audio device sets the pace
   (pull model), so nothing drifts.
2. BL is reported in chip time, up to W ms earlier than the sound
   implies. That gives the host extra warning.
3. If the chip is about to take a bit from an **empty FIFO**, the
   companion **holds the chip** at that instant instead of raising BE.
   Audio keeps playing from what was already rendered. If more data
   arrives before the audio catches up, speech continues without a gap.
4. Only when the audio catches up does the companion let the underrun
   happen: BE rises, TS falls and speech stops, exactly as on the chip.

So the host gets the chip's 25 ms plus W. `TMS5220_WINDOW_MS = 0` gives
the strict chip behaviour **[DECIDE]**.

### 6.4 Engine: MAME tms5220.cpp

| Item | From MAME (`src/devices/sound/tms5220.cpp`, `.h`, `tms5110r.hxx`) |
|---|---|
| Licence | `// license:BSD-3-Clause`, copyright Frank Palazzolo, Aaron Giles, Jonathan Gevaryahu, Raphael Nabet, Couriersud, Michael Zapf. `tms5110r.hxx`: BSD-3, Palazzolo, Couriersud, Gevaryahu |
| Parts | `TMS5220`, `TMS5220C`, `TMS5200`, `CD2501E`, `CD2501ECD` |
| ROM | **None.** The coefficient tables are compiled in (`tms5110r.hxx`) |
| Clock | Stream rate = clock / 80 (8 kHz at 640 kHz) |
| FIFO | 16 bytes; BL at 8 bytes or fewer; BE at 0 |
| Status | `(TS << 7) \| (BL << 6) \| (BE << 5)`; the low 5 bits are open bus |
| READY | `/RS` restores after 13 us ("measured on a real chip"); `/WS` after 16 clocks (a TODO). Per-command READY times are **not modelled** |
| INT | Raised on BL rise, BE rise and TS fall; cleared by a status read. 52xx parts only |
| VSM | Through callbacks (M0, M1, address, data bit, ROMCLK). MAME's TMS6100 device plugs in there [VERIFY which file and its licence] |
| Known gaps | `TCycle` ignored; `FAST_START_HACK` starts speech up to one frame early; "perfect interpolation" option off |

The engine is extracted from MAME's device framework, as the SP0256 and
SC-01 cores will be. All three are BSD-3, so `speech-player.exe` stays
permissive.

MAME's `FAST_START_HACK` (speech up to a frame early) is a small timing
difference. It is kept as MAME has it, unless phase 0 finds it audible.

### 6.5 Interrupt

- cpmemu owns the /INT latch. Each STATUS frame carries **event bits**
  (BL rose, BE rose, TS fell since the last frame), so no edge is lost
  between frames.
- The latch is **set** by any event bit. It is **cleared** by any chip
  read on base (cached or synchronous), by a Reset command write, and by
  a hardware clear.
- With `TMS5220_INT` set, the latch drives `cpu_irq()` with the chosen
  RST byte, as the TU-ART card does (`cromemco_tuart_card.c`). That is
  Mode 0 / RST on an 8080 or Z80.
- cpmemu's interrupt paths are not yet covered by tests (ZEXALL covers
  only the instruction set) [VERIFY with a test program in phase 2].

### 6.6 The VSM socket (decided)

- `TMS5220_VSM` names 1-16 image files, each 16 KB (16384 bytes) and
  each with its bank number 0-15. Example: `TMS5220_VSM = cd2325a.vsm@0,
  cd2326a.vsm@1` [VERIFY the TI-99/4A file names and banks against
  MAME's `ti99_speech` set].
- The companion loads them and answers the chip's VSM callbacks.
- If a file is missing or the wrong size, the companion names it and
  exits, following the existing ROM convention (`build\rom\`).
- **Not shipped:** TI's vocabulary ROMs are TI's copyright, as with
  the SC-01 ROMs. The user supplies them.
- **Our own VSM images:** a build tool packs our phrases (python_wizard
  output or phoneme-built) into 16 KB banks with an address table.
  Those ship. This gives a ROM-based voice with no host CPU load, as
  TI intended.
- With no image loaded, card status bit 2 is 0. Speak and Read Byte
  then read all ones from the empty socket, which per MAME soon reaches
  a stop frame (FFh = energy 1111).

### 6.7 Configuration

| Key | Default | Meaning |
|---|---|---|
| `TMS5220` | `off` | Install the card |
| `TMS5220_BASE` | `B8` | First of the two ports (3.1) |
| `TMS5220_MODEL` | `5220` | `5220` or `5220c` **(decided: 5220 default, C selectable)** |
| `TMS5220_CLOCK` | `640000` | OSC rate in Hz (640000 = 8 kHz; 800000 = 10 kHz) |
| `TMS5220_WINDOW_MS` | `20` | Underrun window (6.3); 0 = strict |
| `TMS5220_VSM` | (none) | VSM images with banks (6.6) |
| `TMS5220_INT` | `off` | /INT to the CPU: `off`, or an RST number 0-7 |
| `TMS5220_HOST` / `TMS5220_PORT_TCP` | `127.0.0.1` / `13756` | Where the companion listens |
| `TMS5220_AUTOSTART` | `off` | cpmemu starts the companion (COMPANIONS.md pattern) |

`MON> CARDS` shows `TMS5220 speech` (or `TMS5220C speech`), with
`[player connected]` or `[no player]`, and `VSM: n banks`.

The key prefix `TMS5220` is long. `TI_SPEECH` or `LPC` are shorter
**[DECIDE]**. Whatever is chosen, CNF keys and the card name follow it.

### 6.8 Wire protocol (TCP 13756)

Same framing as the sound and speech cards.

| Code | Dir | Name | Payload | Meaning |
|---|---|---|---|---|
| 0x01 | cpmemu -> player | WRITE | u8 seq, u8 byte | /WS with `byte` |
| 0x02 | cpmemu -> player | READ | u8 seq | /RS: a synchronous read (6.2) |
| 0x03 | cpmemu -> player | PING | none | Connection check |
| 0x04 | cpmemu -> player | CLEAR | none | Hardware clear (/RS + /WS low, 3.1) or a card reset |
| 0x05 | cpmemu -> player | CLOCK | u32 Hz | Clock change |
| 0x06 | cpmemu -> player | PAUSE | u8 on | Freeze or release chip time (7) |
| 0x80 | player -> cpmemu | STATUS | u8 ack_seq, u8 status, u8 events | Status after all writes up to `ack_seq`; events: bit 0 BL rose, bit 1 BE rose, bit 2 TS fell |
| 0x81 | player -> cpmemu | READ_REPLY | u8 seq, u8 byte | The byte the chip drove on the bus |
| 0x82 | player -> cpmemu | PONG | u8 chip | 5 = TMS5220, 6 = TMS5220C (continuing the SP0256 1-2 and SC-01 3-4 IDs) |

---

## 7. Snapshot, pause and reset

- **`MON> SAVE`/`RESTORE`:** the cached status, the interrupt latch and
  the clean/dirty state, as with the other sound cards. The chip's
  internal state is not saved. A restore sends CLEAR, so any speech in
  progress is lost.
- **`MON>` pause:** cpmemu sends PAUSE. The companion freezes chip time
  and fades out the rendered audio, and resumes on release. Without
  this, stopping the CPU would starve the FIFO and abort the speech
  with BE, which is true to the hardware but unhelpful when debugging
  **[DECIDE]**.
- **`MON> RESET`** (S-100 RESET):
  - **5220C:** the card turns RESET into the hardware clear (3.1), so the
    chip restarts cleanly.
  - **5220:** a real board has no way to reset the chip, since there is
    no reset pin and the clear is undefined. The emulated card does
    nothing, and the host software's own start-up (9 x FFh + Reset,
    2.5) clears it. That keeps the period behaviour, and the user is
    responsible **[DECIDE]**.

---

## 8. Period context

- DM is dated June 1981; the TMS5220C came in 1983. A TMS5220 card fits
  an S-100 system of 1981 on, like the SP0256-AL2 card. The SC-01 is a
  year older.
- Period uses:
  - the TI-99/4A Speech Synthesizer (TMS5200, 1981);
  - the Echo ][ for the Apple II (5200, then 5220);
  - Atari arcade games;
  - the BBC Micro speech upgrade.
  This doc found no TMS5220 card for the S-100 bus. An emulated one is
  plausible but new.
- ART (period magazine articles) describes the 5220 as an attached
  processor that needs "minimum control" from the host. That matches
  the polled and interrupt designs here.

---

## 9. Hardware notes (a plausible period board)

Not to be built for now (Neil has no chips). These notes keep the
emulated card honest.

- **Supplies:** +5 V (VSS) from +8 V through a 7805. -5 V (VDD) from the
  S-100 -16 V rail through a 79L05. Ground is VREF.
- **/RS and /WS:** from port decode with sINP/pDBIN and sOUT/pWR.
- **READY and wait states:** the main design problem.
  - READY high means wait, so it is inverted onto S-100 **PRDY** (open
    collector, low = wait).
  - An 8080 samples READY in T2, but pWR comes in T3, too late to start
    a wait from the chip's own READY.
  - So the board needs a wait-state generator: address decode plus
    sOUT/sINP pulls PRDY low in T2, and the chip's READY going low
    releases it.
  - Writes need the data held in a 74LS374 for the 18-26 us READY time.
  - DMC 5.2 shows TI's own fix for CPUs without a ready input: a 74LS646
    registered transceiver between bus and chip.
- **Hardware clear (5220C):** a one-shot (1 ms) pulling /RS and /WS low
  together. It is fired by card control bit 0 or S-100 RESET (POC).
- **/INT:** through a jumper to an S-100 VI line, or to PINT.
- **VSM socket:** a TMS6100 straight onto ADD1-ADD8, M0, M1 and ROMCLK.
  Or an EPROM with a small sequencer emulating the serial protocol: DMC
  3.3 mentions "EPROMs may be used with added hardware".
- **Audio:** the 0-1.5 mA current output into 1.8 kohm, AC-coupled to an
  LM386 and a 3.5 mm jack (DM 8.3).
- **Clock:** an RC with a trimmer, set to 160 kHz on ROMCLK (DM A.1). Or
  a 320 kHz ceramic resonator on a 5220C built with that option.

---

## 10. The three speech cards compared

| | SP0256-AL2 | SC-01 | TMS5220 (this doc) |
|---|---|---|---|
| Year | About 1981 | 1980 | 1981 (5220C 1983) |
| Method | Allophone ROM (LPC inside) | Phoneme ROM + formant filters | Pure LPC decoder, no vocabulary |
| Host writes | 1 byte per allophone | 1 byte per phoneme | A command, or a stream of LPC bytes (about 150 bytes/s) |
| Buffer | One-deep (LRQ) | None (A/R, 500 us) | 16-byte FIFO (BL, 25 ms) |
| Pitch control | None | 2-bit inflection | Full: 6-bit pitch every frame |
| Quality | Fixed robot voice | Fixed robot voice | Can approach recorded speech |
| Supply | +5 V | +7 to +14 V | +5 V and -5 V |
| Speech ROM | Built in | Built in | Optional TMS6100 socket |
| Text-to-speech | Host rules, or the CTS256A | Host rules | Host rules + our LPC phoneme set |
| Emulator core | MAME sp0256 (BSD-3) | MAME votrax (BSD-3) | MAME tms5220 (BSD-3) |
| Emulator ROM | Ships, attributed to Microchip | User-supplied | **None needed**; VSM images optional, user-supplied |
| Real hardware | Neil has chips: board planned | Emulator-only | Emulator-only |
| TCP port | 13754 | 13755 | 13756 |

---

## 11. Open questions for Neil

1. Ports `B8h` (chip) and `B9h` (card status and control) (3.1)?
2. Card control bit 0 for the 5220C hardware clear, ignored on the 5220
   (3.1)?
3. Synchronous reads when dirty, cached when clean (6.2)?
4. Underrun window of 20 ms by default, 0 = strict (6.3)?
5. Pause freezes the chip instead of starving the FIFO (7)?
6. `MON> RESET`: clear the 5220C, do nothing to the 5220 (7)?
7. One shared phoneme alphabet and rules engine across all three speech
   cards (4)?
8. Where the phoneme set comes from: recorded (whose voice?),
   formant-computed, or a mix (5.2)?
9. CNF key prefix: `TMS5220`, `TI_SPEECH` or `LPC` (6.7)?
10. Share `speech-player.exe` as a third instance on TCP 13756 (6.1)?

---

## 12. Phases (when development is approved)

| # | Phase | Output |
|---|---|---|
| 0 | Spike | Extract MAME tms5220 from its framework; play python_wizard output to WAV; settle FIFO and VSM bit order, BE at a normal stop, and the TMS6100 device file and licence |
| 1 | Companion | `--chip tms5220/tms5220c` in speech-player.exe: pending queue, render-ahead, underrun window, VSM loading, TCP 13756 |
| 2 | cpmemu card | tms5220.c: ports, clean/dirty reads, interrupt latch, CNF keys, MON> CARDS; an interrupt test program |
| 3 | Host software | SPEXT/SPVSM routines; an LPC player .COM for files made with python_wizard |
| 4 | Phoneme set | Record or compute the set (5.2); phoneme-to-frames code; hook into the shared rules engine and SAY.COM |
| 5 | Own VSM images | A bank packer for our phrases; a sample vocabulary VSM |
| 6 | Docs + packaging | Reference doc, GUIDE.md port map, a profile |
