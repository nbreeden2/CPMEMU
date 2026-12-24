# SP0256-AL2 Speech Card - Spec and Design (DRAFT)

Status: **draft for review, spec and design only, no code** (2026-12-24).

Decisions still open are marked **[DECIDE]**, each with a
recommendation. Facts not yet confirmed are marked **[VERIFY]**.
Decisions Neil has already made are marked **(decided)**.

Sources are the OCRed General Instrument documents in `SPO-256\`:

| Short name | File |
|---|---|
| DS | `General_Instrument_-_SP0256A-AL2_datasheet_(Radio_Shack_276-1784)_-_Apr1984.pdf` |
| SPEC | `SP-0256_Design_Spec_198111.pdf` (GI document 0380-20, Nov 1981) |
| ISA | `SP-0256_Instruction_Set.pdf` |
| AN | `General_Instrument_-_AN-0505D_-_CTS256A-AL2_Code-to-Speech_Chipset_-_10Dec1986.pdf` |

---

## 1. Goal

An S-100 speech card built around the **General Instrument SP0256-AL2**
"Narrator" allophone synthesizer. It is designed once, for two targets:

1. **Emulated** in cpmemu, with the chip running in a companion program.
2. **Physical**, built from Neil's real SP0256-AL2 IC sets, as part of
   the IMSAI Reproduction Project.

Like the SID card ([SID_CARD.md](SID_CARD.md)), the emulator models
the card, so software written against the emulated card runs on the
physical board.

Two designs are specified for turning text into speech (section 6):

- **Card A: allophones only.** The card holds just the SP0256-AL2. The
  host CPU runs the text-to-speech rules and sends allophone numbers.
- **Card B: code-to-speech.** The card adds the CTS256A-AL2 companion
  chip, so the host sends plain ASCII text.

Card A is a subset of Card B. One board can be built with the CTS256A
socket left empty.

Out of scope: the Votrax SC-01, which gets its own analysis next.

---

## 2. The chip: SP0256-AL2 facts

From DS unless marked otherwise.

### 2.1 What it is

- A single-chip NMOS LSI: an LPC digital filter modelling a vocal tract,
  a **16 Kbit** internal ROM holding both data and the program, a
  microcontroller that sequences it, and a pulse-width-modulated (PWM)
  digital output. DS calls it a "16K ROM"; AN calls it a "16-Kbit ROM".
- AN describes the filter as "a 10 or 12 pole second-order cascaded LPC
  filter".
- Output equivalent to a flat 0-5 kHz response, 42 dB dynamic range,
  about 35 dB signal-to-noise.
- The AL2 pattern holds **59 allophones and 5 pauses at addresses 0-63**,
  so only A1-A6 are used. A7 and A8 are tied low.

### 2.2 Pinout (28-pin DIP)

| Pin | Name | Function |
|---|---|---|
| 1 | VSS | Ground |
| 2 | RESET | Logic 0 resets the VDD-powered part. Return to 1 for normal running. |
| 3 | ROM DISABLE | For an external serial speech ROM; logic 1 disables it |
| 4, 5, 6 | C1, C2, C3 | Control lines for an external serial speech ROM (SPR016) |
| 7 | VDD | Supply for everything except the interface logic |
| 8 | SBY | STANDBY output: 1 = idle (VDD may be powered down); goes 0 when an address is loaded |
| 9 | LRQ | LOAD REQUEST output: **1 = input buffer full, 0 = may load** |
| 10, 11 | A8, A7 | Address bits 8 and 7 (tie low for the AL2) |
| 12 | SER OUT | Serial address to an external speech ROM |
| 13-18 | A6, A5, A4, A3, A2, A1 | Address bits |
| 19 | SE | STROBE ENABLE: 1 = ALD mode (normal); 0 = latch on any address line rising |
| 20 | ALD | ADDRESS LOAD: a negative pulse loads A1-A8; the falling edge sets LRQ high |
| 21 | SER IN | Serial data from an external speech ROM |
| 22 | TEST | Ground for normal running |
| 23 | VD1 | Supply for the interface logic and controller |
| 24 | DIGITAL OUT | PWM speech output, to a 5 kHz low-pass filter and amplifier |
| 25 | SBY RESET | Logic 0 resets the interface logic and address latches |
| 26 | ROM CLOCK | 1.56 MHz clock out for an external serial ROM |
| 27 | OSC1 | Crystal in (3.12 MHz) |
| 28 | OSC2 | Crystal out |

### 2.3 Electrical

| Item | Value |
|---|---|
| Crystal | 3.120 MHz (external drive: 48-52% duty) |
| VDD, VD1 | 4.6-7.0 V |
| IDD | 90 mA max; ID1 21 mA max (at 7.0 V, 25 C) |
| Inputs (A1-A8, ALD, SE, ...) | VIL 0.6 V max, VIH 2.4 V min: TTL-compatible |
| RESET, SBY RESET | VIH **3.6 V** min: higher than TTL, needs a pull-up or CMOS driver |
| Outputs (SBY, LRQ, ...) | 2 LS-TTL loads |
| Temperature | 0-70 C |

### 2.4 Timing (ALD mode, SE = 1)

| Symbol | Item | Value |
|---|---|---|
| tpw1 | ALD low pulse width | 200-1100 ns |
| ts1 | A1-A8 set-up to ALD | 0 ns min |
| th1 | A1-A8 hold after ALD | 160 ns min |
| tpd1 | ALD to LRQ | 300 ns max |
| tpd2 | ALD to SBY | 300 ns max |
| tpw3, tpw4 | RESET, SBY RESET low pulse | 100 us min |

DS also gives a second set for a long ALD pulse (over 1100 ns), with a
1120 ns hold time. The S-100 design uses the short pulse. AN gives a
power-on reset requirement for the two-chip set of **500 us** low.

### 2.5 Handshake behaviour

- **One-deep input buffer.** Loading an address fills the buffer, and
  LRQ goes high. When the controller takes the address to start
  speaking it, the buffer empties and LRQ goes low. The host can then
  load the *next* allophone while the current one is still sounding.
  That is what makes joined-up speech possible.
- **SBY** goes low when an address is loaded. It stays low until all the
  code for that address has run and no new address is waiting, then
  goes high.
- DS: "Either interface pin can be used when concatenating allophones."
  Using LRQ gives seamless speech. Using SBY puts a small gap between
  allophones, but DS says "it would be acceptable".
- **Every utterance must end with a pause** (PA1-PA5), "in order to make
  the chip stop talking the last allophone" (DS).

**LRQ polarity conflict.** The 1981 design spec (SPEC p. 29) describes
LRQ the other way round: low while the buffer is full, and a rising
ALD edge. The 1984 production datasheet (DS) says LRQ is 1 when full,
and that ALD's *falling* edge sets it high. This design follows DS.
**[VERIFY]** on one of Neil's real chips before the board is laid out.

### 2.6 Allophone table (DS Table 6)

| Dec | Oct | Allophone | Example | ms | | Dec | Oct | Allophone | Example | ms |
|---|---|---|---|---|---|---|---|---|---|---|
| 0 | 000 | PA1 | pause | 10 | | 32 | 040 | AW | Out | 370 |
| 1 | 001 | PA2 | pause | 30 | | 33 | 041 | DD2 | Do | 160 |
| 2 | 002 | PA3 | pause | 50 | | 34 | 042 | GG3 | Wig | 140 |
| 3 | 003 | PA4 | pause | 100 | | 35 | 043 | VV | Vest | 190 |
| 4 | 004 | PA5 | pause | 200 | | 36 | 044 | GG1 | Got | 80 |
| 5 | 005 | OY | Boy | 420 | | 37 | 045 | SH | Ship | 160 |
| 6 | 006 | AY | Sky | 260 | | 38 | 046 | ZH | Azure | 190 |
| 7 | 007 | EH | End | 70 | | 39 | 047 | RR2 | Brain | 120 |
| 8 | 010 | KK3 | Comb | 120 | | 40 | 050 | FF | Food | 150 |
| 9 | 011 | PP | Pow | 210 | | 41 | 051 | KK2 | Sky | 190 |
| 10 | 012 | JH | Dodge | 140 | | 42 | 052 | KK1 | Can't | 160 |
| 11 | 013 | NN1 | Thin | 140 | | 43 | 053 | ZZ | Zoo | 210 |
| 12 | 014 | IH | Sit | 70 | | 44 | 054 | NG | Anchor | 220 |
| 13 | 015 | TT2 | To | 140 | | 45 | 055 | LL | Lake | 110 |
| 14 | 016 | RR1 | Rural | 170 | | 46 | 056 | WW | Wool | 180 |
| 15 | 017 | AX | Succeed | 70 | | 47 | 057 | XR | Repair | 360 |
| 16 | 020 | MM | Milk | 180 | | 48 | 060 | WH | Whig | 200 |
| 17 | 021 | TT1 | Part | 100 | | 49 | 061 | YY1 | Yes | 130 |
| 18 | 022 | DH1 | They | 290 | | 50 | 062 | CH | Church | 190 |
| 19 | 023 | IY | See | 250 | | 51 | 063 | ER1 | Fir | 160 |
| 20 | 024 | EY | Beige | 280 | | 52 | 064 | ER2 | Fir | 300 |
| 21 | 025 | DD1 | Could | 70 | | 53 | 065 | OW | Beau | 240 |
| 22 | 026 | UW1 | To | 100 | | 54 | 066 | DH2 | They | 240 |
| 23 | 027 | AO | Aught | 100 | | 55 | 067 | SS | Vest | 90 |
| 24 | 030 | AA | Hot | 100 | | 56 | 070 | NN2 | No | 190 |
| 25 | 031 | YY2 | Yes | 180 | | 57 | 071 | HH2 | Hoe | 180 |
| 26 | 032 | AE | Hat | 120 | | 58 | 072 | OR | Store | 330 |
| 27 | 033 | HH1 | He | 130 | | 59 | 073 | AR | Alarm | 290 |
| 28 | 034 | BB1 | Business | 80 | | 60 | 074 | YR | Clear | 350 |
| 29 | 035 | TH | Thin | 180 | | 61 | 075 | GG2 | Guest | 40 |
| 30 | 036 | UH | Book | 100 | | 62 | 076 | EL | Saddle | 190 |
| 31 | 037 | UW2 | Food | 260 | | 63 | 077 | BB2 | Business | 50 |

This is the decimal addendum page of DS. Its values agree with the
octal table, where the OCR was readable. DS also gives worked examples
(numbers, days, months, letters, a dictionary of words). For example,
"TWO" = TT2 UW2 PA1, and "computer" = KK1 AX MM PP YY1 UW1 TT2 ER1.

DS guidance worth keeping in the host software:
- PP, TT and KK want 50-80 ms of silence before them; BB, DD and GG
  want 10-30 ms.
- Leave 30-50 ms between words and 100-200 ms between clauses.
- The short vowels IH, EH, AE, AX, AA and UH can be doubled for
  stressed syllables. SS, TH and FF can be doubled in initial position.

---

## 3. The card (both designs)

### 3.1 Host interface

Two I/O ports. The base is a **[DECIDE]**. Recommended default is
**`B4h`**, next to the sound card (`B0h`) and its MIDI UART
(`B2h`/`B3h`). Jumper-selectable on the board.

| Port | Dir | Card A (allophones) | Card B (CTS256A) |
|---|---|---|---|
| base+0 | OUT | Allophone: bits 0-5 to A1-A6; the write pulses ALD. Bits 6-7 ignored (A7/A8 tied low) | ASCII character to the CTS256A parallel latch |
| base+0 | IN | Status (below) | Status (below) |
| base+1 | OUT | Card control: bit 0 = 1 pulses chip reset [DECIDE 7.4] | Same |

Status byte at `IN base+0`:

| Bit | Name | Meaning |
|---|---|---|
| 0 | LRQ | 1 = input buffer full, wait; 0 = ready for the next allophone (same sense as the pin) |
| 1 | SBY | 1 = idle (finished talking); 0 = talking |
| 2 | BUSY | Card B only: 1 = CTS256A input buffer is 87.5% full or more (pin 3 inverted, so 1 = busy); 0 on Card A |
| 6 | CTS | 1 = a CTS256A is fitted (jumper or presence detect) |
| 7 | (0) | Reads 0, so a missing card (which reads FFh) can be told apart |

A program finds out which card it has from bit 6. Tying bit 7 low is a
cheap way to detect that the card is present.

### 3.2 Writing one allophone (Card A, 8080)

```
; Speak allophone A (0..63). Waits for LRQ low first. Trashes A.
SPEAK:  PUSH PSW
SPKW:   IN   SPCH_BASE
        RRC                     ; LRQ -> carry
        JC   SPKW               ; buffer full: wait
        POP  PSW
        ANI  3FH
        OUT  SPCH_BASE          ; data on A1-A6, write strobe = ALD
        RET
