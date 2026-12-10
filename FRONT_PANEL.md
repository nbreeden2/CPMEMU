# CPMEMU Graphical Front Panel - Design Specification

A graphical front panel for cpmemu: the IMSAI 8080 CP-A first, then the
Altair 8800 and the Cromemco Z-1. You see the address, data and status
lights glow as the program runs, and you can use the toggles to examine,
deposit, step, run and reset the machine. The drawing code and the panel
artwork come from z80pack's FrontPanel library, ported to SDL3. The panel
runs as its own program, like the Dazzler and SDI displays, and cpmemu
feeds it over a local TCP connection.

Status: all five phases done 2026-11-14 (frontpanel-display standalone,
lights from cpmemu, switches and power, Altair and Z-1, packaging); see
§16. Option A of the 2026-11-14
review (a full panel program, built in phases); see §16. Neil's answers
to the open questions are folded in, recorded in §17.

## Contents

1. Goals
2. Non-goals (v1)
3. What we take from z80pack
4. Architecture
5. Configuration
6. The lights
7. Bus sampling in cpmemu
8. The switches
9. Run states: RUN, STOP, MON>, power off
10. Power on, reset and RAM
11. Wire protocol
12. frontpanel-display.exe
13. Profile editor, snapshots, MCP
14. Performance and regression
15. Packaging and licensing
16. Implementation order
17. Decisions
18. References

---

## 1. Goals

- **A panel that looks and behaves like the real one.** Lights glow in
  proportion to how often each bus line is high, as on real hardware,
  rather than flickering on and off. A tight loop shows a steady pattern;
  CP/M idling at the console shows its polling loop.
- **Working toggles.** EXAMINE / EXAMINE NEXT, DEPOSIT / DEPOSIT NEXT,
  RUN / STOP, SINGLE STEP, RESET / EXT CLR and POWER, with the 16
  address/data toggles. You can toggle in a program, as on the real
  machine.
- **The sense switches are the real thing.** The high eight toggles are
  what a program reads with `IN FFh` (Kill the Bit, RDOS boot options).
  They stay in step with `MON> KEY` and the `SWITCHES` key.
