# CPMEMU Graphical Front Panel

`frontpanel-display.exe` draws a working front panel for cpmemu: the
IMSAI 8080, the Altair 8800 or the Cromemco Z-1. The address, data and
status lights glow as the program runs, and the toggles examine,
deposit, step, run, reset and power the machine, as on the real thing.

The drawing code and the panel artwork come from z80pack's FrontPanel
library, ported to SDL3. The panel runs as its own program, like the
Dazzler and SDI displays, and cpmemu talks to it over a local TCP
connection (port 13785).

New to the panel? Start with the [Quick start](#quick-start). The
numbered sections after it are the reference.

---

## Quick start

### Open the panel

Every shipped machine profile turns the panel on and has cpmemu open
the window itself:

```
FRONTPANEL           = on
FRONTPANEL_AUTOSTART = on
```

| Profiles | Panel |
|---|---|
| `default`, `GameNight`, `dazzler` | IMSAI 8080 (the default model) |
| `altair`, `altair63k`, `altair8mb` | Altair 8800 (`FRONTPANEL_MODEL = altair`) |
| `cromemco`, `cdos`, `cromix`, `cromemco-sdi`, `z1` | Cromemco Z-1 (`FRONTPANEL_MODEL = cromemco`) |

```
cpmemu --profile altair
```

To start the window by hand instead (for example after closing it),
run `frontpanel-display.exe`. cpmemu tries to reach it every two
seconds. Closing the window doesn't stop cpmemu.

### Use it

- **Toggle in a byte:** STOP the machine, set the address on the 16
  toggles, press EXAMINE (up), set the data byte on the low 8 toggles,
  press DEPOSIT (up). DEPOSIT down (DEPOSIT NEXT) writes to the next
  address.
- **Run and step:** RUN starts the program at the current address;
  STOP halts it with WAIT lit; SINGLE STEP moves one machine cycle per
  press.
- **Sense switches:** the high 8 toggles are what a program reads with
  `IN FFh`. They follow `MON> KEY` and the profile's `SWITCHES` key.
- **Power:** POWER off darkens the panel and holds the CPU. POWER on is
  a real power-on: RAM full of random data, every card reset, then the
  power-on jump (`AUTOSTART`) or a wait at 0000.
- **MON> still works.** Ctrl-\ opens `MON>` whatever the panel is
  doing, and `GO` / `STEP` at `MON>` act exactly like RUN / SINGLE STEP.

With `--3d` you can turn the panel with the mouse. The window reopens
where you last left it.

---

## 1. Configuration

| Key | Values | Default | Meaning |
|---|---|---|---|
| `FRONTPANEL` | on / off | off | Connect to a front-panel display. |
| `FRONTPANEL_MODEL` | imsai / altair / cromemco | imsai | Which panel the display draws. |
| `FRONTPANEL_DISPLAY` | host:port | 127.0.0.1:13785 | Where frontpanel-display listens. |
| `FRONTPANEL_FPS` | 10-60 | 30 | Light frames per second sent. |
| `FRONTPANEL_AUTOSTART` | on / off | off | cpmemu starts `frontpanel-display.exe --port N` itself (see [COMPANIONS.md](COMPANIONS.md)). |

Two machine keys go with the panel's POWER switch ([section 5](#5-power-on-reset-and-ram)):

| Key | Values | Default | Meaning |
|---|---|---|---|
| `RAM_POWERON` | zero / random | zero | What RAM holds when cpmemu starts. The panel's POWER switch always gives random. |
| `RAM_SEED` | 0-2147483647 | unset (a fresh seed each power-on) | Makes the random pattern repeatable. |

**Port FF: one front panel, never two.** On a real IMSAI the CP-A board
*is* the front panel: its 8212 holds both the sense switches and the
programmed-output latch. So `FRONTPANEL` and `CPA` are one device on
port FF, not two cards that could disagree:

| Profile says | Port FF `IN` (sense switches) | Port FF `OUT` |
|---|---|---|
| `CPA = on` only | the switch register (`SWITCHES`, `MON> KEY`) | the `[LEDs ...]` line on the console |
| `FRONTPANEL = on`, model imsai or cromemco (with or without `CPA = on`) | the panel's high toggles, A8-A15 | the panel's programmed-output lights |
| `FRONTPANEL = on`, model altair | the panel's high toggles (the Altair's sense switches are on its own panel board) | nothing: the Altair has no programmed-output lights |