```

The board's write strobe from the S-100 port decode becomes the ALD
pulse. It must be held between 200 and 1100 ns (2.4). At 2 MHz an
IMSAI write strobe is about 500 ns, which fits. At 4 MHz and faster
the decode should create its own pulse, for example with a 74LS123
or a counted clock **[VERIFY]**.

Polling is all that is needed. LRQ could also drive an S-100 vectored
interrupt line through a jumper, as an option.

### 3.3 Audio path (board)

DIGITAL OUT is a 7-bit PWM signal whose noise sits at 10 kHz and above
(SPEC). The board needs:
1. a **5 kHz low-pass filter**: DS's typical application shows a
   multi-stage RC filter **[VERIFY component values from the DS
   schematic image; the OCR lost them]**;
2. an amplifier (DS shows a small transistor stage; the rehsd build
   uses an LM386), a volume trimmer, and a 3.5 mm jack on the bracket,
   plus an optional internal speaker header.

### 3.4 Power

- The SP0256 runs from 5 V (4.6-7.0 V), so no +12 V is needed. A 7805
  from the S-100 +8 V rail covers it: IDD 90 mA + ID1 21 mA, plus the
  CTS256A, RAM and logic.
- A standby power-down of VDD while SBY is high (DS) is not worth it on
  an S-100 card. VDD stays on.

---

## 4. Card A: allophones only

```
 S-100                 +--------------------+
 OUT base+0 --D0-D5--->| 74LS374 / direct   |--A1-A6--> SP0256-AL2 --DIGITAL OUT--> 5 kHz LPF --> amp --> jack
            --strobe-->| ALD pulse shaper   |--ALD---->   (3.12 MHz XTAL)
 IN  base+0 <--------- | 74LS244 status buf |<--LRQ, SBY--
 OUT base+1 ---------->| reset logic        |--RESET, SBY RESET (3.6 V high)-->
