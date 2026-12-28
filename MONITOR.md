# CPMEMU Monitor — User Manual

The CPMEMU monitor is a small interactive front panel and debugger that
lives inside the IMSAI 8080 emulator. It models the Altair/IMSAI CP-A
front panel (RESET, RUN, EXAMINE, DEPOSIT, PROTECT, data switches,
LEDs) and adds the kind of debugger affordances that a 1977 operator
would have wired in if they'd had the chance: breakpoints,
single-step with disassembly, memory dump and search, register display
and setting, trace-to-file.

---

## Contents

1. [Starting the emulator](#1-starting-the-emulator)
2. [Disks: the FIF backend](#2-disks-the-fif-backend)
3. [Entering the monitor](#3-entering-the-monitor)
4. [The prompt and the banner](#4-the-prompt-and-the-banner)
5. [Concepts: three cursors, two bitmaps](#5-concepts)
6. Commands
   1. [Execution — GO, RESET, STEP, NEXT, MODE, IRQ, NMI](#61-execution)
   2. [Memory inspection — EXAMINE, DISASS](#62-memory-inspection)
   3. [Memory modification — DEPOSIT, FILL, COPY](#63-memory-modification)
   4. [Search, paper-tape I/O — SEARCH, LOAD, WRITE](#64-search-paper-tape-io)
   5. [CPU state — REGISTER, CLOCK](#65-cpu-state)
   6. [Breakpoints — BREAK, BPIO](#66-breakpoints)
   7. [I/O and front panel — INP, OUTP, PORTS, KEY, PROTECT](#67-io-and-front-panel)
   8. [Tracing and logs — TRACE, LOGIO, LOG](#68-tracing-and-logs)
   9. [Admin — QUIT, WELCOME, HELP, DOCS](#69-admin)
   10. [Cards, disks and snapshots — CARDS, CART, MODEM, APU, DCDD, FIF, CFDC, SAVE, RESTORE, DISK, TIMING](#610-cards-disks-and-snapshots)
7. [Walkthroughs](#7-walkthroughs)
8. [Reference](#8-reference)

---

## 1. Starting the emulator

`cpmemu.exe` is launched directly, or via the provided `start.bat`. With the
`internal` disk backend (what the shipped configs use), disks are served
in-process, so nothing else needs to run (see [§2](#2-disks-the-fif-backend)).

```
cpmemu.exe [options]
  --rom PATH     Intel HEX file to load as ROM (overrides CNF ROM=)
  --no-config    ignore CPMEMU.CNF; start with 64K RAM, no autostart
  --profile NAME load profiles/NAME.cnf (next to the exe) instead of CPMEMU.CNF
  --no-autostart don't start the profile's _AUTOSTART companion programs
  --trace FILE   write opcode + FIF trace to FILE
  --host H       fdcServer host (default 127.0.0.1)
  --port N       fdcServer port (default 13740)
  --catchup-ms N max wall-clock ms behind real-time before the
                 throttle resets instead of sprinting to catch up
                 (default 100; 0 = always catch up; overrides
                 CATCHUP_MS in the CNF)
  --dump-schema  print every card, key and rule as JSON, then exit
  --dump-default-cnf
                 print the generated default profile, then exit
  --dry-run [FILE]
                 check a config without starting anything
  --show-companions [FILE] [--json]
                 list the companion programs a config uses, then exit
  --help         this message
```

(`cpmemu.exe --help` gives the full text.)

At startup `cpmemu` looks for a `CPMEMU.CNF` file **next to the exe**
(typically `cpmemu\build\CPMEMU.CNF`). Recognized keys:

```
# lines starting with # or ; are comments, keys case-insensitive
ROM = rom\memon80.hex           # ROM image; its addresses become ROM
AUTOSTART = F800                # optional: release CPU here on boot
```

If `AUTOSTART` is present, the CPU runs from that address at boot. If
not, the emulator powers up **into the monitor** — the same way you'd
walk up to an IMSAI that was plugged in but hadn't been `RUN` yet.

Typical power-on output (`...` marks a shortened path, and the
one-line-per-card startup report that varies with the profile):

```
CPMEMU by RetroTechReboot@gmail.com Version 1.6
config: loaded ...\cpmemu\build\CPMEMU.CNF
CPU speed: 4 MHz, catchup cap: 100 ms
ROM: ...\cpmemu\build\rom\memon80.hex  F800-FEDB (1756 bytes)
...
CPU: Z80

*** MONITOR ***
Z80 STOPPED at PC=0000
0000  00           NOP
MON>
```

---

## 2. Disks: the FIF backend

The emulated **FIF** disk controller (port `FDh`) reads and writes disk images
through one of three backends, chosen by the `FIF` key in `CPMEMU.CNF`. Like
every card, the FIF is off unless the profile fits it: a config with no
`FIF =` line has no FIF controller at all.

| `FIF =` | Backend | Needs a server? |
|---------|---------|-----------------|
| `internal` | Built-in disk core, linked into `cpmemu.exe`; serves disks in-process. | **No** — boots out of the box. |
| `fdcserver` | **fdcServer** (The High Nibble's disk server) over TCP port 13740. | Yes — a separate program. |
| `off` | No disk controller. | — |

`internal` and `fdcserver` read the same `diskmap.json` and the same disk-image
files, so you can switch freely. `internal` is the zero-dependency choice (what
the shipped configs use); `fdcserver` is the developer path (its web UI can
hot-swap disks while CP/M runs). Either
way, if disks are unavailable the CPU still executes — monitor commands, memory
examination, and RAM-only programs work — but CP/M reports the drives offline
the moment it touches one.

Full disk-format detail (`diskmap.json`, `.DSK` vs `.unpacked`, user areas,
putting your own files on a drive) is in **GUIDE.md §6**; this section covers
just what the monitor user needs.

### Internal backend

Set (or leave) `FIF = internal` in `CPMEMU.CNF` and point `FIF_DISKMAP` at a
`diskmap.json`:

```
FIF         = internal
FIF_DISKMAP = disks\diskmap.json
```

`diskmap.json` maps CP/M drive letters to host paths (a directory is an
`.unpacked` image; a file is a raw `.DSK`/`.HDD`), resolved relative to the map:

```json
{ "A": "qpm22d01.unpacked", "B": "dazzler_graphics.unpacked", "I": "hd-sutil.unpacked" }
```

`start.bat` just launches the emulator — no server is started:

```
> start.bat
FIF backend: internal (in-process) - no disk server needed.
Starting cpmemu...
CPMEMU by RetroTechReboot@gmail.com Version 1.6
config: loaded ...\CPMEMU.CNF
CPU speed: 4 MHz, catchup cap: 100 ms
ROM: ...\rom\memon80.hex  F800-FEDB (1756 bytes)
...
FIF: internal disk core - 5 drive(s) from ...\disks\FIF\diskmap.json
CPU: Z80

*** MONITOR ***
Z80 STOPPED at PC=0000
0000  00           NOP
MON>
```

### fdcserver backend (optional)

`fdcServer` is developed and distributed by
[The High Nibble](https://thehighnibble.com/) — see their site for the
current build, documentation, and licensing. It is **not** part of the CPMEMU
package; install it separately only if you want this backend.

Set `FIF = fdcserver`. `start.bat` then starts fdcServer in the background (if
it isn't already running) before launching the emulator, and reads the drive
map from `FIF_HOST`/`FIF_PORT` (defaults `127.0.0.1:13740`):

```
FIF      = fdcserver
FIF_HOST = 127.0.0.1
FIF_PORT = 13740
```

The startup connect is **best-effort** — if fdcServer isn't reachable the
emulator continues and retries on the first disk access:

```
fif: cannot reach fdcServer at 127.0.0.1:13740 (will retry on first disk access)
```

`--host` / `--port` on the command line override `FIF_HOST`/`FIF_PORT` — e.g.
running fdcServer on another machine or a non-default port:

```
cpmemu.exe --host 192.168.1.10 --port 13741
```

fdcServer persists across emulator restarts, and provides a web UI at
`http://localhost:8000` for hot-swapping disk images while CP/M runs. Stop it
with `taskkill /F /IM fdcServer.exe`.

---

## 3. Entering the monitor

The monitor is entered automatically in four situations:

| Trigger | Meaning |
|---|---|
| **Power-on** (no `AUTOSTART`) | Fresh boot, CPU hasn't run yet |
| **`HALT` instruction** | The emulated Z80 executed `HALT` |
| **Ctrl-\\** at any time | User-initiated break from a running CP/M session |
| **Breakpoint hit** | PC reached an address set with `BREAK` |

In every case the monitor prints:

```
*** MONITOR ***
Z80 STOPPED at PC=nnnn        (or "Z80 HALTED at PC=nnnn")
nnnn  bb bb bb ...  MNEMONIC
MON>
```

In 8080 mode (see `MODE`) the second line starts with `8080` instead of
`Z80`. A line naming the cause can come before it: the opcode for an 8080
TRAP, the port and value for an I/O breakpoint (`BPIO`).

The last line is a disassembly of the instruction at the current PC —
the instruction that *would* execute next if you typed `GO`, or the
`HALT` that just stopped you.

**Ctrl-Break** exits the emulator cleanly, from CP/M or from `MON>`;
at `MON>`, `QUIT` (or `Q`) does the same. Linux terminals have no
Ctrl-Break: there, press Ctrl-\ and type `QUIT`. **Ctrl-C** is passed through to CP/M, same as a
physical terminal.

---

## 4. The prompt and the banner

Every command is typed at the `MON>` prompt. Input is line-editing with
**Backspace/Delete** only; no history. Commands are verb words; you can
type the shortest unambiguous prefix (usually 2 chars) followed by
arguments:

```
MON> GO F800             run from F800
MON> EX 0100 +32         dump 32 bytes from 0100
MON> DE 0100 3E 42 C9    deposit three bytes at 0100
```

**Addresses, bytes and ports are hex.** Addresses are 4 digits
(0000..FFFF), bytes are 1-2 digits (00..FF). Leading zeros are optional.
**Counts are decimal**: the `nn` after a `+` (`EX +32`, `ST +4`), and
`CL n`, `LOG n`, `DISK n`. Commands are **case-insensitive**; filenames
and register names preserve their case.

**Errors** print `?` on a line by itself. More specific variants:

- `? value` — a byte value was >FF, or an IM value was >2
- `? overflow` — a write would run past FFFF
- `? no bp`, `? not protected`, `? cannot open file`, etc. (see
  [§8.4](#84-error-messages))

---

## 5. Concepts

### Three cursors

Several commands track their own position between invocations:

| Cursor | Used by | Represents |
|---|---|---|
| `cur_addr` | `EXAMINE`, `DEPOSIT` | Last byte examined / deposited |
| `dis_addr` | `DISASS` | Next instruction to disassemble |
| `cpu.pc` | `GO`, `RESET`, `STEP`, `NEXT`, the CPU | The real Z80 program counter |

`EXAMINE` and `DISASS` are inspection cursors — they move only when you
use those commands. `cpu.pc` is the actual CPU program counter — changed
only by `GO`, `RESET`, `NEXT xxxx`, `REGISTER PC xxxx`, `RESTORE`, or
the CPU itself as it executes (under `GO`, `STEP` or `NEXT`, including
taking an `IRQ` / `NMI`).

### ROM and write protection

Each of the 64K addresses is writable, ROM, or user-protected:

- **ROM** — bytes loaded via `ROM=` in the CNF (or `--rom`). Marked
  at startup and cannot be cleared. Writes are silently dropped.
- **Protected** — 1K blocks marked by the `PROTECT` command. Writes
  dropped the same way. Can be unprotected with `PR -`.
- **RAM** — everything else; freely writable.

Any command that writes memory (`DEPOSIT`, `FILL`, `COPY`, `LOAD`)
counts how many bytes it couldn't store and reports
`? N bytes skipped (protected)`.

### Port FF — LEDs and switches

Port `FF` on the IMSAI CP-A is **two independent latches**:

- **Output** (`OUT (FF),A`) drives the 8 red Programmed Output LEDs.
  LEDs are active-low: bit = 0 lights the LED, bit = 1 darkens it.
- **Input** (`IN A,(FF)`) reads the 8 DATA/SENSE switches.

The emulator holds them separately. The monitor's `KEY` command sets
the switch state; `OU FF vv` drives the LEDs (and produces the
`[LEDs ...]` display described under [The LED display](#the-led-display)
below).

Port FF only answers when the machine has a front panel on it: `CPA = on`
or `FRONTPANEL = on` in the profile (FRONT_PANEL.md). Without either (for
example with `--no-config`) nothing decodes port FF: `IN A,(FF)` reads
`FF` whatever `KEY` says, and an `OUT` to FF prints no LED bar. While a
graphical front panel is connected, the LEDs show on its PROGRAMMED
OUTPUT lights instead of the console bar. `CARDS` lists the port FF card
when there is one.

---

## 6. Commands

### Command syntax

Commands are verb words in the RT-11/VMS style. You can type the
shortest unambiguous prefix — usually just **2 characters**:

- `EX` for `EXAMINE`, `ST` for `STEP`, `MO` for `MODE`, `BR` for
  `BREAK`, etc. The full name always works too.
- **One-char exceptions:** `H` and `?` both mean `HELP`; `Q` is
  `QUIT`. These don't need a second letter.
- **Three ambiguous prefixes need more characters:**
  - `RE` is ambiguous (RESET vs REGISTER vs RESTORE) — use `RES`,
    `REG` or `REST`.
  - `CA` is ambiguous (CART vs CARDS) — use `CART` or `CARD`/`CARDS`.
  - `LO` is ambiguous (LOAD vs LOG vs LOGIO) — use `LOA`, `LOG` or
    `LOGI`.
- A few commands need more than two letters: `APU` and `FIF` (3; `FI`
  is FILL), `DISK` (4; `DI` is DISASS) and `MODEM` (5; `MO` is MODE).
  §8.1 gives every command's minimum.
- All other 2-char prefixes are unique (e.g., `IN` vs `IR`, `NE`
  vs `NM` diverge at the second letter).
- Numbers: addresses are **hex** (4 digits), bytes are **hex**
  (1–2 digits); counts after `+` are **decimal** (e.g., `EX +20`
  dumps 20 bytes decimal). All are case-insensitive.

The examples below use the shortest unambiguous prefix to make
typing easy; the full word always works in any position.

### 6.1 Execution

#### `GO` — run / resume

```
GO         resume CPU from current PC
GO xxxx    set PC=xxxx, clear HALT, run
```

`GO` is the S-100 `RUN` switch. The CPU executes until it hits a
breakpoint, a `HALT`, or the user presses Ctrl-\\.

```
MON> GO F800               ← boot MEMON/80 (for example)
... CP/M runs ...
                           ← user presses Ctrl-\

*** MONITOR ***
Z80 STOPPED at PC=FCC8
FCC8  CA C5 FC     JP Z,FCC5   ← MEMON's wait-for-a-key loop
MON> GO                    ← resume where we left off
```

#### `RESET` — reset

```
RES        drive the Z80 RESET line (PC = the power-on jump, IM=0, IFF
           cleared) and broadcast reset to every registered S-100 card
```

Same as the CP-A `RESET` switch with `STOP` held: the CPU and every
S-100 card reset, but the CPU does **not** start running. Control
returns to the `MON>` prompt — type `GO` (or `GO xxxx`) to actually
release the CPU. RAM contents and protect bits are not touched.

The CPU lands on the **power-on jump**: the profile's `AUTOSTART`
address, or 0000 without one. Real CPU boards with a power-on jump fire
it on every reset, not only at power-up, and `AUTOSTART` is how cpmemu
emulates that (the control port's `cpu.reset` and the front panel's RESET
do the same).

With a graphical front panel connected (FRONT_PANEL.md), `GO` and `STEP`
are the panel's RUN and SINGLE STEP: if the panel's POWER is off, they
turn it back on (without a reset) and then run or step.

`RE` alone is ambiguous (RESET vs REGISTER vs RESTORE); type `RES` or
the full `RESET`.

The S-100 broadcast goes through `s100_reset_all()`, calling each
registered card's `.reset` callback. Cards without one are skipped.
Same code path as the control protocol's `cpu.reset` RPC.

```
MON> RES
MON>             (CPU stopped at PC=0000; all cards reset)
MON> GO          (release the CPU from PC=0000)
MON> GO F800     (release the CPU from a different address)
```

#### `STEP` — single-step (non-interactive)

```
ST              step one instruction
ST +nn          step nn (decimal) instructions
```

Runs `nn` instructions one at a time, printing a single-line trace
after each: address, opcode bytes, mnemonic, and the full register
snapshot after the instruction has run. Count is **decimal** (same
convention as `EX +nn` and `DI +nn` — addresses are hex, counts after
`+` are decimal). Breakpoints are ignored during `STEP` — single-step
always makes progress. Stops early on `HALT`.

The trace line is ~91 columns, so **the terminal needs to be at
least 132 columns wide** for readable output (the default Windows
CMD window is 80 — right-click the title bar → Properties →
Layout → Window Size → Width 132).

```
MON> DE 0100 3E 42 3C 76
MON> REG PC 100
PC=0100 SP=FFFF  A=00 F=00(--------)  BC=0000 DE=0000 HL=0000
IX=0000 IY=0000  AF'=0000 BC'=0000 DE'=0000 HL'=0000
I=00 R=00 IM=0 IFF1=0 IFF2=0
MON> ST +4
0100  3E 42        LD A,42       PC=0102 SP=FFFF A=42 F=00(--------) BC=0000 DE=0000 HL=0000
0102  3C           INC A         PC=0103 SP=FFFF A=43 F=00(--------) BC=0000 DE=0000 HL=0000
0103  76           HALT          PC=0103 SP=FFFF A=43 F=00(--------) BC=0000 DE=0000 HL=0000 [HALTED]
```

The third step hits `HALT` and the loop exits early, even though we
asked for 4.

`REG PC` does not clear a `HALT`: once the CPU has halted, `STEP` keeps
showing the `HALT` until something wakes it: `GO xxxx` or `NEXT xxxx`
(both clear HALT), or an interrupt (`NMI`).

#### `NEXT` — interactive single-step

```
NE         start stepping from current PC
NE xxxx    set PC=xxxx, clear HALT, then step
```

Enters an interactive mode. The instruction at the current PC is
shown on a line that's left open (cursor sits at end of mnemonic),
and each keypress controls one step:

- **SPACE** — execute the previewed instruction. The register snapshot
  (showing the state *going into the next instruction*) is appended to
  the same line, then a fresh preview line opens for the upcoming
  instruction.
- **K** — close the preview line, prompt for a new switch value, then
  re-show the preview and keep waiting.
- **ESC** — close the preview line and return to `MON>` *without*
  running the displayed instruction.

The "registers on the previous line" arrangement means the values you
see on a given line are the inputs to the instruction shown on the
line below — handy for tracing data flow.

Same ~91-column width as `STEP` — **needs a 132-column terminal**.

```
MON> NE 0100
Single-step: SPACE = next, K = set switches, ESC = exit
<Current Registers>              PC=0100 SP=FFFF A=00 F=00(--------) BC=0000 DE=0000 HL=0000
0100  3E 42        LD A,42         ← preview, cursor here
[user presses SPACE]
0100  3E 42        LD A,42         PC=0102 SP=FFFF A=42 F=00(--------) BC=0000 DE=0000 HL=0000
0102  3C           INC A           ← next preview
[user presses SPACE]
0102  3C           INC A           PC=0103 SP=FFFF A=43 F=00(--------) BC=0000 DE=0000 HL=0000
0103  76           HALT            ← next preview
[user presses SPACE]
0103  76           HALT            PC=0103 SP=FFFF A=43 F=00(--------) BC=0000 DE=0000 HL=0000 [HALTED]
MON>
```

The first line — labeled `<Current Registers>` — shows the register
state going into the very first instruction, since by the
"registers-on-line-N-feed-instruction-on-line-N+1" rule, the first
instruction's inputs need a row of their own. Full state including
IX/IY/shadow registers is one ESC + `REG` away.

#### `MODE` — CPU personality (Z80 / 8080)

```
MO              show current personality
MO Z80          Z80 mode (full Zilog set, default)
MO 8080         8080 mode, Z80-only opcodes treated as NOPs
MO 8080 NOP     same as above (explicit)
MO 8080 TRAP    8080 mode, halt+monitor on Z80-only opcodes
```

Toggles between Z80 and Intel 8080 emulation. The setting controls
three things at once:

1. **Instruction execution.** The 12 opcodes the 8080 left
   undocumented but the Z80 redefined — `08 10 18 20 28 30 38 CB D9
   DD ED FD` — are gated. In NOP mode they become single-byte 4-cycle
   NOPs; in TRAP mode they halt with a `8080: Z80-only opcode XX at
   YYYY` reason that the monitor banner prints.

2. **Disassembly.** All `STEP`/`NEXT`/`DISASS` output switches between
   Zilog and Intel mnemonics: `LD A,(HL)` → `MOV A,M`, `JP NZ,...` →
   `JNZ ...`, `INC HL` → `INX H`, etc. The 12 Z80-only opcodes
   render as `DB nn` in 8080 mode.

3. **Register display.** `REGISTER` and the `STEP`/`NEXT` register
   suffix drop IX/IY, the shadow set, I/R, IM, and IFF1/IFF2 in 8080
   mode. The flag letter pattern switches to `SZ0A0P1C` (Intel
   convention, bit 5 = always 0, bit 3 = always 0, bit 1 = always 1).

Survives `RESET` (CPU reset). The `CPU = ...` CNF key sets the boot
default; the `MODE` command overrides it for the current session.

```
MON> MO
CPU: Z80
MON> MO 8080 TRAP
CPU: 8080 TRAP
MON> REG
PC=0000 SP=FFFF  A=00 F=00(--------)  BC=0000 DE=0000 HL=0000
MON> DE 0000 ED 76
MON> GO 0000

*** MONITOR ***
8080: Z80-only opcode ED at 0000
8080 HALTED at PC=0000
0000  ED           DB ED
```

The reason line is part of the monitor banner, so it shows when the trap
stops a `GO`. A `STEP` onto the same opcode just ends its trace line
with `[HALTED]`.

**DAA caveat:** Z80 DAA semantics are kept in 8080 mode for v1. Real
8080 DAA differs in subtle ways (no N flag, slightly different
correction rules). Most programs don't hit edge cases; if anything
breaks we can add an 8080-correct DAA path.

#### `IRQ` / `NMI` — raise an interrupt

```
IRQ             raise maskable interrupt with default data byte FF
IRQ nn          raise maskable interrupt with hex data byte nn
NMI             raise non-maskable interrupt
```

Sets a pending flag that the CPU samples at the next instruction
boundary (i.e. the next `STEP`/`NEXT` step or the next batch of `GO`).

`IRQ` is gated by `IFF1`: if interrupts are masked (DI in effect)
the request stays pending until enabled. On acceptance the CPU
pushes PC, clears IFF1/IFF2, and dispatches per `cpu.im`:
- **IM 0** — `nn` interpreted as a RST opcode (0xC7, 0xCF, …, 0xFF
  pattern); other byte values vector to 0x0038
- **IM 1** — vector to 0x0038, `nn` ignored
- **IM 2** — vector pointer = `(I << 8) | nn`, target = mem[ptr]

`NMI` is non-maskable: vectors to 0x0066, saves IFF1 into IFF2 (so
`RETN` can restore it), clears IFF1. Wakes the CPU from `HALT`.

Useful for testing interrupt handlers, externally pausing a running
CP/M session for an NMI-driven debugger, or driving cards that
will eventually use cpmemu's `cpu_irq()` / `cpu_nmi()` C entry
points (none ship today; printers, serial, FIF are all polled).

```
MON> DE 0000 76              ← put HALT at 0000 (PC is 0000 at power-on)
MON> ST                      ← execute HALT, CPU halts
0000  76           HALT          PC=0000 SP=FFFF A=00 F=00(--------) BC=0000 DE=0000 HL=0000 [HALTED]
MON> NMI                     ← raise NMI
NMI raised
MON> ST                      ← wake + dispatch: PC pushed, jumps to 0066
0000  76           HALT          PC=0066 SP=FFFD A=00 F=00(--------) BC=0000 DE=0000 HL=0000
```

`IRQ` answers `IRQ raised (data=FF, im=0, iff1=0)`: with `iff1=0`
(interrupts disabled, as at power-on) it stays pending until the
program runs `EI`.

---

### 6.2 Memory inspection

#### `EXAMINE` — examine memory

```
EX xxxx         examine byte at xxxx
EX              examine next byte (advance cur_addr by 1)
EX +nn          dump nn (decimal) bytes from cur_addr
EX xxxx +nn     dump nn (decimal) bytes starting at xxxx
EX ssss eeee    dump inclusive range ssss..eeee
```

`EXAMINE` is the CP-A `EXAMINE` and `EXAMINE NEXT` switches, expanded
with bulk-dump forms. Addresses are hex; the count after `+` is
**decimal** (addresses follow the disassembly's number system; "how
many do I want" reads more naturally in decimal). All forms advance
`cur_addr` so successive commands continue naturally.

**Single-byte examine** — shows one byte:

```
MON> EX 0100
0100: 3E
MON> EX             ← bare EX: advance and show
0101: 42
```

**Dump N bytes** — count is decimal:

```
MON> EX 0100 +32
0100: 3E 42 3C 76 00 00 00 00  00 00 00 00 00 00 00 00  >B<v............
0110: 00 00 00 00 00 00 00 00  00 00 00 00 00 00 00 00  ................
```

**Dump inclusive range**:

```
MON> EX 0100 0107
0100: 3E 42 3C 76 00 00 00 00                           >B<v....
```

**Zero count and `EX +` alone are errors** — the monitor is strict
about requiring an explicit count:

```
MON> EX +
?
MON> EX +0
?
```

Dump rows always start on a 16-byte boundary: a dump that starts
part-way through a row leaves the columns before it blank (see the
`DEPOSIT` example). Ranges past FFFF stop at FFFF rather than
wrapping. The byte cursor is left at the last address shown, so a
subsequent `EX` reads the next byte after the dump.

#### `DISASS` — disassemble

```
DI              disassemble one instruction at PC
DI xxxx         disassemble one instruction at xxxx
DI +nn          disassemble nn (decimal) instructions starting at PC
DI xxxx +nn     disassemble nn (decimal) instructions starting at xxxx
DI ssss eeee    disassemble every instruction whose start is in
                ssss..eeee (the last may extend past eeee)
```

Addresses are hex; the count after `+` is **decimal** (same convention
as `EXAMINE`). The default address when no `xxxx` is given is always
the current PC, so `DI` and `DI +6` show what the CPU will execute
next — composes naturally with `STEP` and `NEXT` (which step the PC).
The disassembler handles the full documented Z80 set plus SLL,
IXH/IXL/IYH/IYL halves, and the DDCB/FDCB result-register forms.

```
MON> DI F800 +6
F800  F3           DI
F801  AF           XOR A
F802  57           LD D,A
F803  C3 1F F8     JP F81F
F806  C3 DF FD     JP FDDF
F809  C3 D4 FD     JP FDD4
```

Index-register forms with displacement:

```
MON> DE 0200 DD 21 00 80 DD 7E 05 DD 36 10 55 FD 21 00 90 CB 27 ED B0
MON> DI 0200 +6
0200  DD 21 00 80  LD IX,8000
0204  DD 7E 05     LD A,(IX+05)
0207  DD 36 10 55  LD (IX+10),55
020B  FD 21 00 90  LD IY,9000
020F  CB 27        SLA A
0211  ED B0        LDIR
```

---

### 6.3 Memory modification

#### `DEPOSIT` — deposit

```
DE xxxx vv [vv...]   write bytes starting at xxxx
DE vv [vv...]        deposit-next: advance cur_addr by 1, then write
```

This is the CP-A `DEPOSIT` / `DEPOSIT NEXT`. Disambiguation is by the
**digit count of the first token**:

- 3–4 hex digits → address (e.g. `0100`, `F800`, `1234`)
- 1–2 hex digits → byte value (e.g. `00`, `FF`, `42`)

```
MON> DE 0100 3E 42 3C 76      ← deposit 4 bytes at 0100
MON> EX 0100 +4
0100: 3E 42 3C 76                                       >B<v

MON> DE 11 22 33              ← continuing (cur_addr was 0103)
MON> EX 0104 +3
0100:             11 22 33                                  ."3
```

Errors and edge cases:

```
MON> DE                       ← no args
?
MON> DE 1000                  ← address with no values
?
MON> DE 1234 FFF              ← FFF is 3 digits — not a byte
?
MON> DE FFFE 11 22 33         ← would run past FFFF
? overflow
MON> DE F800 55               ← F800 is in ROM
? 1 bytes skipped (protected)
```

Writes are **all-or-nothing**: if any target would fall past FFFF, the
whole command is rejected and nothing is written.

#### `FILL` — fill

```
FI ssss eeee vv       fill inclusive range with byte
```

```
MON> FI 0100 01FF 00          ← zero a page
Filled 0100-01FF, 256 bytes

MON> FI F800 F80F 00          ← try to zero part of ROM
Filled F800-F80F, 16 bytes, 16 protected
```

The "N protected" suffix is a count of bytes that hit ROM or a
protected block and were dropped.

#### `COPY` — copy

```
CO ssss eeee dddd     copy ssss..eeee to dddd (memmove-safe)
```

Copy direction is chosen automatically so overlapping regions work
without self-corruption:

```
MON> DE 0100 00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F
MON> CO 0100 010F 0108        ← dst overlaps source tail
Copied 0100-010F to 0108-0117, 16 bytes
MON> EX 0100 0117
0100: 00 01 02 03 04 05 06 07  00 01 02 03 04 05 06 07  ................
0110: 08 09 0A 0B 0C 0D 0E 0F                           ........
```

Destination overflow past FFFF is rejected (256 bytes from FF01 would
end at 10000):

```
MON> CO 0100 01FF FF01
? overflow
```

---

### 6.4 Search, paper-tape I/O

#### `SEARCH` — search

```
SE ssss eeee v [v...] search range for a byte pattern
```

Prints matching **start** addresses, 8 per line, followed by a count.
The pattern can be as long as fits on the command line (255
characters).

```
MON> SE F800 FEDB C3          ← find every C3 byte (JP) in MEMON/80
F803 F806 F809 F80C F80F F812 F815 F81C
F8C6 F8FC F8FF F902 F905 F913 F92A F97F
F98F F99C FA07 FA63 FA6A FACB FAD2 FB51
FBFB FC06 FC22 FC2B FC44 FCAA FCDB FCFB
FD2D FD3D FDEB
35 matches
```

Multi-byte patterns let you find specific sequences:

```
MON> SE F800 FEDB CD 59 FD    ← "CALL FD59" (little-endian)
F844 F86E F8C9 F8E3 F908 FA5A FA70 FA9B
FB08 FB16 FB3A FB66 FC1C FC25 FC2E FC7F
FC92 FCF5 FD07 FD90 FE1F
21 matches
```

#### `LOAD` — load (paper-tape read)

```
LOA <file>            load Intel HEX file into RAM
```

Emulates punching a paper tape in and running it through the reader.
The HEX file's own addresses decide where bytes land. ROM-protected
addresses are skipped with a warning.

```
MON> LOA rom\xybasic.hex
Loaded 0000-3826, 14292 bytes
MON> GO 0000

XYBASIC EDIT REV 2.14
COPYRIGHT 1978, 1979, 1980, 1981 BY MARK WILLIAMS COMPANY, CHICAGO
WIDTH?
```

`LOAD` does **not** change PC. To run what you loaded, follow with
`GO xxxx` (where `xxxx` is the entry point). Many Intel HEX files
include an entry-point record, but the monitor doesn't currently
honor it — you pick the address yourself.

#### `WRITE` — write (paper-tape punch)

```
WR ssss eeee file     write memory range to Intel HEX file
```

Inverse of `LOAD`. Produces standard Intel HEX with 16-byte type-00
records and a type-01 EOF:

```
MON> FI 0100 010F AB
Filled 0100-010F, 16 bytes
MON> WR 0100 010F test.hex
Wrote 0100-010F (16 bytes) to test.hex
```

The resulting file:

```
:10010000ABABABABABABABABABABABABABABABAB3F
:00000001FF
```

Round-trips through `LOAD`:

```
MON> FI 0100 010F 00          ← clear it
Filled 0100-010F, 16 bytes
MON> LOA test.hex
Loaded 0100-010F, 16 bytes
MON> EX 0100 +16
0100: AB AB AB AB AB AB AB AB  AB AB AB AB AB AB AB AB  ................
```

Filename is the rest-of-line, so paths may contain spaces.

---

### 6.5 CPU state

#### `REGISTER` — registers

```
REG             show all registers
REG reg val     set a register (full state re-shown)
```

`RE` alone is ambiguous (REGISTER vs RESET); type `REG` or the full
`REGISTER`.

**Display:**

```
MON> REG
PC=F822 SP=FFFF  A=00 F=44(-Z---P--)  BC=0000 DE=0000 HL=FE1B
IX=0000 IY=0000  AF'=0000 BC'=0000 DE'=0000 HL'=0000
I=00 R=03 IM=0 IFF1=0 IFF2=0
```

The flags field shows both hex and decoded letters. Each slot is the
Z80 flag letter if set, `-` if clear: `S Z 5 H 3 P N C`. When the CPU
is halted the third line ends with `[HALTED]`.

**Set a register.** The table covers the complete register file —
main, index, control, flags, and the shadow set:

| Kind | Names accepted |
|---|---|
| 8-bit main | `A`, `F`, `B`, `C`, `D`, `E`, `H`, `L` |
| 16-bit main | `AF`, `BC`, `DE`, `HL` |
| Index / pointer | `IX`, `IY`, `SP`, `PC` |
| Interrupt control | `I`, `R`, `IM` (0..2), `IFF1`, `IFF2` (0..1) |
| Shadow 8-bit | `A'`, `F'`, `B'`, `C'`, `D'`, `E'`, `H'`, `L'` |
| Shadow 16-bit | `AF'`, `BC'`, `DE'`, `HL'` |

Names are case-insensitive.

```
MON> REG A 42
PC=F822 SP=FFFF  A=42 F=44(-Z---P--)  BC=0000 DE=0000 HL=FE1B
IX=0000 IY=0000  AF'=0000 BC'=0000 DE'=0000 HL'=0000
I=00 R=03 IM=0 IFF1=0 IFF2=0

MON> REG HL 1234
MON> REG IX FFFF
MON> REG AF' DEAD
MON> REG IM 2
```

Value range is checked:

```
MON> REG A 100                 ← too big for a byte
? value
MON> REG IM 5                  ← valid IM is 0, 1, or 2
? value
MON> REG FOO 12                ← not a register
?
```

#### `CLOCK` — CPU clock speed

```
CL              show the clock
CL n            run at n MHz (decimal, 1..1000)
CL 0            unlimited: as fast as the PC can go
```

Sets how fast the emulated CPU runs. The number is **decimal** MHz,
not hex. It starts from the profile's `CPU_SPEED` key; a change made
here lasts until cpmemu exits and is not written back to the profile.

```
MON> CL
CPU speed: unlimited
Measured:  523 MHz over the last 3.0 s of running
MON> CL 4                     ← a 4 MHz Z80, as on a Cromemco ZPU
CPU speed: 4 MHz
MON> CL 0
CPU speed: unlimited
```

Real speed matters to programs that time things with delay loops:
games, music players, serial bit-banging, the Dazzler and SDI demos.
Unlimited is best for assembling and compiling. The new speed takes
effect from the next instruction.

**Measured speed.** `CL` alone also shows how fast the CPU really ran:
the clock cycles it executed divided by the time it took, over the last
3 seconds of running. With a set speed it shows how well the emulator
keeps it (4 MHz measures 3.99 to 4.01). With `CL 0` it shows how fast
your PC can run the emulated CPU, typically several hundred MHz,
depending on the PC and the program. Time spent stopped (at MON>,
STOPPED, front panel POWER off) is never counted, so `CL` straight
after you break in still gives the speed it was running at. A new
`CL n` starts the measurement afresh. Until the CPU has run for a
quarter of a second it says `Measured:  not yet - let the CPU run a
moment`. The control port's `cpu.state` gives the same number as
`mhz` (and the setting as `mhz_set`, 0 = unlimited). cpmemutk shows
only the setting.

---

### 6.6 Breakpoints

#### `BREAK` — breakpoints

```
BR              list set breakpoints
BR xxxx         set a breakpoint at xxxx
BR -xxxx        clear one
BR -            clear all
```

Up to 65536 breakpoints (one per address) are supported via a bitmap.
Overhead is zero when none are set (the run loop fast-paths the check).

```
MON> BR F800                  ← stop right before MEMON/80 starts
MON> BR F844
MON> BR
breakpoints (2):
  F800
  F844
MON> GO                       ← run from PC=0000 (NOPs up to F800); stop at F800
*** MONITOR ***
Z80 STOPPED at PC=F800
F800  F3           DI
MON> GO                       ← resume past the BP; stops at F844
*** MONITOR ***
Z80 STOPPED at PC=F844
F844  CD 59 FD     CALL FD59
MON> BR -F844                 ← drop the inner BP
MON> BR -                     ← clear everything
cleared 1 breakpoint
```

Notes:

- Breakpoints trigger **before** the instruction at that address
  executes — the banner shows "about to run", not "just ran".
- Hitting `GO` from a BP'd PC **steps past** the instruction once
  before re-arming, so you don't get trapped in a loop.
- `STEP` and `NEXT` single-step bypass breakpoints entirely —
  stepping always makes progress.

#### `BPIO` — I/O breakpoints

```
BPIO                    list every I/O breakpoint
BPIO R | BPIO W         list the read (IN) or write (OUT) ones
BPIO W pp               stop on any OUT to port pp
BPIO R pp v1 [v2..]     stop on an IN from port pp that reads one of
                        these values (up to 16)
BPIO W pp v1 [v2..]     the same for OUT: only these values
BPIO -pp                clear port pp, both directions
BPIO R -pp | W -pp      clear one direction of port pp
BPIO R - | BPIO W -     clear every read or every write breakpoint
BPIO -                  clear all of them
```

`BREAK` stops at an address; `BPIO` stops when the program talks to a
port. Each port has a read and a write breakpoint of its own. With no
values it stops on any access; with values it stops only when the byte
read or written is one of them, which is how to catch, say, the moment
a program sends ESC (1B) or CR (0D) to the console.

```
MON> BPIO W 20                ← any OUT to port 20
BPIO W 20 any
MON> BPIO R 01 0D 1B          ← IN from 01 that reads 0D or 1B
BPIO R 01 (2 values)
MON> BPIO
BPIO watches:
  R 01  0D 1B
  W 20  any
MON> GO

*** MONITOR ***
BPIO W 20 = 41 (I/O at 0002)
Z80 STOPPED at PC=0004
0004  76           HALT
```

The banner gives the direction, port, value and the address of the
`IN` / `OUT` instruction. The access itself has **already happened**
(the byte was written, or read and consumed), so the CPU stops at the
instruction after it. `GO` carries on; the breakpoint stays set until
you clear it.

Only the program's own I/O counts: `INP` / `OUTP` typed at `MON>`, and
port access from the control port or MCP, never trip a BPIO. There is
no cost while none are set.

---

### 6.7 I/O and front panel

#### `INP` — input from port

```
IN pp           read port pp, show value
```

Reads go straight to the card on that port — they are **real** and may
have side effects (e.g. consuming a queued TTY byte). They never trip an
I/O breakpoint (`BPIO`).

```
MON> IN 03                    ← SIO-2 channel A status
port 03 -> 07
```

#### `OUTP` — output to port

```
OU pp vv        write vv to port pp
```

Equivalent to the CPU executing `OUT (pp),vv`. Write-and-forget —
nothing is latched by the emulator itself except as the receiving
device dictates (e.g. port FF drives the LED display; port FD is
the FIF disk controller).

```
MON> OU FF 00                 ← light all 8 LEDs (needs a port FF card)
[LEDs ■■■■■■■■][FF]
port FF <- 00
```

#### `PORTS` — which ports were used, and the last value

```
PORTS           both tables: reads, then writes
PORTS R         the read (IN) table only
PORTS W         the write (OUT) table only
PORTS C         clear both tables
```

cpmemu remembers, for each of the 256 ports, the last value read and
the last value written. `PORTS` shows that as a 16 × 16 table, one cell
per port: the value, or `--` if the port hasn't been used since the
last `PORTS C`. It answers "which ports does this program use?"
without setting any breakpoints.

```
MON> PORTS C                  ← start from a clean slate
port log cleared
MON> GO                       ← let the program run, then stop it
...
MON> PORTS W
=============================== Writes ===============================
     00  01  02  03  04  05  06  07  -  08  09  0A  0B  0C  0D  0E  0F
00:  --  --  --  --  --  --  --  --  -  --  --  --  --  --  --  --  --
10:  --  --  --  --  --  --  --  --  -  --  --  --  --  --  --  --  --
20:  41  --  --  --  --  --  --  --  -  --  --  --  --  --  --  --  --
30:  --  --  --  --  --  --  --  --  -  --  --  --  --  --  --  --  --
...
F0:  --  --  --  --  --  --  --  --  -  --  --  --  --  --  --  --  --
```

Find a port by its row (high digit) and column (low digit): above,
port 20 was last written 41. A read from a port no card answers shows
`FF`, the floating bus. `INP` and `OUTP` typed at `MON>` are recorded
too. The tables survive `RESET`; only `PORTS C` (or restarting cpmemu)
clears them.

#### `KEY` — CP-A DATA switches

```
KE              show switch state
KE vv           set the 8 DATA switches to vv
```

The 8 DATA switches on the CP-A live at port FF's *input* side. The
emulator boots with all switches down (00, unless the profile's
`SWITCHES` key presets them). Setting them with `KEY` is "flipping the
physical switches":

```
MON> KE
switches ········ (00)
MON> KE 9F
MON> KE
switches ■··■■■■■ (9F)        ← ■ = up (red in the actual display)
```

Once set, a CPU `IN A,(FF)` reads them — when a port FF card is fitted
(`CPA = on` or `FRONTPANEL = on`; see
[Port FF](#port-ff--leds-and-switches)):

```
MON> DE 0100 DB FF 76         ← IN A,(FF) / HALT
MON> GO 0100

*** MONITOR ***
Z80 HALTED at PC=0102
0102  76           HALT
MON> REG
PC=0102 SP=FFFF  A=9F F=00(--------)  BC=0000 DE=0000 HL=0000
IX=0000 IY=0000  AF'=0000 BC'=0000 DE'=0000 HL'=0000
I=00 R=02 IM=0 IFF1=0 IFF2=0  [HALTED]
```

**During `NEXT` interactive step**, press **K** (no Enter) to change
switches without leaving step mode. The preview line closes, NEXT asks
for the new value (type it and press Enter), then shows the same
instruction again:

```
MON> DE 0000 DB FF D3 FF 76   ← IN A,(FF) / OUT (FF),A / HALT
MON> KE 9F
MON> NE 0000
Single-step: SPACE = next, K = set switches, ESC = exit
<Current Registers>              PC=0000 SP=FFFF A=00 F=00(--------) BC=0000 DE=0000 HL=0000
0000  DB FF        IN A,(FF)     PC=0002 SP=FFFF A=9F F=00(--------) BC=0000 DE=0000 HL=0000
0002  D3 FF        OUT (FF),A  
switches (hex): A5
0002  D3 FF        OUT (FF),A  [LEDs ·■■·····][60]
  PC=0004 SP=FFFF A=9F F=00(--------) BC=0000 DE=0000 HL=0000
0004  76           HALT
```

(SPACE ran the `IN`, which read 9F; K set the switches to A5; SPACE ran
the `OUT`, and its LED bar breaks the line before the registers.)

#### The LED display

Any write to port FF (whether from CP/M code or from an `OU FF vv`
monitor command) prints a decorated bar like this:

```
MON> OU FF A5
[LEDs ·■·■■·■·][5A]
port FF <- A5
```

- The **visual** shows the physical LED state: `■` lit (red in the
  actual terminal), `·` dark. LEDs are active-low on real hardware
  so what's on is the bitwise inverse of what was written.
- The **hex** is that same lit pattern, one bit per lit LED — the
  **complement** of the byte the CPU wrote (`A5` written lights `5A`).
  It reads this way because the IMSAI BIOS complements an error code
  (`CMA`) before `OUT (FF),A`, so the hex shows the code the lights
  spell: the disk-change error `B1` reaches the port as `4E` and shows
  as `[B1]`.

Quick sanity check: `OU FF 00` → all 8 lit, `[LEDs ■■■■■■■■][FF]`;
`OU FF FF` → all dark, `[LEDs ········][00]`. With an Altair front
panel there are no programmed-output lights, so nothing is printed.

#### `PROTECT` — 1K write protect

```
PR              list protected blocks
PR xxxx         protect the 1K block containing xxxx
PR -xxxx        unprotect that block
PR -            unprotect all blocks
```

The CP-A's PROTECT switch, on a per-1K-block basis. The block base is
`xxxx & 0xFC00`, so `PR 0200` and `PR 03FF` protect the same block
(`0000-03FF`... actually `0000-03FF` if xxxx was in that range —
`PR 0400` covers `0400-07FF`).

```
MON> PR 0400
MON> PR 8000
MON> PR
protected blocks:
  0400-07FF
  8000-83FF

MON> DE 0400 FF
? 1 bytes skipped (protected)
MON> PR -0400
MON> DE 0400 FF               ← now writable
```

Protect and ROM are independent. `PR -` clears protect but does
**not** clear ROM marks — those are permanent for the program's
lifetime.

---

### 6.8 Tracing and logs

#### `TRACE` — trace to file

```
TR              show trace status
TR file         start tracing to file
TR -            stop tracing
```

Trace is a lightweight log file of framework events (monitor
commands, FIF disk controller chatter, startup info, unknown opcodes).
It does **not** log every CPU instruction — if you need that, use
`STEP` or `NEXT` single-step, which print one line per instruction
executed.

```
MON> TR
trace OFF
MON> TR session.log
tracing to session.log
MON> BR F800
MON> GO

*** MONITOR ***
Z80 STOPPED at PC=F800
F800  F3           DI
MON> TR -
```

`session.log` will contain the monitor actions:

```
MON: TRACE session.log starting trace
MON: GO (resume at PC=0000)
MON: entered at PC=F800 halted=0
MON: TRACE - stopping trace
```

Not every command is logged: `BREAK`, for one, is not. The file is
started afresh each time; starting a trace while one is already open
replaces it (the previous file is closed).

#### `LOGIO` — log a port's output to a file

```
LOGIO                   list the ports being logged
LOGIO pp file           log every byte the program OUTs to port pp
LOGIO CLOSE pp          stop logging port pp
LOGIO CLOSE             stop logging every port
```

Writes each byte the program sends to port *pp* into *file*, one byte
per line as two hex digits, as it happens. Handy for capturing what a
program sends to a device: a printer, a sound chip, a display card, a
serial line. Up to 4 ports at once, each to its own file. The file is
started afresh (emptied) each time, and the name is taken as typed, to
the end of the line, relative to the folder cpmemu was started from. `LOGIO` is at least
`LOGI` (`LOG` is the `LOG` command).

```
MON> LOGIO 20 out20.txt
LOGIO: port 20 -> out20.txt
MON> LOGIO
LOGIO: port 20 -> out20.txt
MON> GO
...
MON> LOGIO CLOSE
LOGIO closed
```

`out20.txt` then holds:

```
41
```

Only the program's own `OUT`s are logged, not `OUTP` typed at `MON>`.
Logging a port again to a different file replaces the first.

#### Background messages and `LOG`

Some things happen at unpredictable times: a display window connects or
drops, the modem rings, a serial link fails, the front panel's POWER
switch is pressed. cpmemu writes each one, with the time, to
`logs\cpmemu.log` next to `cpmemu.exe` (a new file every start). Whether
you also see it depends on what owns the console. Good news after
start-up (a display connected, the modem answered) goes only to the log;
the rules below are for problems and the POWER switch:

- **During start-up** it prints as it always has.
- **At the `MON>` prompt** it prints, and the prompt is redrawn below it
  with whatever you had half-typed, so `MON>` is always the last line.
- **While a program runs** (CP/M, or a monitor command that is busy) it
  is not printed, because the screen belongs to the program. The next
  `MON>` prompt says how many arrived:

```
3 new log messages (LOG to view)
MON>
```

```
LOG              the last 20 lines of logs\cpmemu.log
LOG n            the last n lines (1-1000)
LOG name [n]     a companion program's log: DAZZLER, SDI, D7A, SOUND,
                 TEK, PANEL or DISKVIEW (any 2+ letter prefix)
```

```
MON> LOG 3
13:18:23  frontpanel: display not reachable at 127.0.0.1:13785 (start frontpanel-display; will retry)
13:18:24  frontpanel: connected to 127.0.0.1:13785 (imsai panel)
13:18:27  frontpanel: display disconnected
```

The companion logs (`logs\dazzler-display.log` and so on) hold each
program's own output when cpmemu started it (its `_AUTOSTART` key is on;
see COMPANIONS.md). A program you started yourself writes no log there, so
`LOG DA` says `no log yet` (or shows an earlier session's).

---

### 6.9 Admin

#### `QUIT` — quit

```
Q                            (single letter accepted)
QU
QUIT
```

Exits the emulator cleanly (FIF disconnect, trace flushed, console
restored). Ctrl-Break at any time does the same thing (Windows only). `Q` alone is
the documented one-char shortcut.

#### `WELCOME` — show the profile's welcome text

```
WE
WELCOME
```

Shows the profile's welcome text again: the `#:` lines of its `.cnf`,
which cpmemu prints once, just before the first `MON>` prompt (or before
the machine starts, for a profile with `AUTOSTART`). Every shipped
profile's welcome text gives its boot steps, how to get back to `MON>`,
and how to exit. A profile without `#:` lines says so. GUIDE.md section 4
describes the `#:` lines.

#### `HELP` — help

```
H                            (single letter accepted)
?                            (also accepted)
HE
HELP
```

Lists every command with a one-line description, grouped into the
five categories shown in the reference. Good for a quick reminder
when you've forgotten the verb.

#### `DOCS` — open the manual in your browser

```
DOCS                         the index of all the documents
DOCS BR                      this manual, at the BREAK section
DOCS SDI                     a document by name: SDI_CARD
F1                           DOCS for the command typed so far
```

Opens the HTML copy of the manuals in your web browser. Every `.md`
document in `docs\` comes as `.html` too (in the development tree,
`python packaging\md2html.py` writes them to `docs-html\`).

- **`DOCS`** alone opens `docs\index.html`, the list of all of them.
- **`DOCS <command>`** opens this manual at that command's section. The
  command is matched as at the prompt, so `DOCS BR`, `DOCS br` and
  `DOCS BREAK` all go to [`BREAK`](#break--breakpoints). A command
  without a section of its own would open the
  [command summary](#81-command-summary).
- **`DOCS <name>`** opens a document whose file name starts with
  *name*: `DOCS GUIDE`, `DOCS SDI` (SDI_CARD), `DOCS SEDIT`. If more
  than one fits, DOCS lists them (`DOCS S` → `SDI_CARD SEDIT
  SOUND_CARD`); an exact name always wins. A command name is tried
  first, so `DOCS APU` is the `APU` command's section here; `DOCS
  APU_CARD` is the card's own manual.
- **F1** at the `MON>` prompt runs `DOCS` with the first word on the
  line: type `BR` and press F1 for the breakpoints section, or press F1
  on an empty line for the index. F1 means this only at the `MON>`
  prompt; while CP/M runs it goes to the CP/M program as usual (`ESC O
  P`).

DOCS prints the file it opened. Over the control port or MCP it opens
the browser on the PC that runs cpmemu. With no `docs\` folder it says
so.

---

### 6.10 Cards, disks and snapshots

The machine around the CPU: which S-100 cards are fitted and what they
report, mounting disk images on the disk controllers, disk activity
and timing, and saving / restoring the whole machine. `DCDD`, `FIF` and
`CFDC` are only accepted (and only listed by `HELP`) when the profile
has that controller; `DISK` and `TIMING` only when it has a disk
controller whose disks are inside cpmemu.

#### `CARDS` — list S-100 cards

```
CARD       list every registered card and the I/O ports it claims
```

Walks the `s100_register` list in registration order. Contiguous
port ranges are collapsed (`02-05 08`) so cards with many ports
stay readable. Cards that report a status (SOUND, the SDI, the
front panel and others) show it after the port list. Memory ranges
aren't shown today — no card claims one yet; the column will
appear when one does.

An Altair with the 88-DCDD and an Altair front panel (`FRONTPANEL =
on`, `FRONTPANEL_MODEL = altair`), whose display program isn't running:

```
MON> CARDS
  Altair 88-2SIO         ports: 10-13
  Sense switches         ports: FF
  Altair 88-DCDD         ports: 08-0A
  Front panel display    altair panel, display 127.0.0.1:13785 not connected, power on
```

The port FF card is named after the front panel in use. Under an
Altair panel it is **Sense switches**: IN FF reads them and nothing
answers OUT FF. Under the IMSAI or Z-1 panel, or with `CPA = on` and
no graphical panel, it is **Programmed I/O**: the sense switches in
and the PROGRAMMED OUTPUT lights out. Either way it is the one port
the front panel uses. Front panel display and Disk activity display
(`FRONTPANEL = on`, `DISKVIEW = on`) are links to companion programs,
not boards, so they own no ports and show only their status.

After the card list, one line per port that more than one card
decodes. On a real S-100 bus every selected board sees an `OUT`, and an
`IN` returns the wire-AND of every board driving the bus; the emulator
does the same.

```
  shared 02: IMSAI SIO-2, Cromemco TU-ART 0A  [OVERLAP]
  shared 40: Cromemco SDI, Cromemco bank  [by design]
```

`[by design]` means the cards declare the port shared, as Cromemco
bank select on 40h is. `[OVERLAP]` is a configuration clash; cpmemu also
prints a `bus:` warning for it at startup, and still runs the machine.

`CA` alone is ambiguous (CARDS vs CART); type `CARD`, `CARDS`,
or `CART` as appropriate.

#### `CART` — show the sound-player's cart

```
CART       ask the running sound-player to describe its cart
```

Sends a `CART_QUERY` frame to the sound-player and prints the
returned slot table — slot index, format (MIDI / SID / WAV), and
filename. Use after a fresh boot to confirm which songs are
addressable; pair with `MON> OU 80 1n` to play slot `n`.

Synchronous (blocks up to ~500 ms for the reply). If the player
isn't reachable, prints `(no response from sound-player)` and
returns. `NOW_PLAYING` / `NOW_STOPPED` frames that arrive in the
same window are still dispatched so the bus state register stays
accurate.

```
MON> CART
SOUND cart: 7 slot(s) loaded
  slot  0  MIDI  0.mid
  slot  1  SID   1.sid
  slot  2  SID   2.sid
  slot  3  SID   3.sid
  slot  4  SID   4.sid
  slot  5  SID   5.sid
  slot  6  SID   6.sid
```

#### `MODEM` — list modem backends and state

```
MODEM      one line per modem instance with its current state
```

Iterates every `modem:` backend currently wired into a SIO-2 or
88-2SIO channel (multiple modems are supported — one per channel).
For each, prints the backend's URL form, current mode, listen-port
binding (if `listen=` was configured), peer connection state, the
`S0` auto-answer ring count, phonebook size, and the byte queue
depth from the modem to the DTE (RING strings, AT echoes, result
codes that haven't yet been read by the SIO channel).

`MO` alone matches `MODE` (the CPU-personality switch); type the
full word `MODEM` to disambiguate.

This command only reports state. For how to set up a modem, dial out,
take incoming calls, the supported AT commands and the phonebook, see
[MODEM_CARD.md](MODEM_CARD.md).

With the `comms` profile, idle and then with a call ringing in
(`RING` is waiting to be read):

```
MON> MODEM
  modem #0  modem:listen=2323,rate=2400  mode=COMMAND  listen=2323  S0=0  phonebook=7  queued=0
MON> MODEM
  modem #0  modem:listen=2323,rate=2400  mode=RINGING  listen=2323  S0=0  phonebook=7  queued=8
```

During a call `mode=DATA` and a `peer=` field appear: the host and
port dialled, or `peer=(inbound)` for an answered call.

#### `APU` — show Am9511 status

```
APU        show the Am9511A status byte with decoded flags + error
```

Reads the chip's status register and prints it as raw hex plus
the decoded flag set the datasheet documents:

- `B` — busy (chip is processing the last command)
- `S` — sign of top of stack is negative
- `Z` — top of stack is zero
- `C` — carry/borrow from MSB

…followed by the error code, decoded from the four-bit error
field. Possible error names: `none`, `divide-by-zero`,
`sqrt/log of negative`, `argument too large`, `underflow`,
`overflow`.

Stack depth and last-opcode aren't printed today — peeking at
them would require reaching into the upstream chip-context
struct in `cpmemu/src/am9511/am9511.c`, which we avoid to keep
future Z80pack re-syncs as a clean drop-in.

When `APU = off` in the active config, this prints `APU: not
installed (APU = off in config)` instead.

```
MON> APU
  APU  ports: A2 (data) A3 (status / command)
  status: 00  flags: ----  error: none
```

After an operation that overflowed, the status byte has the error
field set, for example `status: 02 ... error: overflow`.

#### `DCDD` — Altair 88-DCDD floppy controller

```
DCDD                       list all 4 drives + the PATH= prefix
DCDD DIR                   list the mountable images in the PATH= folder
DCDD x                     show one drive (x = A..D)
DCDD MOUNT x <file>        mount <file> as drive x
DCDD UNMOUNT x             unmount drive x
```

Runtime mount management for the Altair 88-DCDD card (see
[ALTAIR_FDC.md](ALTAIR_FDC.md) for the card design). The card
claims ports 08-0A unconditionally when enabled; this command
manages which disk image each of the four drive slots holds.
`DCDD` only appears in `HELP` and is accepted when the DCDD card
is enabled (`DCDD = on`); otherwise typing it returns `?`.

The bare `DCDD` form lists every slot and the configured `PATH=`
prefix from the `[DCDD]` section of the active CNF / state file.
Mounted drives show the image filename relative to PATH= (e.g.
`cpm48k.dsk` rather than `D:\…\disks\DCDD\cpm48k.dsk`); unmounted
slots show `<unmounted>`. `DCDD DIR` lists the disk images available
in that `PATH=` folder — the candidates for `DCDD MOUNT`.

`DCDD MOUNT` accepts either a bare filename (joined with the
configured PATH= prefix) or a path with separators (used as-is).
Only canonical 77-track 8" floppy images are accepted; anything
else is rejected with `illegal disk image format`. After a
successful MOUNT or UNMOUNT, the persisted state file
(typically `DCDD.disks.cnf` next to the active profile) is
rewritten automatically — the mount survives a cpmemu restart.

Hot-swapping a disk under a running CP/M will confuse the BIOS;
warm-boot with Ctrl-C at the `A>` prompt to refresh after a
MOUNT or UNMOUNT.

With the `altair` profile (`...` shortens the path):

```
MON> DCDD
  PATH=...\profiles\..\disks\DCDD\
  drive A: cpm48k.dsk (77 tracks)
  drive B: <unmounted>
  drive C: <unmounted>
  drive D: <unmounted>

MON> DCDD MOUNT B wordstar.dsk
  drive B: wordstar.dsk (77 tracks)
  (warm-boot CP/M with Ctrl-C at A> to refresh)

MON> DCDD UNMOUNT B
  drive B: <unmounted>
  (warm-boot CP/M with Ctrl-C at A> to refresh)
```

#### `FIF` — internal FIF disk core

```
FIF                        list all drives (A B C D I)
FIF DIR                    list the mountable images in the diskmap folder
FIF x                      show one drive (x = A B C D or I)
FIF MOUNT x <file>         mount <file>/<dir> as drive x
FIF UNMOUNT x              unmount drive x
```

Runtime mount management for the built-in in-process FIF disk core
(see [GUIDE.md §6](GUIDE.md) for the backend model). This command
**only appears in `HELP` and is accepted when the internal backend
is active** — i.e. `FIF = internal` in the CNF; in `fdcserver` or
`off` mode it is hidden and typing it returns `?`. (With the
`fdcserver` backend the drive map lives on the server, so it is
managed there, not from the monitor.)

The bare `FIF` form lists the five fixed drive letters with each
drive's kind and resolved image path: `DIR` for an `.unpacked`
directory, `IMG` for a raw `.DSK`/`.HDD` file, or `(unmounted)`.

`FIF DIR` lists the mountable disk *images* sitting in the diskmap's
own folder (`.unpacked` directories plus `.DSK`/`.HDD` files) — the
candidates you can hand to `FIF MOUNT`.

`FIF MOUNT` accepts a bare name (resolved relative to the
`diskmap.json`'s own directory, like a map entry) or an absolute
path (used as-is). A directory mounts as `DIR`, a regular file as
`IMG`. After a successful MOUNT or UNMOUNT the `diskmap.json` named
by `FIF_DISKMAP` is rewritten automatically, so the change survives
a restart. Images that live under the diskmap's directory are
written back **relative** (keeping the map portable); out-of-tree
images are written absolute.

Same disk-change caveat as DCDD: mounting or unmounting a drive CP/M
has already logged into can trip the disk-change (`[B1]`) halt —
change a drive letter *before* CP/M has used it, or warm-boot after.

With the `quiet` profile (`...` shortens the paths):

```
MON> FIF
FIF internal disk core:
  A:  DIR  ...\profiles\..\disks\FIF/qpm22d01.unpacked
  B:  DIR  ...\profiles\..\disks\FIF/comms.unpacked
  C:  DIR  ...\profiles\..\disks\FIF/music.unpacked
  D:  DIR  ...\profiles\..\disks\FIF/SDI-Mandel.unpacked
  I:  DIR  ...\profiles\..\disks\FIF/hd-mbasic.unpacked

MON> FIF UNMOUNT B
B: unmounted

MON> FIF MOUNT B comms.unpacked
  B:  DIR  ...\profiles\..\disks\FIF/comms.unpacked

MON> FIF DIR
FIF disk images in ...\profiles\..\disks\FIF:
  blox5.unpacked\
  comms.unpacked\
  ...
  xybasic.unpacked\
  15 image(s)
```

#### `CFDC` — Cromemco 16FDC floppy controller

```
CFDC                       list all 4 drives (A B C D) + the disks dir
CFDC DIR                   list the mountable images in the disks dir
CFDC x                     show one drive (x = A B C D)
CFDC MOUNT x <file>        mount <file> (a bare filename) on drive x
CFDC UNMOUNT x             unmount drive x
```

Runtime mount management for the Cromemco 16FDC — the counterpart to
`DCDD`/`FIF` for the CDOS / Cromemco CP/M machines. **Only appears in
`HELP` and is accepted when the CFDC card is enabled** (`CFDC = on`);
otherwise it is hidden and typing it returns `?`.

`MOUNT` takes a **bare filename** that lives in the card's disks
directory (`CFDC_DISKS_DIR`) — the 16FDC re-opens images by name on
every access, so a swap takes effect immediately.

**Mounts persist** (like `DCDD`/`FIF`): the Cromemco profiles keep their
drive mounts in a dedicated `CFDC.disks.cnf` (cromemco/z1) or
`CFDC.disks-cdos.cnf` (cdos) that they `INCLUDE`, and every
`MOUNT`/`UNMOUNT` rewrites that file, so the change survives a restart.
If instead the `CFDC_DISKS_DIR` / `CFDC_DRIVE_*` keys are left mixed into
a larger profile, cpmemu can't safely rewrite it — the mount then works
in memory only and warns that it won't persist (move the keys into a
dedicated `CFDC.disks.cnf` and `INCLUDE` it to fix).

Same disk-change caveat: CDOS / CP/M caches the directory, so after a
`MOUNT`/`UNMOUNT` on a drive the OS has already used, **warm-boot**
(Ctrl-C at the `A.`/`A>` prompt) so it re-reads the new disk.

With the `cromemco` profile:

```
MON> CFDC
  disks dir=...\profiles\..\disks\CFDC
  drive A: cpm22.dsk
  drive B: <unmounted>
  drive C: <unmounted>
  drive D: <unmounted>

MON> CFDC MOUNT B cdos236_8.dsk
  drive B: cdos236_8.dsk
  (warm-boot with Ctrl-C at the OS prompt to re-read)
```

#### `TARBELL` - Tarbell 1011D floppy controller

```
TARBELL                    list all 4 drives (A B C D) + the disks dir
TARBELL DIR                list the mountable images in the disks dir
TARBELL x                  show one drive (x = A B C D)
TARBELL MOUNT x <file>     mount <file> (a bare filename) on drive x
TARBELL UNMOUNT x          unmount drive x
```

Runtime mount management for the Tarbell 1011D of the `altair-vdm` and
`altair-vdm14` profiles, the same as `CFDC`. The shortest form is `TAR`.
**Only appears in `HELP` and is accepted when the card is enabled**
(`TARBELL = on`); otherwise typing it returns `?`.

`MOUNT` takes a bare filename in `TARBELL_DISKS_DIR`; the card opens the
image for each sector, so a swap takes effect at once. Mounts persist in
the profile's dedicated `TARBELL.disks.cnf` (`TARBELL14.disks.cnf` for
`altair-vdm14`), which every `MOUNT`/`UNMOUNT` rewrites. Warm-boot
(Ctrl-C at the `A>` prompt) after changing a disk CP/M has already used.

With the `altair-vdm` profile:

```
MON> TARBELL
  disks dir=...\profiles\..\disks\TARBELL
  drive A: cpm22-vdm.dsk
  drive B: vdm-stuff.dsk
  drive C: <unmounted>
  drive D: <unmounted>
```

#### `TAPE` - CUTS cassette tapes

```
TAPE                       both units: tape, position, motor, PLAY or REC
TAPE n                     one unit (n = 1 or 2)
TAPE n LOAD <file>         put a tape in unit n, rewound
TAPE n NEW <file>          put a new blank tape in unit n (the file must not exist)
TAPE n EJECT               take the tape out (written back if recorded on)
TAPE n REWIND              wind to the start
TAPE n POS <secs>          wind to a time, in seconds
TAPE n PLAY                the recorder's PLAY button (releases REC)
TAPE n RECORD              the REC button (refused for a write-protected tape)
```

The two recorders on the Processor Technology CUTS card of the
`altair-vdm` profile. The shortest form is `TAP`. **Only appears in
`HELP` and is accepted when the card is enabled** (`CUTS = on`).

A `<file>` without a folder is looked for in `CUTS_TAPES` (by default
the `tapes` folder beside cpmemu), and `.svt` is added when it has no
extension. The tape moves only while the card has that unit's motor on;
`REWIND` and `POS` wind it by hand. With REC pressed and the motor on,
the tape that passes the head is recorded over. A tape recorded on is
written back to its file on `EJECT`, on the next `LOAD`/`NEW`, in a
snapshot and when cpmemu exits. The speed line shows the card's speed
latch, which CUTER sets only while a tape runs.

```
MON> TAPE 1 NEW mytape
  unit 1: mytape  0.0 s of 0.0 s  motor off  PLAY
MON> TAPE 1 RECORD
  unit 1: mytape  0.0 s of 0.0 s  motor off  REC
MON> TAPE
  tapes dir=...\tapes
  unit 1: mytape  8.7 s of 8.7 s  motor off  REC  changed
  unit 2: empty
  speed 1200 bps (real), UART status A7
```

#### `SAVE` / `RESTORE` — snapshot CPU + RAM to/from a folder

```
SAVE folder                  snapshot current state to folder/
RESTORE folder               restore CPU + RAM from a prior snapshot
```

Writes the current emulator state to a folder (existing contents
overwritten). The folder itself is created if absent, but not its
parents: `SAVE snapshots/checkpoint` fails with `? save failed` unless
`snapshots` already exists. A snapshot holds the Z80 register file, the
full 64 K of bank-0 RAM, the MMU's extra banks, and the state of each
card that supports snapshots: the SIO-2 and 88-2SIO serial cards, the
CP-A switches, the 88-DCDD, Dazzler, SDI, D+7A and sound card. Other
cards (the FIF, 16FDC and APU among them) are not saved.

The folder contains:
- `manifest.txt` — snapshot version, cpmemu version, timestamp, card list
- `cpu.bin` — 38-byte register dump, explicit little-endian
- `ram.bin` — 65,536-byte raw memory dump
- `mmu.bin` — MMU bank select plus any non-empty extra banks
- `card-<NAME>.bin` — one per card in the manifest's list (e.g.
  `card-IMSAI SIO-2.bin`)

Path is relative to cpmemu's working directory or absolute. The
`SAVE` form requires at least the `SA` prefix; `RESTORE` needs
`REST` (the shorter prefixes collide with `RESET` / `REGISTER`).

Snapshots are intended for debug-session resume, regression tests
(known-state → run → compare), and bug-repro sharing. They are not
intended to bridge mismatched ROM / disk-image configurations —
if you restore against a different ROM than the snapshot was taken
with, the snapshot's ROM bytes overwrite the new ROM and behaviour
gets confusing fast.

With `11 22 33` at 1000 and PC at 0100:

```
MON> SAVE checkpoint
Saved snapshot to checkpoint/
MON> DE 1000 41 42 43          (modify RAM after the snapshot)
MON> EX 1000 +3
1000: 41 42 43                                          ABC
MON> RESTORE checkpoint
Restored snapshot from checkpoint/
CPU: PC=0100 SP=FFFF cycles=0
MON> EX 1000 +3                (modifications gone, original RAM back)
1000: 11 22 33                                          ."3
```

#### `DISK` — disk activity

```
DISK            drives, heads, the last 16 accesses, totals
DISK n          the last n accesses (up to 256)
```

For each disk controller whose disks are inside cpmemu (`FIF = internal`,
88-DCDD, 16FDC, WDI-II): its drives with geometry, image and head
position, then the most recent sector reads and writes, then running
totals on the last line. The same record feeds the disk-display window.
`DI` is DISASS, so type the whole word.

With the `quiet` profile, before CP/M has touched a disk:

```
MON> DISK
IMSAI FIF (internal)
  Drive  Kind        Cyl Hd Sec  Size  Head  Image
  A:     8" SSSD      77  1  26   128     -  qpm22d01.unpacked
  B:     8" SSSD      77  1  26   128     -  comms.unpacked
  C:     8" SSSD      77  1  26   128     -  music.unpacked
  D:     8" SSSD      77  1  26   128     -  SDI-Mandel.unpacked
  I:     hard disk   255  1 128   128     -  hd-mbasic.unpacked
No accesses yet.
Totals: 0 reads, 0 writes, 0 formats, 0 head moves
```

A count over 256 is refused with `? DISK [n]  (n = 1-256)`.

#### `TIMING` — real-drive disk timing

```
TI              show it: FIF timing on / off
TI ON           seeks, head load and rotation take real time
TI OFF          back to instant disks
```

IMSAI FIF with `FIF = internal` only (profile key `FIF_TIMING`). Safe at
any moment: switching off finishes a pending sector at once. Changes the
running machine, not the profile.

```
MON> TI
FIF timing off
MON> TI ON
FIF timing on
```

---

## 7. Walkthroughs

### 7.1 Boot CP/M

The emulator ships configured to load MEMON/80 at F800. From a fresh
start:

```
*** MONITOR ***
Z80 STOPPED at PC=0000
0000  00           NOP
MON> GO F800

Memon/80 2.6 by M.Eberhard
RAM: F78F
>BO                      ← MEMON's boot command
... CP/M loads ...
A>
```

To start MEMON/80 without stopping at `MON>` first, add to CPMEMU.CNF
(you still type `BO` at its `>` prompt):

```
AUTOSTART = F800
```

That's the IMSAI/FIF default (`GO F800` → `BO`). The other shipped machine
profiles boot from a different ROM address, since `GO <addr>` is just the
front-panel "Address switches + EXAMINE + RUN":

| Profile | Boot |
|---|---|
| default / IMSAI-FIF | `GO F800` then `BO` |
| `altair` | `GO F800` (ALTMON) then `*BOOT` — `altair63k`: `GO FF00` |
| `cromemco` | `GO C000` (16FDC RDOS → CP/M 2.2) |
| `cdos` | auto-boots to the CDOS `A.` prompt (RDOS 3.08 + `CROMEMCO_BANK`) |
| `cromix` | auto-boots Cromix; answer device `2`/`0`, date/time, `Login: system` → `# ` shell (RDOS 3.08 + `CROMEMCO_BANK` + `WDI`) |
| `z1` (Cromemco Z-1) | `GO C000` boots CP/M · `GO E000` = the ZM1 chassis monitor |

RDOS boots (`cromemco`, `cdos`, `cromix`, `z1`) pause a few seconds on "Preparing to boot …
Standby" before `A>` — normal, not a hang. See **GUIDE.md §3** for the full
per-machine table.

### 7.2 Deposit a tiny program and step it

A CP/M TPA program that loads 0x42, increments it, writes to the LEDs,
and halts:

```
MON> DE 0100 3E 42 3C D3 FF 76
MON> DI 0100 +4
0100  3E 42        LD A,42
0102  3C           INC A
0103  D3 FF        OUT (FF),A
0105  76           HALT
MON> NE 0100
Single-step: SPACE = next, K = set switches, ESC = exit
<Current Registers>              PC=0100 SP=FFFF A=00 F=00(--------) BC=0000 DE=0000 HL=0000
0100  3E 42        LD A,42       PC=0102 SP=FFFF A=42 F=00(--------) BC=0000 DE=0000 HL=0000
0102  3C           INC A         PC=0103 SP=FFFF A=43 F=00(--------) BC=0000 DE=0000 HL=0000
0103  D3 FF        OUT (FF),A  [LEDs ■·■■■■··][BC]
  PC=0105 SP=FFFF A=43 F=00(--------) BC=0000 DE=0000 HL=0000
0105  76           HALT          PC=0105 SP=FFFF A=43 F=00(--------) BC=0000 DE=0000 HL=0000 [HALTED]
MON>
```

(SPACE four times. This needs a port FF card, `CPA = on` or
`FRONTPANEL = on`; without one the `OUT` prints no LED bar.)

At the `OUT` step you can see the LED bar update: `43` = `01000011`
binary, so the LEDs *dark* are bits 6, 1, 0 and the *lit* LEDs are
everything else — `BC` = `10111100`, the hex the bar shows.

### 7.3 Find every `CALL FD59` in MEMON/80 and break on the first

`FD59` is MEMON/80's print-a-message routine: the text to print sits
right after the `CALL`. It is the most-called routine in the ROM, and
its first caller, at `F844`, prints the sign-on banner.

This needs MEMON/80 loaded at `F800`-`FEDB`. The IMSAI profiles
(`default`, `quiet`, ...) already load it with `ROM =`. To try it on a
bare machine, start cpmemu with just the ROM. From the folder that
holds `cpmemu.exe`:

```
cpmemu.exe --no-config --rom rom\memon80.hex
```

That stops at `MON>` with PC=0000. Then:

```
MON> SE F800 FEDB CD 59 FD
F844 F86E F8C9 F8E3 F908 FA5A FA70 FA9B
FB08 FB16 FB3A FB66 FC1C FC25 FC2E FC7F
FC92 FCF5 FD07 FD90 FE1F
21 matches
MON> BR F844
MON> GO F800
*** MONITOR ***
Z80 STOPPED at PC=F844
F844  CD 59 FD     CALL FD59
MON> REG
PC=F844 SP=F7AE  A=4B F=A3(S-5---NC)  BC=B400 DE=0000 HL=F78F
IX=0000 IY=0000  AF'=0000 BC'=0000 DE'=0000 HL'=0000
I=00 R=5B IM=0 IFF1=0 IFF2=0
MON> ST                       ← step into the call
F844  CD 59 FD     CALL FD59     PC=FD59 SP=F7AC A=4B F=A3(S-5---NC) BC=B400 DE=0000 HL=F78F
MON> GO                       ← finish execution: the banner prints

Memon/80 2.6 by M.Eberhard
RAM: F78F
>
```

`SP` dropped by 2 on the step: the `CALL` pushed its return address,
`F847`, which is where the banner text starts.

### 7.4 Save a chunk of RAM to a HEX file and reload it

```
MON> FI 2000 20FF A5          ← pattern-fill 256 bytes
Filled 2000-20FF, 256 bytes
MON> WR 2000 20FF pattern.hex
Wrote 2000-20FF (256 bytes) to pattern.hex
MON> FI 2000 20FF 00          ← wipe
Filled 2000-20FF, 256 bytes
MON> LOA pattern.hex
Loaded 2000-20FF, 256 bytes
MON> EX 2000 +16
2000: A5 A5 A5 A5 A5 A5 A5 A5  A5 A5 A5 A5 A5 A5 A5 A5  ................
```

### 7.5 Protect a region while debugging

If a piece of code is mis-writing into your data area, make the area
read-only to catch the culprit:

```
MON> FI 3000 33FF 5A          ← seed known values
MON> PR 3000                  ← 3000-33FF now protected
MON> PR
protected blocks:
  3000-33FF
MON> GO F800
                              ← runaway code hits a protected byte
```

The write is silently dropped — the LEDs won't flicker, but the data
stays intact. When you break back in and dump the region, the values
will still be `5A`.

### 7.6 Poke the DATA switches from a debugger stop

A CP/M program is stuck in a `JR NZ,LOOP; IN A,(FF); CP 42; JR NZ,LOOP`
waiting for switch value `42`. Break in, set switches, continue:

```
MON>                          ← user pressed Ctrl-\ during run
*** MONITOR ***
Z80 STOPPED at PC=1208
1208  DB FF        IN A,(FF)
MON> KE 42
MON> GO
                              ← program moves past the poll
```

---

## 8. Reference

### 8.1 Command summary

Commands are verb words; the **minimum prefix** is shown in
`[brackets]`. For most commands two characters suffice. Three prefixes
are ambiguous and need more (`RES`, `REG` and `REST`; `CART` and
`CARD`/`CARDS`; `LOA`, `LOG` and `LOGI` for `LOAD`, `LOG` and `LOGIO`),
and `APU`, `FIF`, `DISK` and `MODEM` ask for more letters too. `Q`,
`H`, and `?` are accepted as one-character forms.

A command line holds up to 255 characters. Typing past that rings the
bell; Enter then prints `? line too long` and runs nothing, so a cut-off
command never runs.

#### Execution

| Command | Min | Forms | Purpose |
|---|---|---|---|
| `GO` | `[GO]` | `GO`, `GO xxxx` | Run / resume CPU |
| `RESET` | `[RES]` | `RESET` | Reset CPU + all S-100 cards |
| `STEP` | `[ST]` | `ST`, `ST +nn` | Step nn instructions (non-interactive) |
| `NEXT` | `[NE]` | `NE`, `NE xxxx` | Interactive single-step |
| `BREAK` | `[BR]` | `BR`, `BR xxxx`, `BR -xxxx`, `BR -` | Breakpoints |
| `IRQ` | `[IR]` | `IRQ`, `IRQ nn` | Raise maskable interrupt |
| `NMI` | `[NM]` | `NMI` | Raise non-maskable interrupt |

#### Memory

| Command | Min | Forms | Purpose |
|---|---|---|---|
| `EXAMINE` | `[EX]` | `EX`, `EX xxxx`, `EX +nn`, `EX xxxx +nn`, `EX ssss eeee` | Examine / dump memory |
| `DEPOSIT` | `[DE]` | `DE xxxx vv...`, `DE vv...` | Deposit bytes |
| `FILL` | `[FI]` | `FI ssss eeee vv` | Fill range |
| `COPY` | `[CO]` | `CO ssss eeee dddd` | Copy range (memmove-safe) |
| `SEARCH` | `[SE]` | `SE ssss eeee v...` | Search for byte pattern |
| `LOAD` | `[LOA]` | `LOA file` | Load Intel HEX into RAM |
| `WRITE` | `[WR]` | `WR ssss eeee file` | Write Intel HEX from memory |
| `PROTECT` | `[PR]` | `PR`, `PR xxxx`, `PR -xxxx`, `PR -` | 1K write protect |

#### CPU state

| Command | Min | Forms | Purpose |
|---|---|---|---|
| `REGISTER` | `[REG]` | `REG`, `REG reg val` | Show / set registers |
| `DISASS` | `[DI]` | `DI`, `DI xxxx`, `DI +nn`, `DI xxxx +nn`, `DI ssss eeee` | Disassemble |
| `MODE` | `[MO]` | `MO`, `MO Z80`, `MO 8080 [NOP\|TRAP]` | CPU personality (Z80 / 8080) |
| `CLOCK` | `[CL]` | `CL`, `CL n` | Show / set CPU clock (n in **decimal** MHz; 0 = unlimited) |

#### I/O & front panel

| Command | Min | Forms | Purpose |
|---|---|---|---|
| `INP` | `[IN]` | `IN pp` | Input from I/O port |
| `OUTP` | `[OU]` | `OU pp vv` | Output to I/O port |
| `KEY` | `[KE]` | `KE`, `KE vv` | CP-A DATA switches |
| `PORTS` | `[PO]` | `PO`, `PO R`, `PO W`, `PO C` | Last value read / written on every port |
| `BPIO` | `[BP]` | `BP`, `BP {R\|W} pp [v..]`, `BP -pp`, `BP -` | I/O breakpoints (stop on an IN / OUT) |
| `LOGIO` | `[LOGI]` | `LOGIO`, `LOGIO pp file`, `LOGIO CLOSE [pp]` | Log every byte written to port pp to a file |

#### System

| Command | Min | Forms | Purpose |
|---|---|---|---|
| `CARDS` | `[CARD]` | `CARD` | List registered S-100 cards and their port claims |
| `CART` | `[CART]` | `CART` | Show the sound-player's cart contents |
| `MODEM` | `[MODEM]` | `MODEM` | List modem backends and their state |
| `APU` | `[APU]` | `APU` | Show Am9511 status byte (flags, error code) |
| `DCDD` | `[DC]` | `DC`, `DC DIR`, `DC x`, `DC MOUNT x file`, `DC UNMOUNT x` | DCDD floppy list-images / mount / unmount / status (shown only when the DCDD card is enabled) |
| `FIF` | `[FIF]` | `FIF`, `FIF DIR`, `FIF x`, `FIF MOUNT x file`, `FIF UNMOUNT x` | Internal FIF disk list-images / mount / unmount / status (shown only when `FIF = internal`) |
| `CFDC` | `[CF]` | `CFDC`, `CFDC DIR`, `CFDC x`, `CFDC MOUNT x file`, `CFDC UNMOUNT x` | Cromemco 16FDC list-images / mount / unmount / status; persists to `CFDC.disks.cnf` (shown only when `CFDC = on`) |
| `TAPE` | `[TAP]` | `TAP`, `TAP n`, `TAP n LOAD file`, `TAP n NEW file`, `TAP n EJECT`, `TAP n REWIND`, `TAP n POS s`, `TAP n PLAY`, `TAP n RECORD` | CUTS cassette units: show / load / record / wind (shown only when `CUTS = on`) |
| `TARBELL` | `[TAR]` | `TAR`, `TAR DIR`, `TAR x`, `TAR MOUNT x file`, `TAR UNMOUNT x` | Tarbell 1011D list-images / mount / unmount / status; persists to `TARBELL.disks.cnf` (shown only when `TARBELL = on`) |
| `DISK` | `[DISK]` | `DISK`, `DISK n` | Disk controllers' drives, head positions, the last n (16) sector accesses and totals |
| `TIMING` | `[TI]` | `TI`, `TI ON`, `TI OFF` | Show / switch real-drive disk timing (IMSAI FIF with `FIF = internal` only) |
| `SAVE` | `[SA]` | `SA folder` | Snapshot CPU + RAM to folder |
| `RESTORE` | `[REST]` | `REST folder` | Restore CPU + RAM from folder |
| `TRACE` | `[TR]` | `TR`, `TR file`, `TR -` | Trace on/off |
| `LOG` | `[LOG]` | `LOG`, `LOG n`, `LOG name [n]` | Show the background-message log, or a companion's |
| `WELCOME` | `[WE]` | `WE`, `WELCOME` | Show the profile's welcome text again |
| `QUIT` | `[Q]` | `Q`, `QU`, `QUIT` | Quit emulator |
| `HELP` | `[H]` | `H`, `?`, `HE`, `HELP` | Help (categorized listing) |
| `DOCS` | `[DO]` | `DO`, `DO command`, `DO name` | Open the manual in your web browser (also F1) |

### 8.2 Keys

| Key | Where | Effect |
|---|---|---|
| Ctrl-\\ | any time | Enter monitor (break CP/M) |
| Ctrl-Break | any time | Exit emulator (Windows; on Linux use `QUIT`) |
| Ctrl-C | running CP/M | Passed through to CP/M |
| Backspace / Delete | `MON>` prompt | Erase one char |
| Enter | `MON>` prompt | Submit command |
| F1 | `MON>` prompt | Open the manual: `DOCS` for the word typed so far |
| SPACE | in `NEXT` | Step one instruction |
| K | in `NEXT` | Inline prompt: set switches |
| ESC | in `NEXT` | Return to `MON>` |

### 8.3 Number format

| Token | Meaning | Range |
|---|---|---|
| `xxxx`, `ssss`, `eeee`, `dddd`, `addr` | 16-bit address, hex | 0000..FFFF |
| `vv`, `pp` | 8-bit value, hex | 00..FF |
| `nn` after `+` (counts) | **decimal** count | 1 and up |
| `n` in `CL n`, `LOG n`, `DISK n` | **decimal** | 0..1000, 1..1000, 1..256 |

Addresses, bytes and ports are hex; counts are decimal. Leading zeros
optional.

### 8.4 Error messages

| Message | Meaning |
|---|---|
| `?` | Syntax error, unknown register, or unparseable token |
| `? value` | Byte too big for target, IM out of 0..2, IFF not 0/1 |
| `? overflow` | Operation would run past address FFFF |
| `? no bp` | `BR -xxxx` where no breakpoint was set |
| `? not protected` | `PR -xxxx` where no protect was active |
| `? cannot open file` | `WRITE` couldn't create the file |
| `? cannot open trace file` | `TRACE` couldn't create the file |
| `? cannot open <file>` | `LOGIO` couldn't create the file |
| `? load failed` | `LOAD` couldn't open or parse the HEX file (details on the line above, e.g. `hex_load: cannot open 'x.hex'`) |
| `? empty hex` | `LOAD` loaded zero bytes |
| `? write error` | `WRITE` failed mid-write |
| `? save failed` / `? restore failed` | `SAVE` / `RESTORE` couldn't write / read the folder (details on the line above) |
| `? too many` | Deposit/search list over 128 bytes (more than fits on a line anyway) |
| `? too many values (max 16)` | `BPIO` given more than 16 values |
| `? line too long (at most 255 characters)` | The command line was over 255 characters; nothing ran |
| `? N bytes skipped (protected)` | `DEPOSIT`/`FILL`/`COPY`/`LOAD` hit ROM or protected bytes |

---

*CPMEMU monitor — Neil Breeden, 2026.*