With `FRONTPANEL = on`, the switch register is still the one the CP-A
snapshot, `SWITCHES` and `MON> KEY` use; the panel's toggles drive it
([section 3.1](#31-addressdata-toggles)).

## 2. The lights

### 2.1 What each light shows

| Light | Source while running | While stopped (WAIT) |
|---|---|---|
| A15-A0 | address of every bus cycle | address of the next opcode fetch (PC) |
| D7-D0 | data of every bus cycle | the byte at PC |
| Status (8) | status byte of every bus cycle ([2.2](#22-status-byte)) | M1, MEMR and WO lit (an opcode fetch) |
| Programmed output (8) | last `OUT FFh`, active low (a 0 bit lights) | same |
| RUN | on | off |
| WAIT | off | on |
| INTE | interrupts enabled | same |
| HOLD | off (no DMA) | off |
| PROT (Altair) | protect bit of the 1K block holding PC | same |
| 4 MHZ (Cromemco Z-1, in place of STACK) | on if the CPU clock is 4 MHz or more: `CPU_SPEED` >= 4, or 0 (unlimited); follows `MON> CLOCK` live | same |

When the CPU executes HALT with a panel connected, the machine sits as
the real one does: the status lights show HLTA and the address lights
hold PC, until an interrupt or RESET ([section 4](#4-run-states)). With
POWER off, every light is dark.

Each light's brightness is the fraction of bus cycles in that frame
during which its line was high, so a tight loop shows a steady
pattern, and CP/M idling at the console shows its polling loop, rather
than lights flickering on and off. The programmed-output lights replace
the `[LEDs ...]` console line while a panel is connected.

### 2.2 Status byte

The 8080 status bits, as the IMSAI, Altair and Z-1 panels label them:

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

On the Z80 the same 8080-style status is shown, as real Z80 S-100 CPU
cards produce it for the panel.

**Cromemco Z-1:** the Z-1's panel has a 4 MHZ light where the IMSAI has
STACK (status bit 2). Cromemco never offered an 8080 CPU, so on that
model bit 2 shows the clock speed instead. The other seven status
lights are as above.

## 3. The switches

### 3.1 Address/data toggles

- **The low eight are the data byte** for DEPOSIT.
- **All sixteen are the address** for EXAMINE.
- **The high eight are the sense switches** (`IN FFh`,
  [section 1](#1-configuration)).

When the panel connects, it sets its high toggles to cpmemu's switch
register (from `SWITCHES`, `MON> KEY` or a snapshot), so a boot option
such as cdos's `SWITCHES = 10` survives starting the panel. `MON> KEY`
also moves the toggles on screen.

### 3.2 Control switches (IMSAI, Cromemco Z-1)

Every control switch is ignored while the machine is powered off.

| Switch | Up | Down | Works when |
|---|---|---|---|
| EXAMINE | EXAMINE: PC = address toggles; show the address and its byte | EXAMINE NEXT: PC + 1; show it | stopped, not halted |
| DEPOSIT | DEPOSIT: write the data toggles to the byte at PC | DEPOSIT NEXT: PC + 1, then write | stopped, not halted |
| RESET | RESET: hold the CPU in reset; it lets go when the switch returns to centre, with PC = the power-on jump ([5.2](#52-the-power-on-jump-is-autostart)) | EXT CLR: as RESET, plus reset every card | powered on |
| RUN/STOP | RUN: go | STOP: stop at the next instruction | powered on |
| SINGLE STEP | step one machine cycle ([3.3](#33-single-step)) | the same | stopped |
| POWER | on: power-on reset ([section 5](#5-power-on-reset-and-ram)) | off: panel dark, CPU held ([3.5](#35-power)) | always |

DEPOSIT obeys ROM and write protection, like a CPU write: a deposit
into ROM is ignored.

### 3.3 SINGLE STEP

One machine cycle per press, as on the real CP-A. So `IN FF` takes
three presses (opcode fetch, port byte, input cycle at FFFF), `JMP`
three, `NOP` one. Example, `0000 IN FF / OUT FF / JMP 0000`, starting
at 0000:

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

The difference from the hardware: cpmemu runs whole instructions, so an
instruction's effects (the output lights, a memory write, PC) happen on
its first press, not on the press that shows that cycle. Any other
switch, or anything that moves PC (`MON>`, a script's `cpu.step`), ends
the cycle walk part way through. `STEP` at `MON>` still runs a whole
instruction. A step from a HALT does nothing until an interrupt
arrives, as on the hardware.

### 3.4 Altair differences

- **Switch directions are the other way up** from the IMSAI's: STOP up
  / RUN down, POWER on = down, SINGLE STEP up only. EXAMINE, DEPOSIT,
  RESET / CLR and PROTECT / UNPROTECT read as on the IMSAI.
- **No RUN light and no programmed-output lights.** `OUT FFh` goes
  nowhere and prints nothing.
- **PROTECT / UNPROTECT** set or clear write protection for the 1K
  block holding PC, and the PROT light follows. A DEPOSIT there is
  refused.
- **AUX is unused.** z80pack's extra interrupt switch isn't shown, as
  the real Altair doesn't have it.
- **HLDA** is the HOLD light (always dark).
- **The sense switches** are read with `IN FFh` from the panel itself,
  since they live on the Altair's own panel board.

### 3.5 POWER

- **Off:** every light goes dark and the CPU executes nothing until
  power returns. cpmemu itself keeps running:
  - the other cards stay as they are, with no reset until power on;
  - Ctrl-\ still opens `MON>`, which is the emulator's service port
    rather than part of the machine, so `EXAMINE`, `DEPOSIT`,
    `DISASS` and the rest keep working;
  - closing the panel window doesn't change the power state.
- **On:** a power-on reset ([section 5](#5-power-on-reset-and-ram)).
- **Waking from MON>:** if the power is off, `GO` or `STEP` at `MON>`
  turns it back on, exactly as if you'd flipped POWER and then RUN or
  SINGLE STEP, but **without** the power-on reset. The toggle flips on
  screen, and `IN FFh` reads the panel again.
- **The toggle starts on** when cpmemu connects, since the machine is
  already running.

## 4. Run states

With a panel, the machine has four states:

- **RUNNING.**
- **STOPPED** is the real machine's WAIT state: the CPU doesn't run,
  but there's no prompt either. The cards keep working.
- **MON>**, the monitor prompt.
- **POWERED OFF**: panel dark, CPU held.

The panel's RUN and SINGLE STEP, `GO` and `STEP` at `MON>`, and a
script's `cpu.run` / `cpu.step` all take the same path, so they behave
the same.

| From | Event | To |
|---|---|---|
| RUNNING | panel STOP, or control `cpu.pause` | STOPPED |
| RUNNING | HALT, with a panel connected | STOPPED, HLTA lit, until an interrupt or RESET |
| RUNNING | HALT, no panel | MON> |
| STOPPED | RUN (panel, `GO`, `cpu.run`) | RUNNING |
| STOPPED | STEP (panel, `STEP`, `cpu.step`) | runs one instruction (panel: one machine cycle), stays STOPPED |
| RUNNING or STOPPED | Ctrl-\, or a breakpoint | MON> |
| MON> | RUN (`GO`, or panel RUN) | RUNNING |
| MON> | STEP (`STEP`, or panel STEP) | one instruction (panel: one machine cycle), stays at MON> |
| any | panel POWER off | POWERED OFF |
| POWERED OFF | panel POWER on | power-on reset, then RUNNING or STOPPED |
| POWERED OFF | RUN or STEP from MON> or a script | power back on, no reset, then RUN or STEP |

At the `MON>` prompt the panel keeps working: it shows WAIT, EXAMINE,
DEPOSIT and STEP work, and panel RUN leaves the monitor as if you'd
typed `GO`. A `DEPOSIT` at `MON>` shows on the lights at the next
frame.

## 5. Power on, reset and RAM

### 5.1 RAM wakes up random

A real machine's RAM doesn't power up as zeros, so the panel's POWER
switch doesn't give zeros either:

- **Scrambled at power-on:** main RAM, banked RAM (Z80pack MMU banks,
  Cromemco banks) and the 48KTP video pages. A Dazzler or SDI screen
  shows garbage until software clears it, as on the hardware.
- **Not scrambled:** ROM images, which are reloaded unchanged.
- **Every card** goes to its power-on state.
- **cpmemu's own start-up stays zero-filled** unless the profile says
  `RAM_POWERON = random`. `RAM_SEED` makes either pattern repeatable.

### 5.2 The power-on jump is `AUTOSTART`

Real CPU cards reach the boot ROM after a reset by forcing a jump to a
jumpered address. A card without one starts at 0000, which after a
power-on holds random data, so you toggle in EXAMINE F800, RUN.

cpmemu's `AUTOSTART` key is that jumper. Like the real circuit, it
applies on every reset, not only at start-up:

| Reset | With `AUTOSTART` | Without |
|---|---|---|
| cpmemu start-up | jump there and run | stopped at 0000, MON> |
| Panel POWER on | random RAM, reset all cards, jump there and run | random RAM, reset all cards, stopped (WAIT) at 0000 |
| Panel RESET / EXT CLR, then RUN | runs from the `AUTOSTART` address | runs from 0000 |
| `RESET` at `MON>`, control `cpu.reset` | PC = `AUTOSTART` | PC = 0000 |

## 6. frontpanel-display.exe

```
frontpanel-display.exe [--port N] [--size W] [--3d] [--no-sound] [--verbose] [--demo] [--model M]
```

| Option | Meaning |
|---|---|
| `--port N` | TCP port to listen on for cpmemu (default 13785). |
| `--size W` | Window width in pixels (default 800). |
| `--3d` | The 3D panel, where the model has one (IMSAI, Z-1). Turn it with the mouse. |
| `--no-sound` | No switch clicks. |
| `--verbose`, `-v` | Log every switch to the console (always on with `--demo`). |
| `--demo` | No cpmemu: the lights animate by themselves and switch presses are logged. |
| `--model imsai\|altair\|cromemco` | The panel to show until cpmemu connects (default imsai). The profile's `FRONTPANEL_MODEL` takes over when it does. |
| `-h`, `--help` | Print the options. |

Until cpmemu connects, the display shows the panel dark with a "waiting
for cpmemu on 127.0.0.1:13785" caption. One display serves every
profile: each connection can ask for a different model.

**Artwork:** the panels sit beside the exe in `panels\imsai\{2d,3d}\`,
`panels\altair\2d\` and `panels\cromemco\{2d,3d}\`, each folder holding
a `panel.conf` (where every light and switch sits, in z80pack's
FrontPanel format), its photographs and its switch sounds. A new
model, or artwork of your own reproduction board, is a new folder, not
new code.

## 7. Scripting

The control port (see [MONITOR.md](MONITOR.md) and [GUIDE.md](GUIDE.md))
has two panel methods:

- `panel.state` returns `enabled`, `connected`, `model`, `power`,
  `reset_held`, `toggles`, `stopped`, and the cycle walk of a SINGLE
  STEP (`step_cycle` / `step_cycles`, 0 / 0 when none).
- `panel.press {"switch": ..., "position": up|down|centre}` operates a
  switch (`examine`, `deposit`, `reset`, `run`, `step`, `power`,
  `protect`) as clicking it does. Momentary switches need the `centre`
  (release) too. `{"toggles": n}` sets the 16 toggles instead. The
  position is the physical one, so on the Altair `run` / `down` runs.
  It needs `FRONTPANEL = on`.

## 8. Wire protocol

For anyone writing another display. A binary stream over TCP; each
frame is `[type u8][length u16 LE][payload]`. The display listens,
cpmemu connects and reconnects whenever the display is restarted.

cpmemu to display:

| Type | Name | Payload |
|---|---|---|
| 0x01 | HELLO | protocol version u8 (1), then the model name in ASCII |
| 0x02 | LIGHTS | 45 bytes of brightness, 0-255: A0-A15, D0-D7, S0-S7, DATOUT0-7, RUN, WAIT, INTE, HOLD, PROT |
| 0x03 | SWITCH_SET | u16 toggle word (on connect, and after `MON> KEY` or a snapshot restore) |
| 0x04 | POWER | u8 0/1 |

Display to cpmemu:

| Type | Name | Payload |
|---|---|---|
| 0x81 | HELLO | protocol version u8 |
| 0x82 | TOGGLES | u16 toggle word |
| 0x83 | SWITCH | switch id u8 (1 EXAMINE, 2 DEPOSIT, 3 RESET, 4 RUN, 5 STEP, 6 POWER, 7 PROTECT), position u8 (0 down, 1 up, 2 centre) |

At 30 frames a second that's about 1.4 KB/s.

## 9. Credits and licences

- The FrontPanel library and the panel files are John Kichury's
  ("freely distributable free of charge ... the above copyright notice
  must be included"); the SDL2 work is Thomas Eberhardt's under the
  same terms; the rest of z80pack is MIT. The notice covers "the
  software and data", so the photographs ship too.
- The Altair photographs are DigiBarn Computer Museum images under
  CC BY-NC 3.0 (non-commercial).
- JPEG loading uses stb_image (public domain).
- The full texts are in `LICENSES\frontpanel.txt` and
  `panels\CREDITS.txt`.

## 10. References

- z80pack: <https://github.com/udo-munk/z80pack> (FrontPanel in
  `frontpanel/`, panel data in `*sim/conf*`);
  `doc/FrontPanel_User_Manual_2.0.pdf` there describes the `panel.conf`
  format.
- z80pack site: <https://retrocmp.de/emulator/z80pack/z80pack.htm>
- [GUIDE.md](GUIDE.md): the front panel section, `CPA`, `SWITCHES`,
  `AUTOSTART`.
- [MONITOR.md](MONITOR.md): `KEY`, `RESET`, `GO`, `STEP`.
- [COMPANIONS.md](COMPANIONS.md): how cpmemu starts the display.