```

- Since ts1 = 0 ns and th1 = 160 ns, the data bus can drive A1-A6
  directly if the ALD pulse ends at least 160 ns before the S-100 data
  goes away. A 74LS374 latch removes that worry and costs one chip.
  Recommended: latch it.
- Parts: SP0256-AL2, 3.12 MHz crystal and two 22 pF capacitors (DS),
  port decode (comparator + jumpers), the latch, a 74LS244 status
  buffer, the ALD pulse shaper, reset, the filter and amplifier.

### 4.1 Text-to-speech on the host CPU

With Card A, a CP/M program turns text into allophones:

- **Hand-coded phrases:** a table of allophone strings, as in DS Table 1.
  This is the smallest option and enough for games and prompts.
- **A rule-based translator:** letter-to-sound rules applied to
  English text, producing allophone numbers. The classic rule set is
  the US Naval Research Laboratory's 1976 letter-to-sound rules
  (Elovitz et al., NRL Report 7948). As a US Government work, the rules
  are generally treated as public domain. That does **not** extend to
  later implementations or third-party versions of them, which have
  their own copyright terms. So we write our own implementation from
  the report itself, and check the terms of any other code before
  using it. The rules are written in IPA-like
  phonemes, so they need a mapping table from NRL phonemes to AL2
  allophones. That table is our own work.
- Deliverable (later): `SAY.COM`, a CP/M program. `SAY HELLO WORLD`
  speaks the command tail; `SAY /F file` speaks a text file. Plus a
  linkable `.REL` library for M80/L80 programs.

AN says the CTS256A also uses letter-to-sound rules, with "main, right,
and left context matches". That is the NRL style, so the two designs
should sound alike.

---

## 5. Card B: adding the CTS256A-AL2

### 5.1 What the CTS256A-AL2 is (AN)

- A **GI PIC7041, a licensed second source of the TI TMS7041**, with
  its on-chip ROM masked with GI's code-to-speech program. So a
  TMS7000-family CPU *is* on the card, but it is inside the CTS256A
  package. Neil never needed a separate TMS7000 because the CTS256A is
  one.
- It takes ASCII text, applies letter-to-sound rules, and drives the
  SP0256-AL2's address lines and ALD itself. AN gives the default ALD
  decode as **2000H** in the CTS256A's own address space (2000H to
  203FH are reserved for the SP0256).
- On power-up it speaks **"O.K."**.

### 5.2 CTS256A options (AN Table 1)

| Pins | Selects |
|---|---|
| 6, 7, 8 | 000 = parallel input; otherwise the serial baud rate: 001 = 50, 010 = 110, 011 = 300, 100 = 1200, 101 = 2400, 110 = 4800, 111 = 9600 |
| 9 | 0 = default UART format (7 bits, 2 stop bits, no parity); 1 = read the format from a 74LS373 at 1000H |
| 10 | 0 = internal RAM buffers (20-byte input, 26-byte output); 1 = external 2 KB RAM (1792-byte input, 256-byte output; e.g. TMS4016-25, 250 ns or faster) |
| 11 | 0 = speak only after a carriage return; 1 = speak after any delimiter (space, punctuation, CR) |
| 3 (out) | BUSY, active low: low when the input buffer is 87.5% full or more; high again at 50% empty |
| 16 (in) | UART receive, TTL level |
| 12 (in) | Parallel data strobe (Interrupt 3), latched by a 74LS374 at 200H |
| 14 | Reset (shared RC with SP0256 pins 2 and 25, 500 us low) |

Control characters: **ESC (1Bh)** empties both buffers and stops speech
at once. **Backspace (08h)** removes the last character entered.

Optional EPROMs (AN): an **exception-word EPROM** (pronunciations for
names, acronyms and technical words) and a **user EPROM** (TMS7000
code that can call the speech routines). Either sits on a 4K boundary
between 1000H and E000H and starts with the signature `80 48 28 58 85`.
AN advises: "General Instrument suggests that the private user does
not implement these features". Leave a socket, but no firmware for v1.

### 5.3 Known CTS256A fault (AN revision D, p. 1)

GI admits that BUSY covers **only the input buffer**. The output buffer
(allophone strings) can overflow first, because one character can turn
into several allophones. Numbers are the worst case. When that happens,
characters are lost, "and in some cases even the entire system gets
lost and has to be reset". GI's own advice:
- use the external RAM buffer and any-delimiter mode;
- send no faster than 110 baud (or the same character rate in parallel);
- ignore BUSY, keep a file under about 4000 characters, and send ESC
  between files.

The emulator must reproduce this faithfully, not fix it. Real users
were responsible for pacing their text.

### 5.4 Card B wiring (recommended)

- **Parallel input** (pins 6-8 = 000) from host port base+0, through
  the 74LS374 latch and strobe on pin 12. Recommended over serial
  because it needs no UART or baud jumpers, and the host can pace
  itself by watching BUSY.
- **External 2 KB RAM** (pin 10 = 1), as AN recommends. A 6116 is
  fine; it must be 250 ns or faster.
- **Any-delimiter mode** (pin 11 = 1), switch-selectable.
- Jumpers on pins 6-11, so a builder can choose serial input instead,
  fed from a header for an external terminal.
- SP0256 address lines and ALD come from the CTS256A. A jumper block
  lets the host drive the SP0256 directly instead, which is Card A
  behaviour on a Card B board.
- CTS256A crystal: **[VERIFY]**. AN's serial-rate formulas use a
  2.5 MHz internal clock. The crystal value is on the schematic pages,
  which the OCR did not capture.

---

## 6. The two text-to-speech designs compared

| | Card A: host rules | Card B: CTS256A |
|---|---|---|
| Host sends | Allophone numbers 0-63 | ASCII text |
| Rules run on | The S-100 CPU (Z80/8080) | The CTS256A's own TMS7041 |
| Host CPU load | Rules + pacing on LRQ | Pace on BUSY only |
| Parts | Fewer; SP0256 only | + CTS256A, 2 KB RAM, latch |
| Custom words | Change the CP/M program | Exception-word EPROM (hard) |
| Software to write | SAY.COM + rule tables (ours) | None for basic use |
| Emulation | SP0256 only | SP0256 + a TMS7000 core running the CTS256A ROM |
| ROMs needed | SP0256-AL2 | SP0256-AL2 + CTS256A-AL2 (both Microchip copyright) |

Recommendation: specify and build **both on one board** (sections 4 and
5). Do the emulator in two steps: Card A first, then the CTS256A.

---

## 7. Emulation design

### 7.1 Process split (decided: B)

The chip runs in a **separate companion program**, `speech-player.exe`.
cpmemu holds only the card's ports and a small amount of cached state.

```
 cpmemu.exe (speech.c)               speech-player.exe
 ---------------------               -----------------
 OUT base+0  --- ALD frame -------->  SP0256 core (+ CTS256A, Card B)
 IN  base+0  <-- cached status       10 kHz samples -> filter -> resample
             <-- STATUS frame ------  -> SDL3 audio stream -> speakers