- **The programmed-output lights** show what the program writes to port
  FFh (the CP-A card's 8212). They replace the `[LEDs ...]` line on the
  console while a panel is connected.
- **Power behaves like the real thing.** POWER off darkens the panel and
  holds the CPU. POWER on is a true power-on: RAM wakes up holding
  random data rather than zeros, every card resets, and the CPU starts
  at its power-on jump (`AUTOSTART`) or waits at 0000.
- **Three models from one program:** IMSAI 8080, Altair 8800, Cromemco
  Z-1. A model is a folder of data (layout, textures, sounds), so adding
  one, or your own reproduction's artwork, needs no code.
- **It costs nothing when it's not connected.** With no panel, cpmemu
  runs at today's speed, and ZEXALL still passes.

## 2. Non-goals (v1)

- **Mid-instruction effects.** The real CP-A steps one machine cycle per
  press, and so do the lights (§8.3), but the CPU core still runs whole
  instructions: an instruction's effects land on its first press.
- **Bus-level power-on jump.** Real CPU cards force NOPs, or a forced
  JMP, onto the bus after reset. We emulate the result with `AUTOSTART`
  (§10.2) rather than the bus traffic.
- **Real DMA.** cpmemu has no DMA masters, so HOLD stays dark.
- **Driving a physical front panel or a real IMSAI.** (The tek-display
  `--serial` precedent shows how it could be done later.)
- **A web panel.** z80pack's web front-end is only a console and
  printer page, so it gives us nothing to reuse here.
- **Starting cpmemu from the panel.** The panel is a display that
  cpmemu connects to, like dazzler-display. Its POWER switch powers the
  emulated machine off and on (§8.5); it never starts or ends cpmemu.

## 3. What we take from z80pack

From github.com/udo-munk/z80pack (reviewed at 91fd28e, June 2025):

| Part | Where | Size | How we use it |
|---|---|---|---|
| FrontPanel library | `frontpanel/` | ~7,400 lines C | Ported to SDL3 inside frontpanel-display (§12). |
| IMSAI panel | `imsaisim/conf_2d`, `conf_3d` | ~0.9 MB | As-is: `panel.conf`, JPEG textures (1024 and 1600 wide), switch-click WAVs. |
| Altair panel | `altairsim/conf` | ~0.8 MB | As-is. |
| Cromemco Z-1 panel | `cromemcosim/conf_2d`, `conf_3d` | ~0.9 MB | As-is. |
| Panel behaviour | `imsaisim/srcsim/simctl.c` (550 lines), `altairsim/...` (616), `cromemcosim/...` | | Reference only. It's tied to z80pack's CPU loop, so we rewrite the logic against ours (§8, §9). |

The library reads a `panel.conf` that names every light and switch
(`LED_ADDR_00`..`15`, `LED_DATA_00`..`07`, `LED_STATUS_00`..`07`,
`LED_DATOUT_00`..`07`, `LED_RUN`, `LED_WAIT`, `LED_INTEN`, `LED_HOLD`,
`SW_00`..`15`, `SW_EXAMINE`, `SW_DEPOSIT`, `SW_RESET`, `SW_RUN`,
`SW_STEP`, `SW_PWR`, plus `LED_PROT` / `SW_PROTECT` / `SW_AUX` /
`SW_INT` on the Altair). Lights and switches are attached to program
variables by name:

- `fp_bindLight8/16(name, &var, bit)` attaches a light to one bit;
- `fp_bindLightfv(name, &float)` attaches a light to a brightness value,
  which is the call we need (§6);
- `fp_bindSwitch16` and `fp_addSwitchCallback` attach the toggles.

Licensing: the library and the panel files carry John Kichury's notice
("freely distributable free of charge ... the above copyright notice must
be included"); the SDL2 work is Thomas Eberhardt's under the same terms;
the rest of z80pack is MIT. That suits our licensing stance. The notice
says "the software and data", and the data includes the photo textures,
so they ship too (§17, D1).

## 4. Architecture

```
 cpmemu.exe                                  frontpanel-display.exe
 +---------------------------+   TCP         +---------------------------+
 | cpu.c / memory.h          |  127.0.0.1    | FrontPanel lib (SDL3 + GL)|
 |   bus hook (§7) --------+ |  :13785       |   panel.conf + textures   |
 | panel.c                 | | ------------> |   lights <- LIGHTS frames |
 |   light accumulators  <-+ |  LIGHTS 30Hz  |   toggles -> SWITCH events|
 |   run state (§9)          | <------------ |                           |
 |   switch logic (§8)       |  SWITCH       | model (from HELLO):       |
 | port FF (CP-A = the panel)|               |   imsai|altair|cromemco   |
 +---------------------------+               +---------------------------+
```

- **frontpanel-display.exe listens; cpmemu connects**, and quietly
  reconnects whenever the display is (re)started. dazzler-display and
  sdi-display work the same way (non-blocking connect, warn once per
  disconnect). Closing the panel window doesn't stop cpmemu.
- **Port 13785** (127.0.0.1). It's free: 13780 and 13781 appear only as
  examples in CPMEMU.CNF comments.
- **cpmemu keeps all the machine logic.** What examine and deposit
  mean, the run state, and the light brightness are all decided in
  cpmemu (new module `panel.c`). The display just draws what it's told
  and reports what you click. That keeps the display as simple as
  dazzler-display, and means any future client (a real panel, a web page)
  speaks the same protocol.
- **The model comes from the profile** (§5). cpmemu sends it in its
  hello, and the display loads that panel, so one display serves every
  profile.

## 5. Configuration

A new descriptor card, `FRONTPANEL`, with no bus ports (decode NONE), so
the profile editor shows it with no editor changes:

| Key | Values | Default | Meaning |
|---|---|---|---|
| `FRONTPANEL` | on / off | off | Connect to a front-panel display. |
| `FRONTPANEL_MODEL` | imsai / altair / cromemco | imsai | Which panel the display draws. |
| `FRONTPANEL_DISPLAY` | host:port | 127.0.0.1:13785 | Where frontpanel-display listens. |
| `FRONTPANEL_FPS` | 10-60 | 30 | Light frames per second sent. |

**Port FF: one front panel, never two.** On a real IMSAI the CP-A board
*is* the front panel: its 8212 holds both the sense switches and the
programmed-output latch. So `FRONTPANEL` and `CPA` are one device on the
bus, not two cards that could disagree:

| Profile says | Port FF `IN` (sense switches) | Port FF `OUT` |
|---|---|---|
| `CPA = on` only | the switch register (`SWITCHES`, `MON> KEY`), as today | the `[LEDs ...]` console line, as today |
| `FRONTPANEL = on`, model imsai or cromemco (with or without `CPA = on`) | the panel's high toggles, A8-A15 | the panel's DATOUT lights |
| `FRONTPANEL = on`, model altair | the panel's high toggles (the Altair's sense switches are on its own panel board) | nothing: the Altair has no programmed-output lights |

With `FRONTPANEL = on`, the switch register is still the one the CP-A
snapshot, `SWITCHES` and `MON> KEY` use; the panel's toggles simply
drive it (§8.1).

**Two new SYSTEM keys** for power-on memory (§10.1):

| Key | Values | Default | Meaning |
|---|---|---|---|
| `RAM_POWERON` | zero / random | zero | What RAM holds when cpmemu starts. The panel's POWER switch always gives random. |
| `RAM_SEED` | 0-4294967295 | unset (a fresh seed each power-on) | Makes the random pattern repeatable, for tests. |

**Profiles:** no shipped profile turns the panel on for now (D7). A new
`panel.cnf` (quiet.cnf plus `FRONTPANEL = on`, a "Start the display
first" header and `FRONTPANEL_MODEL` comments for the other two models)
is the way in. Panel-enabled versions of the standard profiles will
probably join the set later.

## 6. The lights

### 6.1 What each light shows

| Light | Source while running | While stopped (WAIT) |
|---|---|---|
| A15-A0 | address of every bus cycle | address of the next opcode fetch (PC) |
| D7-D0 | data of every bus cycle | the byte at PC |
| Status (8) | status byte of every bus cycle (§7.2) | M1, MEMR and WO lit (an opcode fetch) |
| DATOUT (8) | last `OUT FFh`, active low (a 0 bit lights) | same |
| RUN | on | off |
| WAIT | off | on |
| INTE | `cpu.iff1` | same |
| HOLD | off (no DMA) | off |
| PROT (Altair) | protect bit of the cycle's address (`mem_prot_1k_is_set`) | for PC |
| 4 MHZ (Cromemco Z-1, in place of STACK) | on if the CPU clock is 4 MHz or more: `CPU_SPEED` >= 4, or 0 (unlimited); follows `MON> CLOCK` live | same |

When the CPU executes HALT with a panel connected, the machine sits as
the real one does: the status lights show HLTA and the address lights
hold PC, until an interrupt or RESET (§9). With the POWER switch off,
every light is dark.

### 6.2 Brightness

Each light's brightness for a frame is the fraction of bus cycles in that
frame during which its line was high: 0.0 is dark, 1.0 is fully lit.
cpmemu computes it (§7) and sends one byte per light (0-255) per frame.
The display binds each light with `fp_bindLightfv`. It sets the light
to brightness/255, and the library's own frame smoothing
(`fp_smoothLight`) takes care of the glow.

That's the same effect z80pack gets by calling `fp_sampleData()` on every
memory access in-process. Here the counting happens in cpmemu, and only
44 numbers per frame cross the wire.

## 7. Bus sampling in cpmemu

### 7.1 Hook points

All memory traffic already funnels through the inline `mem_read()` /
`mem_write()` in `memory.h`, and all I/O through `io_in()` / `io_out()`.
The hook goes there:

```c
extern int g_panel_active;                 /* 0 unless a panel is connected */
static inline uint8_t mem_read(uint16_t addr) {
    uint8_t v = ...existing body...;
    if (g_panel_active) panel_bus(addr, v, g_bus_status | ST_MEMR | ST_WO_N);
    return v;
}
```

- **With no panel connected, the cost is one predictable branch on a
  global** per access. §14 measures it.
- **`g_bus_status` is a hint set by cpu.c** for the few cycles that
  aren't a plain memory read or write:
  - M1 on the opcode fetch, including the prefix bytes CB / DD / ED / FD;
  - STACK in `push16` / `pop16` and for CALL, RET, RST, interrupt
    pushes and EX (SP),HL;
  - INTA on interrupt acknowledge;
  - HLTA while halted.

  The hint is cleared after each access.
- **`panel_bus()` is out of line** in panel.c, so the inline functions
  stay small.

### 7.2 Status byte

The 8080 status bits, as z80pack uses them (`simdefs.h`) and as the
IMSAI, Altair and Z-1 panels label them:

| Bit | Name | Set on |
|---|---|---|
| 7 | MEMR | memory read cycles (fetch, read, stack read) |
| 6 | INP | input cycles |
| 5 | M1 | opcode fetch |
| 4 | OUT | output cycles |
| 3 | HLTA | halt acknowledge |
| 2 | STACK | stack read or write |
| 1 | WO (active low) | 1 on reads and inputs, 0 on writes and outputs |
| 0 | INTA | interrupt acknowledge |

On the Z80 personality we emit the same 8080-style status, as the real
Z80 S-100 cards synthesise it for the panel.

**Cromemco Z-1:** the Z-1's panel puts a 4 MHZ indicator where the IMSAI
has STACK (status bit 2). STACK is an 8080 status signal, and Cromemco
never offered an 8080 CPU, so on that model bit 2 shows the clock speed
instead (§6.1). The other seven status lights are as above. z80pack's
Cromemco panel does the same (`LED_STATUS_02` is bound to its speed
flag).

### 7.3 Accumulating cheaply

For each sampled cycle, `panel_bus()` adds 1 to a counter for every set
bit among the 32 address/data/status bits, plus 1 to a total. To keep it
cheap at full speed:

- **Lookup tables:** add per-nybble count vectors from a 16-entry
  table, so a cycle is 8 vector adds rather than 32 bit tests.
- **Stride sampling:** count one cycle in N (N = 1, 2, 4 ... picked at
  run time) when the CPU runs unthrottled. Brightness is a ratio, so
  sampling changes nothing visible. At CPU_SPEED 2 or 4 MHz, N = 1 is
  cheap.
- **Equal weights:** every bus cycle counts once. Real M-cycles are 3-5
  T-states, so equal weights are within the eye's tolerance, and the
  sums need no `cpu.cycles` arithmetic.

`panel_tick()` runs once per main-loop batch, next to `s100_tick_all()`
(and during MON>, §9). When a frame is due by wall clock, it:

1. turns the counters into 0-255;
2. adds RUN, WAIT, INTE, HOLD, PROT and DATOUT;
3. sends the LIGHTS frame and clears the counters.

## 8. The switches

### 8.1 Address/data toggles (SW_00..SW_15)

- **The low eight are the data byte** for DEPOSIT.
- **All sixteen are the address** for EXAMINE.
- **The high eight are the sense switches** (`IN FFh`, §5).

The display sends the toggle word whenever a toggle moves. cpmemu stores
it, and the high byte becomes the switch register.

On connect, it's the other way round: cpmemu sends its current switch
register (from `SWITCHES`, `MON> KEY` or a snapshot), and the display
flips its high toggles to match. A boot option such as cdos's
`SWITCHES = 10` therefore survives starting the panel. `MON> KEY` also
pushes the new value to the display, so the toggles move on screen.

### 8.2 Control switches (IMSAI, Cromemco Z-1)

Every control switch is ignored while the machine is powered off.

| Switch | Up | Down | Allowed when |
|---|---|---|---|
| EXAMINE | EXAMINE: PC = address toggles; show the address and its byte | EXAMINE NEXT: PC + 1; show it | stopped, not halted |
| DEPOSIT | DEPOSIT: write the data toggles to mem[PC] | DEPOSIT NEXT: PC + 1, then write | stopped, not halted |
| RESET | RESET: hold the CPU in reset; it releases at the centre position, with PC = the power-on jump (§10.2) | EXT CLR: as RESET, plus reset every card (`s100_reset_all`) | powered on |
| RUN/STOP | RUN: go | STOP: stop at the next instruction (§9) | powered on |
| SINGLE STEP | step one machine cycle (§8.3) | the same | stopped |
| POWER | on: power-on reset (§10) | off: panel dark, CPU held (§8.5) | always |

Two rules apply to deposits and resets:

- **DEPOSIT obeys ROM and write protect**, like a CPU write, so
  `mem_write()`'s return is honoured. The real board injects the write
  on the bus, so a ROM simply ignores it.
- **RESET is a pulse.** cpu.c's `cpu_reset(0)` runs when the switch
  returns to centre, as z80pack does it.

### 8.3 SINGLE STEP

One machine cycle per press, as on the real CP-A (D3): the press
releases the CPU, and the next pSYNC, which the 8080 raises at the start
of every machine cycle, stops it again. So `IN FF` takes three presses
(opcode fetch, port byte, input cycle at FFFF), `JMP` three, `NOP` one.

The CPU core runs whole instructions, so cpmemu walks the cycles instead
(the "step walk" in `panel.c`). A press at an instruction's start runs
all of it with the hooked core recording its bus cycles, and the lights
move to its second cycle; each further press shows the next cycle; a
press past the last shows the next instruction's fetch (PC and its byte,
M1 status). Example, `0000 IN FF / OUT FF / JMP 0000`, starting at 0000:

| Press | Address | Data | Status |
|---|---|---|---|
| (start) | 0000 | DB | M1 MEMR WO |
| 1 | 0001 | FF | MEMR WO |
| 2 | FFFF | input byte | INP WO |
| 3 | 0002 | D3 | M1 MEMR WO |
| 4 | 0003 | FF | MEMR WO |
| 5 | FFFF | output byte | OUT |
| 6-8 | 0004-0006 | C3 00 00 | M1 MEMR WO, then MEMR WO |
| 9 | 0000 | DB | M1 MEMR WO |

The difference from the hardware: an instruction's effects (the OUT
lights, a memory write, PC) land on its first press, not on the press
that shows the cycle. Any other switch (EXAMINE, DEPOSIT, RESET, RUN,
POWER), or anything that moves PC (MON>, `cpu.step`), ends a walk part
way through. MON> `ST` and `cpu.step` still run a whole instruction; the
panel's STEP at the MON> prompt types `ST` only when a new instruction
is due. `panel.state` reports the walk as `step_cycle` / `step_cycles`
(0 / 0 when none). A step from a HALT does nothing until an interrupt
arrives, as on the hardware.

