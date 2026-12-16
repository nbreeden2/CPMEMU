# CPMEMU Am9511 APU

The Am9511A APU is a period **S-100 floating-point coprocessor
card**. It uses two I/O ports and has an RPN stack: the CPU pushes
operands onto the stack and then tells the chip which operation to
run on them. CPMEMU uses Z80pack's MIT-licensed chip emulation (Fred
Weigel, 2021), copied unchanged into `cpmemu/src/am9511/`, and puts
it on the bus at the usual ports, A2h (data) and A3h (status /
command).

Software written for the Am9511 on real hardware, such as XYBASIC's
APU build and Fred Weigel's Fortran-80 library, runs on it unchanged.

New to the card? Start with the [Quick start](#quick-start). The
numbered sections after it are the reference.

---

## Quick start

1. **Turn the card on in a profile.** Like every card, it is off by
   default:

   ```ini
   APU = on        ; Am9511 at ports A2-A3
   ```

   It needs no other settings and no companion program. The shipped
   **GameNight** profile has it on.

2. **Check it from `MON>`.** No CP/M program is needed:

   ```
   MON> APU
     APU  ports: A2 (data) A3 (status / command)
     status: 00  flags: ----  error: none
   MON> OUTP A3 1A
   port A3 <- 1A
   MON> INP A2
   port A2 -> 02
   MON> INP A2
   port A2 -> C9
   MON> INP A2
   port A2 -> 0F
   MON> INP A2
   port A2 -> DA
   ```

   `1A` is PUPI (push pi). The four bytes `02 C9 0F DA` are pi in
   Am9511 floating-point format: exponent 2, mantissa `C90FDA`. If the
   card is off, `MON> APU` prints
   `APU: not installed (APU = off in config)`.

3. **Run a program that uses it.** These are on the shipped disks:

   - **`SDIMAND.COM`** on `SDI-Mandel.unpacked` (drive D: in
     GameNight) draws the Mandelbrot set on the SDI colour card. Every
     floating-point step runs on the APU, and it also needs the SDI
     and a 48KTP board. GameNight has all three. Run `D:SDIMAND`.
     `SDIMAND.DOC` on that disk explains the options.
   - **`XYCPM95.COM`** on `xybasic.unpacked` is the Am9511 build of
     XYBASIC (`XYCPMFP.COM` is the same BASIC with software floating
     point). [BENCHMARKS.md](BENCHMARKS.md) shows how to mount the disk
     and time the two against each other.

---

## Contents

1. [Configuration](#1-configuration)
2. [Port map](#2-port-map)
3. [Operations](#3-operations)
4. [Status register](#4-status-register)
5. [MON> APU](#5-mon-apu)
6. [Limits of the emulation](#6-limits-of-the-emulation)
7. [Developer tests](#7-developer-tests)
8. [References](#8-references)

---

## 1. Configuration

The only key is `APU = on|off` (default **off**). It also accepts
`yes/no`, `true/false` and `1/0`. When the card is off, ports A2/A3
are empty, and a read returns `FF`, as on a real bus with no card
there.

The ports are fixed at A2/A3, the Z80pack IMSAI convention. They
can't be moved. `MON> CARDS` lists the card as
`Am9511 APU    ports: A2-A3`.

---

## 2. Port map

| Port | Direction | Meaning |
|------|-----------|---------|
| A2h  | OUT       | Push one byte onto the chip's data stack. |
| A2h  | IN        | Pop one byte from the chip's data stack. |
| A3h  | OUT       | Command: opcode in bits 0-4, format bits in bits 5-7. |
| A3h  | IN        | Status register (see [§4](#4-status-register)). |

The stack is 16 bytes deep. A 32-bit float takes 4 bytes, so the
stack holds up to four floats (or eight 16-bit integers). Push
operands low byte first. A result pops off high byte first, so the
exponent byte of a float comes out first (as with pi in the Quick
start). For example, push `05 00` (16-bit 5) and send `7D` (FLTS
with the 16-bit format bits). Four pops then give `03 A0 00 00`,
which is 5.0.

---

## 3. Operations

The command byte's low 5 bits are the opcode. The upper bits pick
the operand type:

- **`AM_SINGLE` (0x60)**: 16-bit integer
- **`AM_DOUBLE` (0x20)**: 32-bit integer
- **`AM_FLOAT`  (0x00)**: 32-bit Am9511 float
- **`AM_SR`     (0x80)**: ask for a service request when done
  (ignored here; see [§6](#6-limits-of-the-emulation))

| Opcode | Name | Operation |
|--------|------|-----------|
| 00 | `NOP`  | no operation |
| 01 | `SQRT` | square root |
| 02 | `SIN`  | sine |
| 03 | `COS`  | cosine |
| 04 | `TAN`  | tangent |
| 05 | `ASIN` | inverse sine |
| 06 | `ACOS` | inverse cosine |
| 07 | `ATAN` | inverse tangent |
| 08 | `LOG`  | common logarithm (base 10) |
| 09 | `LN`   | natural logarithm |
| 0A | `EXP`  | e^x |
| 0B | `PWR`  | NOS ^ TOS |
| 0C | `ADD`  | integer add |
| 0D | `SUB`  | integer subtract (NOS - TOS) |
| 0E | `MUL`  | integer multiply, lower half |
| 0F | `DIV`  | integer divide (NOS / TOS) |
| 10 | `FADD` | float add |
| 11 | `FSUB` | float subtract |
| 12 | `FMUL` | float multiply |
| 13 | `FDIV` | float divide |
| 14 | `CHS`  | integer change sign |
| 15 | `CHSF` | float change sign |
| 16 | `MUU`  | integer multiply, upper half |
| 17 | `PTO`  | push a copy of TOS |
| 18 | `POP`  | pop |
| 19 | `XCH`  | exchange TOS and NOS |
| 1A | `PUPI` | push pi |
| 1C | `FLTD` | 32-bit integer to float |
| 1D | `FLTS` | 16-bit integer to float |
| 1E | `FIXD` | float to 32-bit integer |
| 1F | `FIXS` | float to 16-bit integer |

For the integer operations, combine the opcode with `AM_SINGLE` or
`AM_DOUBLE` (for example `6C` = 16-bit ADD). The constants are
defined as `AM_<NAME>` in `cpmemu/src/am9511/am9511.h`.

---

## 4. Status register

`IN A3` returns the status. The chip updates it after every
operation.

```
 bit 7: BUSY        chip is executing (always 0 in cpmemu - see section 6)
 bit 6: SIGN        top of stack is negative
 bit 5: ZERO        top of stack is zero
 bits 4..1: ERROR   error code (see below)
 bit 0: CARRY       carry/borrow from the MSB of the last integer op
```

Error codes (status AND `1E`):

| Hex  | Meaning |
|------|---------|
| 00 | no error |
| 10 | divide by zero |
| 08 | square root or log of a negative number |
| 18 | argument too large (ASIN, ACOS, EXP) |
| 04 | underflow |
| 02 | overflow |

---

## 5. MON> APU

`MON> APU` reads the status byte and decodes it:

```
MON> APU
  APU  ports: A2 (data) A3 (status / command)
  status: 00  flags: ----  error: none
```

The four flag letters are `B` (busy), `S` (sign), `Z` (zero) and `C`
(carry); `-` means the bit is clear. See also the `APU` entry in
[MONITOR.md](MONITOR.md). The stack contents and the last opcode are
not shown.

---

## 6. Limits of the emulation

- **No execution time.** Every operation finishes the moment it is
  issued, so BUSY is always 0 when the CPU reads it. A real chip
  takes microseconds to milliseconds per operation. A program that
  polls BUSY sees it clear on the first read, so APU-heavy programs
  run faster than they would on real hardware.
- **Not bit-exact in every corner case.** The chip core does its
  math in host `double` and converts at the edges (`floatcnv.c`).
  Upstream calls it "feature complete, beta". It runs MBASIC, XYBASIC
  and the Z80pack test suite, but it has not been checked bit for bit
  against a real chip for every operand.
- **No interrupt.** The end-of-execution / service-request signal is
  never put on the emulated bus.
- **No DMA.** All data goes through the CPU.

---

## 7. Developer tests

**Fortran-80 test suite. This is a developer test: it needs the
`hd-APU-Test` disk, which is not in the package.** The disk holds
Fred Weigel's APU library and its tests. Boot CP/M with `APU = on`,
put that disk on a drive with `MON> FIF MOUNT`, and run `TESTAPU` (uses
the chip) and `TESTNAPU` (software floating point). The two outputs
should agree except for small last-digit differences.

**Speed regression.** [BENCHMARKS.md](BENCHMARKS.md) times the XYBASIC
Mandelbrot program with and without the APU, using the shipped
`xybasic.unpacked` disk. The expected result is a 22% speedup at 2 and
4 MHz, with identical output.

---

## 8. References

- **Z80pack** (`iodevices/apu/`): the source of the chip emulation.
  https://www.autometer.de/unix4fun/z80pack/
- **Am9511A datasheet**: Advanced Micro Devices, *Am9511A Arithmetic
  Processing Unit*, 1981. The reference for the port behaviour and
  the floating-point format.
- **CPMEMU source**:
  - `cpmemu/src/am9511/`: chip core (copied unchanged from Z80pack)
  - `cpmemu/src/am9511_card.c` / `.h`: the S-100 card wrapper
  - `cpmemu/src/monitor.c`: `MON> APU`