```

### 7.2 Answering LRQ and SBY without a round trip

A CP/M program polls the status port in a tight loop. That loop cannot
wait for TCP. The chip's one-deep buffer makes a **conservative cache**
safe:

1. **On OUT base+0**, cpmemu sets its cached **LRQ = 1** (buffer full) and
   **SBY = 0** (talking) at once, then sends the ALD frame. That is
   exactly what the real pins do within 300 ns (tpd1, tpd2).
2. **The companion** feeds the chip. When the chip takes the address
   from the buffer, the companion sends STATUS with LRQ = 0. When the
   chip goes idle, it sends STATUS with SBY = 1.
3. **cpmemu clears LRQ** (or sets SBY) only when that STATUS arrives.

The cache can only be *late* to say "ready", never early. A late
"ready" costs a localhost delay of well under a millisecond. The host
gets LRQ = 0 at the *start* of the current allophone, so it has the
whole allophone (10 ms for PA1, 40 ms or more for the shortest sound)
to send the next one. Speech stays seamless.

Sequence numbers: each ALD frame carries a u8 sequence number, and
each STATUS frame echoes the last one the chip accepted. A STATUS that
predates the latest write cannot clear an LRQ that write just set.

If the companion is not running, the cache says "idle and ready"
(LRQ = 0, SBY = 1), but bit 6 of the status byte stays 0, and writes are
dropped. That matches an unpowered chip closely enough for software.

A program that writes while LRQ = 1 is breaking the datasheet. The
frame goes to the companion anyway, and the chip core does what the
chip does: MAME's core drops the write. That is period-correct: the
user is responsible.

### 7.3 Timing and drift

- The **companion's audio device sets the pace** (pull model, as in
  SID_CARD.md section 8). The chip core runs for exactly as many 10 kHz
  samples as the device asks for. Nothing drifts (the D+7A timer-thread
  lesson).
- **Wall-clock behaviour matches the real card.** Speech runs in real
  time whatever `CPU_SPEED` is set to, just as the real chip would in a
  faster machine. A program that polls LRQ simply waits longer at
  higher speeds.
- `MON>` pause: the companion keeps talking until its queued allophone
  ends. The chip holds at most one queued allophone, so it stops within
  about 0.5 s. Same as the sound card.
- Latency: one audio chunk, about 10 ms.

### 7.4 Wire protocol (TCP **13754**, free in the GUIDE.md port map)

Same framing as the sound card (u16 big-endian length, u8 type, payload).

| Code | Dir | Name | Payload | Meaning |
|---|---|---|---|---|
| 0x01 | cpmemu -> player | ALD | u8 seq, u8 data | Host wrote `data` to base+0 |
| 0x02 | cpmemu -> player | RESET | none | Host reset, or base+1 bit 0 |
| 0x03 | cpmemu -> player | PING | none | Connection check |
| 0x80 | player -> cpmemu | STATUS | u8 seq, u8 status | Chip pin state, same bit layout as the status port |
| 0x82 | player -> cpmemu | PONG | u8 model | 1 = Card A, 2 = Card B (sets status bit 6) |

On Card B the ALD frame carries an ASCII character to the CTS256A, and
the companion reports BUSY in status bit 2. BUSY uses the same
conservative cache as LRQ, but cpmemu cannot predict when BUSY sets,
because that depends on the CTS256A's buffer fill. It therefore passes
BUSY through as last reported. That is safe, because per 5.3 GI says
BUSY is unreliable anyway.

### 7.5 Engines

| Part | Engine | Licence | Where |
|---|---|---|---|
| SP0256 | MAME `sp0256.cpp` (Joe Zbiciak, ported by Tim Lindner), taken out of MAME's device framework | BSD-3-Clause | companion |
| CTS256A CPU | A TMS7000 core: MAME `tms7000` **[VERIFY licence]**, or GmEsoft's CTS256A emulator | GmEsoft is GPL-3; acceptable in the companion | companion |
| Filter | Our own: a 2-pole 5 kHz low-pass on the 10 kHz stream, then resample to 48 kHz | PD | companion |

Notes on the MAME SP0256 core (from its header):
- Clock divider 312: 3.12 MHz gives 10,000 samples a second.
- It expects the ROM bit-flipped (byte-reversed); GmEsoft's README says
  the same of the published dump.
- Not implemented: a repeat count of zero, non-bit-flipped ROMs, and
  the SPB640 buffer's peripheral bus. None of these affect the AL2.

Since the SP0256 core is BSD, it *could* live in cpmemu itself. Neil
chose the companion (B), so it does not. That also keeps any GPL-3
CTS256A code out of cpmemu.

### 7.6 ROMs (copyrighted)

- **SP0256-AL2** internal ROM, and **CTS256A-AL2** masked ROM: both
  Microchip copyright (GmEsoft README: "Microchip, Inc. holds the
  copyrights to the SP0256-AL2 design and ROM Image, and to the
  CTS256A-AL2 ROM Image").
- **SP0256-AL2 ROM (decided):** it is copyrighted, but no copyright
  restrictions apply, so we are free to distribute it **with proper
  attribution to Microchip** (https://www.microchip.com/), which holds
  the copyright. The package ships it as `build\rom\sp0256-al2.bin`,
  with the attribution in `packaging\licenses\` and in the companion's
  startup banner.
- **CTS256A-AL2 ROM:** not covered by the above **[VERIFY its terms
  before shipping it]**. Until then the user supplies
  `build\rom\cts256a-al2.bin`. If it is missing, Card B mode prints a
  clear message and exits, following the existing ROM convention.
  Card A works without it.

### 7.7 Configuration

| Key | Default | Meaning |
|---|---|---|
| `SPEECH` | `off` | Install the card |
| `SPEECH_BASE` | `B4` | Base port; uses base and base+1 |
| `SPEECH_MODEL` | `al2` | `al2` = Card A; `cts256` = Card B |
| `SPEECH_HOST` / `SPEECH_PORT_TCP` | `127.0.0.1` / `13754` | Where the companion listens |
| `SPEECH_AUTOSTART` | `off` | cpmemu starts speech-player.exe (COMPANIONS.md pattern) |
| `SPEECH_CTS_DELIM` | `any` | Card B pin 11: `any` or `cr` |
| `SPEECH_CTS_RAM` | `external` | Card B pin 10: `internal` or `external` |

`MON> CARDS` lists it as `SP0256 speech` with `[player connected]` or
`[no player]`. A `MON> SAY` command is optional: it
would speak allophones from the monitor. With `SAY 27 7 45 15 53 0`,
that is HH1 EH LL AX OW PA1, DS's "hello".

---

## 8. Open questions for Neil

1. Base port `B4h`/`B5h` (3.1)?
2. Status byte layout: LRQ bit 0, SBY bit 1, BUSY bit 2, CTS-fitted bit
   6, bit 7 = 0 (3.1)?
3. Check LRQ polarity on a real chip: datasheet versus design spec
   (2.5)?
4. One board, with the CTS256A socket optional (6)?
5. Card B input: parallel from the host (recommended), with serial as
   a jumper option (5.4)?
6. A reset bit at base+1, or reset only from S-100 RESET (3.1)?
7. CTS256A-AL2 ROM: do the same terms apply as for the AL2 ROM (which
   ships with attribution to Microchip, 7.6)?
8. Host rules for Card A: NRL rules mapped to AL2 allophones, in a
   `SAY.COM` (4.1)?
9. Audio filter: copy the DS circuit once its values are read from the
   schematic image (3.3)?

---

## 9. Phases (when development is approved)

| # | Phase | Output |
|---|---|---|
| 0 | Spikes | Extract MAME sp0256 from its framework; render "hello" to WAV with a user-supplied ROM; check the TMS7000 core licence |
| 1 | Companion, Card A | speech-player.exe: SDL3, pull timing, filter, TCP 13754 |
| 2 | cpmemu card | speech.c: ports, conservative status cache, CNF keys, MON> CARDS, autostart |
| 3 | Host software | SPEAK routine, phrase tables, then SAY.COM with NRL rules |
| 4 | Card B | CTS256A emulation in the companion; ESC/backspace; BUSY; the GI overflow fault kept |
| 5 | Docs + packaging | SPEECH_CARD.md becomes a reference doc; GUIDE.md port map; profile |
| 6 | Board | KiCAD (Neil), with Neil's IC sets |