### 8.4 Altair differences

- **No RUN light and no DATOUT lights.**
- **PROTECT / UNPROTECT** set or clear the 1K protect bit for the block
  holding PC (`mem_prot_set_1k`/`clear_1k`), and the PROT light follows.
- **AUX is unused.**
- **`SW_INT`** is a z80pack addition (it raises an interrupt), not an
  Altair switch, so it is hidden (D5): our copy of the Altair
  `panel.conf` drops it.
- **The sense switches** are read with `IN FFh` from the panel itself,
  since they live on the Altair's own panel board (§5).
- **RUN, STOP, EXAMINE, DEPOSIT, RESET and SINGLE STEP** behave as in
  §8.2.

### 8.5 POWER

- **Off:** every light goes dark and the CPU is held: it executes
  nothing until power returns (D2). cpmemu itself keeps running:
  - the other cards stay as they are, with no reset until power on;
  - Ctrl-\ still opens MON>, which is the emulator's service port
    rather than part of the machine, so `DE`, `EX`, `DI` and the rest
    keep working;
  - closing the panel window doesn't change the power state.
- **On:** a power-on reset (§10): random RAM, every card reset, then the
  power-on jump or a wait at 0000.
- **Waking from MON>:** if the power is off, MON> `GO` or a step turns it
  back on, exactly as if you'd flipped POWER and then RUN or SINGLE STEP,
  but **without** the power-on reset (D4). The toggle flips up on
  screen, and `IN FFh` reads the panel again. The same goes for MCP
  `cpu.run` / `cpu.step`.
