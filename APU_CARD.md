# CPMEMU Am9511 APU — Design Specification

*Status: shipped 2026-05-22. Phases 1-5 complete (commits
c805736, 3b8fd90, 79b9277, 101cea9). Phase 4 bring-up validated
against Fred Weigel's `TESTAPU.COM` / `TESTNAPU.COM` Fortran-80
test suite; XYBASIC mandelbrot benchmark in `BENCHMARKS.md`
demonstrates 22% speedup over software floating point at both
2 MHz and 4 MHz, with pixel-identical output.*

The Am9511A APU is a period-correct **S-100 floating-point
coprocessor card**, claiming two I/O ports and exposing an
RPN stack the CPU can push operands onto and command to operate
on them. CPMEMU's implementation wraps Z80pack's MIT-licensed
chip emulation (Fred Weigel, 2021) — vendored verbatim into
`cpmemu/src/am9511/` — and presents it as an S-100 card on the
conventional ports A2h (data) / A3h (status / command).

Software that targeted the Am9511 on real hardware (XYBASIC's
APU path, Fred Weigel's Fortran-80 library, Microsoft FORTRAN-80
with a hand-written math override, BDS C's APU support) runs
unmodified.

---

## Contents

1. [Goals](#1-goals)
2. [Non-goals](#2-non-goals)
3. [Architecture](#3-architecture)
4. [Port map](#4-port-map)
5. [Operations](#5-operations)
6. [Status register](#6-status-register)
7. [Configuration](#7-configuration)
8. [Introspection](#8-introspection)
9. [Test recipe](#9-test-recipe)
10. [References](#10-references)

---

## 1. Goals

- **Behavior-compatible with the real Am9511A** at the bus
  level. Any period CP/M software that talks to the chip on
  ports A2/A3 should run unchanged.
- **Behavior-compatible with Z80pack's imsaisim** at the chip
  level, since we vendor its emulation. Software that runs on
  Z80pack-with-APU should run on cpmemu-with-APU and produce
  the same numerical results.
- **No CP/M-side driver work.** Drop `APU = on` into a profile
  (default since 79b9277) and the card is on the bus.
- **Self-contained vendoring.** Upstream code lives untouched
  in `cpmemu/src/am9511/`. Future re-syncs from Z80pack are
  `cp -r` operations, no local patches to reapply.

## 2. Non-goals

- **Not cycle-accurate.** The chip completes operations
  synchronously from the CPU's perspective — there's no delay
  between issuing a command and the result being available.
  The BUSY status bit is therefore always 0 by the time the
  CPU reads it. Real hardware took microseconds to milliseconds
  per operation; software that polls BUSY in a tight loop sees
  it cleared on the first poll. No software in our corpus
  notices.
- **Not bit-exact with the real Am9511A in all corner cases.**
  The chip core uses host-native `double` for the actual math
  and converts on the boundary via `floatcnv.c`. Upstream's
  README labels this "feature complete, beta" — validated
  enough to run MBASIC and the bundled Z80pack test suite, but
  not bit-by-bit verified across every operand combination
  against a physical chip.
- **No interrupt line.** The Am9511's End-Of-Execution signal
  (SR bit in status, optionally wired to an S-100 INT line)
  is informational only here; it's never asserted on the
  emulated bus. No corpus software relies on it.
- **No DMA.** Real Am9511 systems sometimes wired the chip's
  data port through a DMA controller for bulk transfers. We
  always go through the CPU.

---

## 3. Architecture

```
   CP/M program (BASIC / Fortran / hand-coded asm)
                │ OUT A2, A3 / IN A2, A3
                ▼
   ┌────────────────────────────────┐
   │  am9511_card.c                 │   our 100-LOC wrapper
   │  - g_chip handle               │
   │  - port dispatch               │
   │  - am9511_card_status() for    │
   │    MON> APU introspection      │
   └────────┬───────────────────────┘
            │ am_push / am_pop / am_status / am_command
            ▼
   ┌────────────────────────────────┐
   │  cpmemu/src/am9511/            │   vendored from Z80pack
   │  - am9511.c    chip core       │   (MIT, Fred Weigel 2021)
   │  - floatcnv.c  Am9511↔IEEE FP  │
   │  - ova.c       int overflow    │
   └────────────────────────────────┘
```

The wrapper owns the chip context handle (`void *g_chip` returned
by `am_create`), routes the two I/O ports to the appropriate
chip API call, and forwards system RESET to `am_reset`. That's
the whole card. No state of our own beyond the handle and an
installed-flag for MON> APU.

---

## 4. Port map

| Port | Direction | Meaning |
|------|-----------|---------|
| A2h  | OUT       | push one byte onto the chip's data stack (`am_push`) |
| A2h  | IN        | pop one byte from the chip's data stack (`am_pop`) |
| A3h  | OUT       | command latch: opcode in bits 0-4, format flags in bits 5-7 (`am_command`) |
| A3h  | IN        | status register (`am_status`) — see §6 |

The chip's stack is 16 bytes deep. A 32-bit float occupies 4
bytes, so the stack holds up to four floats (or eight 16-bit
integers, etc.). Operands are pushed MSB-first.

---

## 5. Operations

The opcode field (low 5 bits of the command byte) selects the
operation. Format flags in the upper bits select operand width
and type:

- **`AM_SINGLE` (0x60)** — 16-bit integer
- **`AM_DOUBLE` (0x20)** — 32-bit integer  
- **`AM_FLOAT`  (0x00)** — 32-bit Am9511 float
- **`AM_SR`     (0x80)** — request service-on-completion (ignored
  by our emulation; see §2 non-goals)

The instruction set the chip implements (see
`cpmemu/src/am9511/am9511.h` for the full enum):

| Group | Ops |
|-------|-----|
| Integer arithmetic | `ADD`, `SUB`, `MUL`, `MUU` (mul upper), `DIV` |
| Floating arithmetic | `FADD`, `FSUB`, `FMUL`, `FDIV` |
| Transcendentals | `SQRT`, `SIN`, `COS`, `TAN`, `ASIN`, `ACOS`, `ATAN`, `LOG`, `LN`, `EXP`, `PWR` |
| Sign | `CHS` (int), `CHSF` (float) |
| Stack | `PTO` (push TOS copy), `POP`, `XCH`, `PUPI` (push π) |
| Conversion | `FLTD` (32→float), `FLTS` (16→float), `FIXD` (float→32), `FIXS` (float→16) |
| Misc | `NOP` |

The encoded constants live in `am9511.h` as `AM_<NAME>` defines.

---

## 6. Status register

Returned by `IN A3` (`am_status`). All bits are LIVE — the
chip updates them after each operation. Real Am9511 timing
would have BUSY high during execution; in our emulation BUSY
is always 0 by the time the CPU reads it (operations complete
synchronously — see §2).

```
 bit 7: BUSY        chip is executing (always 0 in cpmemu)
 bit 6: SIGN        top of stack is negative
 bit 5: ZERO        top of stack is zero
 bits 4..1: ERROR   four-bit error code (see below)
 bit 0: CARRY       carry/borrow from MSB of last integer op
```

Error codes (after masking with `AM_ERR_MASK` = 0x1E):

| Hex  | Name | Meaning |
|------|------|---------|
| 0x00 | NONE | last operation succeeded |
| 0x10 | DIV0 | divide by zero |
| 0x08 | NEG  | sqrt or log of negative |
| 0x18 | ARG  | argument too large (ASIN/ACOS/EXP) |
| 0x04 | UND  | underflow |
| 0x02 | OVF  | overflow |

`MON> APU` decodes both the flag bits and the error code; see
[MONITOR.md §6.9](MONITOR.md).

---

## 7. Configuration

CNF key `APU = on/off` (default **on**) gates the card's
registration. When off, ports A2/A3 stay unmapped and the bus
pull-up 0xFF answers (same as no card installed on real
hardware). The key is parsed alongside `FIF`, `MMU`, `RTC`,
`DCDD`, `DAZZLER`, `SOUND`, `CPA` — accepts `on/off`, `yes/no`,
`true/false`, `1/0`.

The card has no other configuration. Port assignment is fixed
at A2/A3, matching Z80pack imsaisim convention.

```
# Disable the APU in a profile that doesn't need it:
APU = off
```

---

## 8. Introspection

`MON> APU` reads the chip's status byte and prints it decoded:

```
MON> APU
  APU  ports: A2 (data) A3 (status / command)
  status: 00  flags: ----  error: none
```

The two exports from `am9511_card.h` (`am9511_card_installed()`
and `am9511_card_status()`) hide the upstream chip-context
struct from the monitor code so re-syncing the vendored sources
from Z80pack stays a clean drop-in. Stack depth and last opcode
aren't displayed today; the status byte covers the common
diagnostic needs (chip alive? last operation errored? top is
zero / negative?).

`MON> CARDS` lists the APU alongside the other cards once
installed.

---

## 9. Test recipe

**Bring-up verification** (used in Phase 4):

1. Ensure `APU = on` in the active profile.
2. Get Fred Weigel's APU library onto a CP/M disk visible to
   the emulator. The Z80pack distribution ships these in
   `iodevices/apu/`; cpmemu mirrors them under
   `D:\CPMEMU\disks\APU-Test.unpacked\0\` after the Phase 4
   setup (see `project_am9511_port_plan` memory).
3. Boot CP/M, mount the APU-Test disk.
4. Run `A>TESTAPU` and `A>TESTNAPU`. The first uses the chip;
   the second uses pure-software Fortran-80 floating point.
   Output should be acceptably close (small last-digit
   differences allowed).

**Performance regression check** (XYBASIC mandelbrot, see
`BENCHMARKS.md`):

1. Boot CP/M with GameNight or equivalent FIF profile.
2. Mount `xybasic.unpacked` and run the mandelbrot test program
   with the APU build of XYBASIC.
3. Compare wall-clock against the published 22% speedup at
   2 / 4 MHz, and pixel-compare output against the reference
   in `BENCHMARKS.md`.

**Smoke test** (via MON> only, no CP/M needed):

```
MON> OU A3 1A     (AM_PUPI: push π onto the stack)
MON> APU          (status should be 00 — not busy, no error)
MON> IN A2        (pop first byte of π — Am9511 format)
MON> IN A2        (second byte)
MON> IN A2
MON> IN A2        (fourth byte; stack now empty)
```

---

## 10. References

- **Z80pack imsaisim source**: `iodevices/apu/` — the chip
  emulation we vendor. Origin: https://www.autometer.de/unix4fun/z80pack/
- **Z80pack apu README**: lists upstream status ("feature
  complete, beta") and integration notes for RunCPM and Zxc.
- **Fred Weigel's APU library**: Fortran-80 / BDS C support
  modules for using the chip. `D:\CPMEMU\disks\APU-Test.unpacked\0\`
  in this project, mirrored from the original release.
- **Am9511A datasheet**: Advanced Micro Devices Am9511A
  Arithmetic Processing Unit, 1981. Definitive port semantics
  and floating-point format reference.
- **CPMEMU code**:
  - `cpmemu/src/am9511/` — vendored chip core
  - `cpmemu/src/am9511_card.c` / `.h` — S-100 wrapper
  - `cpmemu/src/io.c` — registration site (look for `am9511_card_init`)
  - `cpmemu/src/config.c` — `APU = on/off` parsing
  - `cpmemu/src/monitor.c` — `cmd_apu` handler

---

*CPMEMU Am9511 APU shipped 2026-05-22, Neil Breeden & Claude.*