- **The toggle starts in the up position** when cpmemu connects, since
  the machine is already running.

## 9. Run states: RUN, STOP, MON>, power off

Today cpmemu has two states: running, and parked at the MON> prompt
(entered on Ctrl-\, a breakpoint or a HALT). The panel adds two more:

- **STOPPED** is the real machine's WAIT state: the CPU doesn't run,
  but there's no prompt either.
- **POWERED OFF** is §8.5: panel dark, CPU held.

**One path for RUN and STEP.** The panel's RUN and SINGLE STEP, MON>
`GO` and `ST`, and MCP `cpu.run` / `cpu.step` all call the same two
functions. `GO addr` and `cpu.run {pc}` set the PC first; otherwise they
are identical, including waking a powered-off panel (§8.5).

| From | Event | To |
|---|---|---|
| RUNNING | panel STOP, or control `cpu.pause` | STOPPED (event `cpu.stopped`, reason "panel" / "pause") |
| RUNNING | HALT, with a panel connected | STOPPED, HLTA lit, until an interrupt or RESET (D6) |
| RUNNING | HALT, no panel | MON> (as today) |
| STOPPED | RUN (panel, `GO`, `cpu.run`) | RUNNING |
| STOPPED | STEP (panel, `ST`, `cpu.step`) | runs one instruction (panel: one machine cycle, §8.3), stays STOPPED |
| RUNNING or STOPPED | Ctrl-\, or a breakpoint | MON> |
| MON> | RUN (`GO`, or panel RUN) | RUNNING |
| MON> | STEP (`ST`, or panel STEP) | one instruction (panel: one machine cycle), stays at MON> |
| any | panel POWER off | POWERED OFF |
| POWERED OFF | panel POWER on | power-on reset (§10), then RUNNING or STOPPED |
| POWERED OFF | RUN or STEP from MON> / MCP | power back on, no reset, then RUN or STEP |

Headless CPMEMUTK builds never connect a panel, so HALT still ends at
MON> there, as their scripts expect.

The main loop changes in three ways:

- **STOPPED skips `cpu_step()`** but still calls `s100_tick_all()`,
  `control_tick()`, `panel_tick()` and `tty_pump_stdin()`, then sleeps
  for about 5 ms.
- **The speed throttle is reset on leaving STOPPED**, as it is after
  MON>.
- **While MON> is open**, the monitor's line reader (`mon_readline` /
  `tty_rx` idle loop) also calls `panel_tick()`. The panel shows WAIT,
  and EXAMINE, DEPOSIT and STEP work at the prompt. Panel RUN ends the
  monitor as if you'd typed `GO`.

The monitor and the panel act on the same machine, so a `DE` at MON>
shows on the lights at the next frame.

Found while designing this: `cpu.pause` today raises a flag that the main
loop clears and then carries on running, so the CPU doesn't actually stay
paused. The STOPPED state fixes that as a side effect. Phase 2 checks it
against the MCP tests (`cpu_pause`, `cpu_run_until_stopped`).

## 10. Power on, reset and RAM

### 10.1 RAM wakes up random

A real machine's RAM doesn't power up as zeros. It holds random data,
or decayed traces of what was there before, depending on how long the
power was off. Most emulators zero it; we don't, when the panel's POWER
switch is used (D8).

- **Scrambled at power-on:** main RAM, the banked RAM (Z80pack MMU
  banks, Cromemco banks) and the 48KTP video pages. A Dazzler or SDI
  screen shows garbage until software clears it, as on the hardware.
- **Not scrambled:** ROM images, which are reloaded unchanged.
- **Every card** goes to its power-on state (`s100_reset_all`).
- **cpmemu's own start-up stays zero-filled by default**
  (`RAM_POWERON = zero`, §5). CPMEMUTK builds, the boot-smoke baselines,
  snapshots, ZEXALL and the MCP tests all rely on starting from the same
  memory every time. `RAM_POWERON = random` gives start-up the panel's
  behaviour, and `RAM_SEED` makes either repeatable.

**Later: remanence.** Each RAM bit gets a fixed "ground state", random
per machine but stable from one power cycle to the next, as real cells
lean towards 0 or 1. At power-on, each bit keeps its old value with a
probability that falls with the time the power was off; otherwise it
takes its ground state. A quick off-on keeps most of memory, a few
seconds gives corrupted old data, and a long time off gives the
ground-state pattern. Plain random ships first; remanence follows once
the panel works (§16).

### 10.2 The power-on jump is `AUTOSTART`

Real CPU cards reach the boot ROM in one of two ways after a reset:
some force NOPs onto the data bus until the address reaches the jump
address; others (the IMSAI MPU-B, like the CP-A's EXAMINE) force a C3
(JMP) followed by the jumpered address, with A0-A7 forced low. A card
without a power-on jump starts at 0000, which after a power-on holds
random data, so you toggle in EXAMINE F800, RUN.

We emulate the result, not the bus traffic: **`AUTOSTART` is our
power-on jump** (D9). Like the real circuit, it fires on every reset,
not only at start-up:

| Reset | With `AUTOSTART` | Without |
|---|---|---|
| cpmemu start-up | jump there and run (as today) | stopped at 0000, MON> (as today) |
| Panel POWER on | random RAM, reset all cards, jump there and run | random RAM, reset all cards, stopped (WAIT) at 0000 |
| Panel RESET / EXT CLR, then RUN | runs from the `AUTOSTART` address | runs from 0000 |
| MON> `RESET`, MCP `cpu.reset` | **PC = `AUTOSTART` (new)** | PC = 0000 (as today) |

The bold cell is the only change to existing behaviour; MONITOR.md's
`RESET` entry and the `AUTOSTART` help text change with it. The
bare-metal demo profiles that use `AUTOSTART = 0100` keep working,
since a reset now restarts the demo rather than running from 0000.

## 11. Wire protocol

A binary framed stream over TCP. Each frame is
`[type u8][length u16 LE][payload]`.

cpmemu to display:

| Type | Name | Payload |
|---|---|---|
| 0x01 | HELLO | protocol version u8; model: ASCII name; length-prefixed |
| 0x02 | LIGHTS | 44 bytes of brightness, 0-255, in a fixed order: A0-A15, D0-D7, S0-S7, DATOUT0-7, RUN, WAIT, INTE, HOLD (+ PROT on the Altair) |
| 0x03 | SWITCH_SET | u16 toggle word (sent on connect, and after `MON> KEY` or a snapshot restore) |
| 0x04 | POWER | u8 0/1 (the display shows a dark panel when off) |

Display to cpmemu:

| Type | Name | Payload |
|---|---|---|
| 0x81 | HELLO | protocol version u8 |
| 0x82 | TOGGLES | u16 toggle word |
| 0x83 | SWITCH | switch id u8 (EXAMINE, DEPOSIT, RESET, RUN, STEP, POWER, PROTECT), position u8 (down / up / centre) |

At 30 frames a second that's about 1.4 KB/s.

The connection follows the dazzler pattern: non-blocking connect,
reconnect every couple of seconds, and a single "frontpanel: display not
reachable" note per disconnection. On disconnect, `g_panel_active` drops
to 0, so the bus hook costs nothing again.

## 12. frontpanel-display.exe

A new top-level folder, `frontpanel-display/`, laid out like
`sdi-display/`, with `build.bat` using the same SDL3 3.4.4 package.

Porting the library from SDL2 to SDL3:

- **Window and events:** `SDL_WINDOWEVENT_*` become the SDL3 window
  events; `SDL_FreeSurface` becomes `SDL_DestroySurface`; mutexes and
  mouse-wheel fields change names. About 40 distinct call sites in all.
- **OpenGL stays.** The library draws with fixed-function OpenGL 1.x,
  which Windows' `opengl32` provides. SDL3 creates the context
  (`SDL_GL_CreateContext`).
- **JPEG loading:** `SDL_image` is replaced by `stb_image.h` (public
  domain, a single header). The bundled IJG decoder (`jpeg.c`) and the
  X11 / GDI code paths are dropped.
- **Switch clicks:** `SDL_mixer` is replaced by SDL3's own audio, with
  `SDL_LoadWAV` and one audio stream per sound. `--no-sound` turns
  them off.
- **One exe, every model.** The profile chooses the model
  (`FRONTPANEL_MODEL`), cpmemu sends it in its HELLO, and the display
  loads `panels\<model>\<2d|3d>\panel.conf` with its textures and
  sounds. `panel.conf` describes one panel (artwork, and where each
  light and switch sits); it doesn't choose between them. A new model,
  or your reproduction's artwork, is a new folder, not new code. Each
  new connection can ask for a different model.
- **Program options:**
  `frontpanel-display.exe [--port N] [--size 1024|1600] [--3d] [--no-sound] [--demo [--model M]]`.
  - **Model:** normally from cpmemu's HELLO. Until cpmemu connects, the
    display shows the panel named by **`--model imsai|altair|cromemco`**
    (default imsai) dark, with a "waiting for cpmemu on 127.0.0.1:13785"
    caption; the HELLO's model takes over when cpmemu connects.
  - **`--demo`** runs without cpmemu: the lights animate locally and
    switch presses are logged to the console, on the `--model` panel.
  - **2D** is the default; `--3d` loads the 3D set where the model has
    one (IMSAI, Z-1), which you can orbit with the mouse. Tested by Neil
    2026-11-15: drawing and switches work as in 2D.
- **Assets** sit beside the exe, in `panels\imsai\{2d,3d}\`,
  `panels\altair\2d\`, `panels\cromemco\{2d,3d}\`, with the panel.conf
  files unchanged apart from paths.

## 13. Profile editor, snapshots, MCP

- **Profile editor:** nothing to build. The `FRONTPANEL` descriptor
  appears on the backplane with its four keys (and `RAM_POWERON` /
  `RAM_SEED` under SYSTEM), and `keys.py` and the
  generated default.cnf / GUIDE Appendix A pick it up.
- **Snapshots:** the switch register is already in the CPA snapshot.
  The run state (RUNNING / STOPPED / POWERED OFF) is added in a CPU
  section version bump. Light counters aren't machine state.
- **MCP / control:**
  - `cpu.pause` and `cpu.run` gain real STOPPED semantics, and `cpu.run`
    / `cpu.step` share the panel's RUN / STEP path (§9);
  - `cpu.reset` uses the power-on jump (§10.2);
  - a new `panel.state` method returns `{connected, model, power,
    toggles}`;
  - a new `panel.press {switch, position}` lets a script press the
    panel's switches.

## 14. Performance and regression

- **Speed with no panel connected:** BENCHMARKS.md's unthrottled
  benchmark, before and after. The target is no measurable change
  (under 1%).
- **Speed with a panel connected, unthrottled:** under 10% slower once
  stride sampling is on. At 2 and 4 MHz, no change in emulated speed.
- **ZEXALL** (`tests\cpu\run-zex.bat`) after every cpu.c / memory.h
  change. The status hints must not alter any instruction.
- **Existing suites:** boot_smoke, bus_check, instance_check, dry-run,
  keys.py and the MCP checks for pause/run.
- **New panel check** (`tests/panel/panel_check.py`). It plays the
  display's part with a small TCP listener that runs over the
  protocol, and checks that:
  - the HELLO model is right;
  - lights for a known loop come out at the expected brightness, for
    example `JMP $` gives fixed address bits;
  - DEPOSIT, then EXAMINE, reads the byte back;
  - STEP advances PC by the instruction length;
  - STOP and RUN work, and MON> `GO` / `ST` behave identically;
  - the sense switches show up through `IN FFh`;
  - POWER off holds the CPU; MON> `GO` wakes it without a reset;
  - POWER on with `RAM_SEED` gives the expected pattern, and different
    seeds differ; ROM bytes are untouched;
  - RESET (panel and MON>) lands on `AUTOSTART`, or 0000 without it;
  - HALT with a panel connected stops with HLTA lit instead of MON>.

## 15. Packaging and licensing

- **Manifest:** `frontpanel-display.exe` plus `panels\` go into
  `packaging\manifest.psd1`.
- **Licence file:** `LICENSES\frontpanel.txt` holds the Kichury and
  Eberhardt notice, plus z80pack's MIT text for anything adapted from
  `simctl.c`.
- **stop.bat** closes frontpanel-display.
- **Docs:**
  - the panel profile, a GUIDE section ("The front panel") and a
    CHANGELOG entry;
  - `README.txt` lists the program and says to start it before
    `cpmemu --profile panel`.
- **Staleness guard:** make-dist warns if the exe is older than its
  sources, as it does for the profile editor.

## 16. Implementation order

Each phase ends tested and committed, then we decide whether to go on.

1. **frontpanel-display, standalone.**
   - Port the library to SDL3, with stb_image, SDL3 audio and the IMSAI
     2D panel.
   - A `--demo` mode (with `--model`) animates the lights locally and
     logs the switches, with no cpmemu needed.
   - The point is to prove the port, the artwork and the window
     handling.
   - DONE 2026-11-14. As built: the library is in
     `frontpanel-display/src/fp/` with SDL3 changes marked `cpmemu:`;
     `src/compat/` stands in for the SDL2-style includes; stb_image and
     SDL3 audio streams replace SDL_image / SDL_mixer (`fp_compat.c`).
     `--size W` is the window width. A test-only `--test-script FILE`
     feeds clicks as internal SDL events and saves shots from the GL
     frame, so automated checks never use the real mouse or screen.
     The Altair photographs are DigiBarn Computer Museum images under
     CC BY-NC 3.0 (non-commercial); `panels/CREDITS.txt` carries that
     and the Kichury notice.
2. **Lights from cpmemu.**
   - cpmemu side: the `FRONTPANEL` descriptor and keys, panel.c with
     the connection, HELLO and LIGHTS, the bus hook with status hints,
     and the accumulators.
   - The STOPPED run state (§9), driven by control `cpu.pause` /
     `cpu.run` for now.
   - Checks: ZEXALL, benchmarks and the panel check's light tests.
   - DONE 2026-11-14. As built:
     - **Two CPU cores from one source.** The instruction core moved to
       `cpmemu/src/cpu_core.inc`, which `cpu.c` includes twice: a plain
       copy (exactly the old code) and a copy whose memory and I/O
       accesses also report bus cycles. `cpu_step()` picks the copy once
       per instruction from `g_panel_active`. A per-access check in a
       single core cost about 19% even with no panel connected, so it
       was dropped.
     - **Histograms, not per-bit counters.** The hooked core adds 1 to
       four byte-value histograms per cycle (address low / high, data,
       status, inline `PANEL_BUS`); `panel.c` turns them into per-bit
       brightness once a frame. No stride sampling was needed.
     - **Measured** (unthrottled loop, MHz-equivalent): before the hooks
       ~468, no panel connected ~463 (within run-to-run noise), panel
       connected ~421 (9% slower). ZEXDOC / ZEXALL pass.
     - **STOPPED** is `control_cpu_stopped()`: `cpu.pause` now really
       holds the CPU (it used to run on), `cpu.run` releases it, and
       Ctrl-\ from STOPPED opens MON>, leaving it runs again.
     - **Done early:** the Z-1's 4 MHZ light (§7.2), and the `[LEDs]`
       console line is suppressed while a panel shows DATOUT.
     - **Profile:** `profiles/panel.cnf` (quiet + CP-A + panel).
     - **Test:** `cpmemu/tests/panel/panel_check.py` plays the display:
       HELLO, running lights, stop / run, reconnect, Z-1 4 MHZ light.
3. **Switches and power.**
   - EXAMINE, DEPOSIT, RESET / EXT CLR, RUN / STOP, STEP and POWER, on
     the one RUN / STEP path shared with MON> and MCP (§9).
   - Port FF owned by the panel (§5); sense switches synced with
     `MON> KEY`; the panel ticking inside MON>.
   - Power off / on: random RAM, `RAM_POWERON`, `RAM_SEED`; `AUTOSTART`
     on every reset, with the MONITOR.md change (§10).
   - HALT stops with HLTA lit while a panel is connected.
   - `panel.state` / `panel.press`, and the rest of the panel check.
   - DONE 2026-11-14. As built:
     - **Wire:** cpmemu also sends SWITCH_SET (0x03, on connect and
       whenever MON> KEY / a snapshot changes the sense switches) and
       POWER (0x04); the display sends TOGGLES (0x82) and SWITCH (0x83:
       id 1 EXAMINE, 2 DEPOSIT, 3 RESET, 4 RUN, 5 STEP, 6 POWER,
       7 PROTECT; position 0 down, 1 up, 2 centre). The display binds
       its POWER toggle so cpmemu can flip it.
     - **One RUN / STEP path:** at the MON> prompt the panel's RUN and
       SINGLE STEP type `GO` / `ST` into the monitor; MON> `GO` / `STEP`
       and MCP `cpu.run` / `cpu.step` wake a dark panel (no reset). A
       panel STEP from STOPPED runs between batches in the main loop.
     - **`machine.c`** holds the power-on jump (`machine_poweron_pc`),
       reset and power-on; MON> RESET, `cpu.reset` and the panel use it.
       Power-on = `mem_power_on` (main RAM + every bank, ROM and protect
       marks cleared), 48KTP pages, ROM reload, `s100_reset_all`, CPU
       at the jump; running if `AUTOSTART`, else stopped.
     - **`RAM_SEED`** is 0-2147483647 (the editor's integer range).
     - **Port FF:** `FRONTPANEL = on` installs the CP-A whether or not
       `CPA = on`; on the Altair, OUT FFh goes nowhere.
     - **HALT** with a panel connected keeps the CPU in HLTA (sleeping
       1 ms per batch when unthrottled) instead of opening MON>; an
       8080-mode opcode trap still opens MON>.
     - **MCP:** `panel.state`, `panel.press` (also `toggles`), and the
       bridge's `panel_state` / `panel_press` tools.
     - **Test:** `panel_check.py` now has 50 checks, including every
       switch, sense switches through `IN FFh`, HALT, RESET hold, POWER
       off / wake / on, `RAM_SEED` repeatability and RUN at MON>.
4. **Altair and Cromemco Z-1 models.** Their panel data, the PROT light
   and PROTECT / UNPROTECT switches, the Altair's missing lights, and
   the Z-1's 4 MHZ light in place of STACK (§7.2). The altair / z1
   profiles get commented `FRONTPANEL` lines.
   - DONE 2026-11-14. As built:
     - **The Altair's switches are the other way up** from the IMSAI's
       (and z80pack's Altair code agrees): STOP up / RUN down, POWER on
       = down, SINGLE STEP up only. cpmemu maps them in `on_switch`;
       the display puts its POWER toggle in the Altair's "on" position
       and maps them in `--demo`. EXAMINE, DEPOSIT, RESET / CLR and
       PROTECT / UNPROTECT read as on the IMSAI. MCP `panel.press` takes
       the physical position, so on the Altair `run`/`down` runs.
     - **Altair lights:** no RUN and no programmed-output lights (the
       LIGHTS frame carries zeros there); PROT shows the protect bit of
       the 1K block holding PC; HLDA is the HOLD light (always dark).
       `OUT FFh` goes nowhere and prints nothing.
     - **Z-1:** switches and lights as the IMSAI's, with the 4 MHZ
       light (Phase 2).
     - **Profiles:** `altair`, `altair63k`, `altair8mb` and `z1` carry
       commented `FRONTPANEL` / `FRONTPANEL_MODEL` lines above their
       first `[SECTION]`; both validate uncommented.
     - **Test:** `panel_check.py` (66 checks) covers the Altair's switch
       directions, PROTECT refusing a DEPOSIT, `IN FFh` without
       `CPA = on`, no programmed output, and the Z-1's switches.
5. **Packaging and docs** (§15).
   - DONE 2026-11-14. As built:
     - **Manifest:** `frontpanel-display.exe`, a new `Dirs` list that
       copies `frontpanel-display/panels` (all three models, 2D and 3D)
       to `panels\`, and `panel.cnf` in the profiles.
     - **make-dist.ps1:** copies `Dirs`; warns when
       `frontpanel-display.exe` is older than anything under its `src\`;
       `stop.bat` also closes it; `README.txt` has a FRONT PANEL section
       and lists the exe and `panels\`.
     - **Licences:** `LICENSES\frontpanel.txt` carries the Kichury /
       Eberhardt notice, z80pack's MIT text, the DigiBarn CC BY-NC terms
       for the Altair photographs and stb_image; `CPMEMU.txt` names the
       display's own code as first-party.
     - **Docs:** GUIDE §7 "Front panel" (launch, switches, options), port
       13785 in both port tables, the component index; a CHANGELOG
       "Front panel (new)" entry.

Later, if wanted:

- RAM remanence (§10.1);
- the power-on jump's bus traffic on the lights (NOPs sweeping the
  address lights up to the jump address), as a display nicety on top
  of `AUTOSTART`;
- artwork from your reproduction boards;
- a `--serial` transport to a physical panel.

## 17. Decisions

Neil's answers, 2026-11-14:

| # | Question | Decision |
|---|---|---|
| D1 | Can the photo textures ship? | Yes: the notice's "data" includes them. |
| D2 | What does POWER off do? | Darken the panel and hold the CPU; cpmemu keeps running (§8.5). |
| D3 | SINGLE STEP granularity? | One machine cycle, as on the real CP-A (§8.3). Originally decided as one instruction, from a misreading of the CP-A notes; corrected 2026-12-10 after a bug report. |
| D4 | Who answers `IN FFh`? | The panel, as the CP-A it is: one device on port FF for IMSAI / Z-1, and the Altair's own panel board for the Altair (§5). MON> `GO` / step while powered off wake the panel (power on, no reset), and it stays on (§8.5). |
| D5 | z80pack's Altair `SW_INT`? | Hidden. |
| D6 | HALT with a panel connected? | Stop with HLTA lit until an interrupt or RESET, without opening MON> (§9). |
| D7 | Which profiles turn the panel on? | None for now; panel profiles will probably join the standard set later. |
| D8 | RAM at POWER on? | Random, never zeros: real RAM wakes holding garbage or decayed old data (§10.1). |
| D9 | Power-on jump? | `AUTOSTART` is our power-on jump emulation, applied on every reset (§10.2). MON> `GO` / step act exactly like the panel's RUN / SINGLE STEP (§9). |

## 18. References

- z80pack: https://github.com/udo-munk/z80pack (FrontPanel in
  `frontpanel/`, panel data in `*sim/conf*`, panel logic in
  `*sim/srcsim/simctl.c`); `doc/FrontPanel_User_Manual_2.0.pdf` for the
  `panel.conf` format.
- z80pack site: https://retrocmp.de/emulator/z80pack/z80pack.htm
- Our CP-A card: `cpmemu/src/io.c` (port FF), `MON> KEY`, the `SWITCHES` key.
- Display precedents: `dazzler-display/`, `sdi-display/` (listener,
  reconnecting client in `cpmemu/src/dazzler.c`).
- `imsai-cpa` skill: CP-A examine / deposit / step circuit notes.
- PROFILE_EDITOR.md §5: card descriptors.
