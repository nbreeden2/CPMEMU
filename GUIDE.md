# CPMEMU User Guide

CPMEMU is an emulator for the classic **S-100 bus** microcomputers — the
**IMSAI 8080**, the **MITS Altair 8800**, and **Cromemco** machines — running
**CP/M 2.2** and **CP/M 3 (CP/M Plus)**. It is the software companion to the
**IMSAI Reproduction Project**: where that project rebuilds the original S-100
boards in hardware, CPMEMU lets you run the same software, exercise the same
cards, and develop for these machines without a rack of vintage iron on the
bench.

It is more than a CPU emulator. CPMEMU reproduces a whole machine's worth of
period S-100 cards — serial boards, a floppy and hard-disk controller, an
Am9511 math coprocessor, a Cromemco Dazzler, a Tektronix storage-tube terminal,
a Cromemco D+7A analog/digital I/O card, a sound card, a modem, a real-time
clock, and the IMSAI front panel — each configurable the way you would jumper
and cable a real one.

This guide is the front door. It explains how the pieces fit, how to launch and
configure everything, and where to find the in-depth document for each card.

---

## 1. The big picture: a machine made of cooperating programs

A real S-100 computer is a backplane full of cards, plus the peripherals cabled
to them — a terminal, a disk drive, a plotter, a speaker. CPMEMU mirrors that
shape in software: the **core emulator** is the backplane and CPU, and the
**peripherals that have a screen or make sound run as separate companion
programs** that the core talks to over local TCP (loopback, `127.0.0.1`).

```
                         +------------------------------------+
                         |            cpmemu.exe              |
   keyboard/screen  <--> |  8080/Z80 CPU + S-100 card cage    |
                         |  serial, MMU, RTC, front panel,    |
                         |  APU, FIF/disk, Dazzler, D+7A,     |
                         |  sound, Tek-via-serial ...         |
                         +--+----------+----------+-----------+
                            |          |          |        ... loopback TCP
            disk I/O (FIF)  |          | graphics |  audio / analog / vectors
                            v          v          v
                     +-----------+ +----------+ +-----------+ +---------------+
                     | fdcServer | | dazzler- | |  sound-   | |  d7a-player   |
                     | (disks)   | | display  | |  player   | |  tek-display  |
                     +-----------+ +----------+ +-----------+ +---------------+
```

**Why split it up?** Each companion can be its own native window, audio device,
or even a link to *real* hardware, without complicating the core's timing loop.
You launch only the companions you need; the core connects to them when the
corresponding card is enabled. If a companion isn't running, the card simply
goes quiet — the emulator keeps running.

Disks are served **in-process** by the shipped configs (`FIF = internal`) — the
standard `cpmemu.exe` contains a built-in disk core, so nothing extra is needed
to boot CP/M (see
[§6](#6-disks-fif-backend-diskmapjson-dsk-vs-unpacked)). **fdcServer**, the
external disk server, is optional and only used if you switch the FIF backend to
`fdcserver` (its live-`/reload` developer workflow). The graphics/audio
companions are optional and per-task.

### TCP port map

Every link is loopback-only. Default ports:

| Port | Used by | Direction |
|-----:|---------|-----------|
| 13740 | **fdcServer** disk protocol (FIF) | cpmemu → fdcServer |
| 8000  | **fdcServer** web/HTTP control UI | browser/tools → fdcServer |
| 13750 | **dazzler-display** | cpmemu → display |
| 13751 | **sound-player** | cpmemu → player |
| 13752 | **sdi-display** | cpmemu → display |
| 13753 | **d7a-player** | cpmemu → player |
| 13760 | **control port** (JSON-RPC, used by the MCP bridge) | tools → cpmemu |
| 13770 | **tek-display** (and other serial-over-TCP wires) | cpmemu ↔ display |

All ports are configurable; these are the defaults the docs and example configs
assume.

---

## 2. Getting started

### Build

CPMEMU is built with the Microsoft Visual C++ toolchain on Windows. Each
component has a `build.bat` that locates Visual Studio automatically:

```
cd cpmemu
build.bat
```

This produces `cpmemu\build\cpmemu.exe`. The companion programs build the same
way from their own folders (`dazzler-display\`, `tek-display\`, `sdi-display\`,
`sound-player\`, `d7a-player\`). The graphics/audio companions use **SDL3**; their `build.bat`
files find a bundled SDL3 dev package automatically.

### First boot

The simplest way to start is the bundled launcher:

```
cd cpmemu
start.bat
```

`start.bat` launches `build\cpmemu.exe`. It only starts `fdcServer` first if the
config's `FIF` backend is set to `fdcserver`; with the `internal`
backend the disks are served in-process, so no server is started. The machine
powers up at the **`MON>` monitor prompt** (like a real S-100 box). Boot CP/M by
running its boot ROM — MEMON/80, loaded at F800 by default:

    MON> GO F800     (run the MEMON/80 monitor)
    >BO              (boot CP/M — you land at A>)

To stop: close the window or use the monitor's quit command. If you did switch
to the `fdcserver` backend, that server keeps running in the background; stop it
with `taskkill /F /IM fdcServer.exe` when you're done.

### The two builds

| Build | Output | Disks | Use |
|-------|--------|-------|-----|
| **cpmemu** (standard) | `build\cpmemu.exe` | **in-process** disk core (`FIF=internal`, what the shipped configs use); optional **fdcServer** over TCP (`FIF=fdcserver`) | normal interactive use |
| **cpmemutk** (turnkey) | `build-tk\cpmemutk.exe` | **in-process** disk core, *no* fdcServer | headless scripted builds / CI |

The turnkey variant is documented separately in
[cpmemu/CPMEMUTK.md](cpmemu/CPMEMUTK.md); the rest of this guide is about the
standard build.

---

## 3. Running cpmemu: command-line arguments

`cpmemu.exe` takes only a handful of options; almost all configuration lives in
the config file (§4–§5). All flags are optional.

| Flag | Argument | Meaning | Default |
|------|----------|---------|---------|
| `--rom` | HEX file | Load a ROM image (Intel HEX); overrides `ROM=` in the config | none (64K RAM) |
| `--profile` | name | Load `profiles\<name>.cnf` instead of `CPMEMU.CNF` | `CPMEMU.CNF` |
| `--no-config` | — | Ignore the config file entirely; 64K RAM, no autostart | config loaded |
| `--host` | host | fdcServer host address (`FIF=fdcserver` only; overrides `FIF_HOST`) | `127.0.0.1` |
| `--port` | N | fdcServer TCP port (`FIF=fdcserver` only; overrides `FIF_PORT`) | `13740` |
| `--catchup-ms` | N | Cap how far the CPU "sprints" to catch real time after a host stall (overrides `CATCHUP_MS`) | `100` |
| `--trace` | file | Write an opcode + disk trace to a file (debugging) | off |
| `--help`, `-h` | — | Print usage and exit | — |

**Exit codes:** `0` normal · `1` bad argument · `2` config/ROM error · `3` console
init failure · `4` trace-file error.

**Profiles** are complete alternate configurations (not overlays). Use them to
keep distinct machine setups side by side — a comms terminal, a games machine, a
Cromemco — each in its own `.cnf`, and start one with `cpmemu --profile <name>`.
The distribution package includes `GameNight.bat`, which starts every companion
program the `GameNight` profile uses and then cpmemu.

### Machine profiles and how to boot each

The shipped profiles cover three different machines across three disk
controllers. Because these are real front panels, "booting" means run the
boot code — at the `MON>` prompt, `GO <addr>` *is* the front-panel operation
(set the Address switches, EXAMINE, RUN, consolidated into one command).

| Profile | Machine / disk controller | Disks | Boot at `MON>` |
|---|---|---|---|
| *(default `CPMEMU.CNF`)* | IMSAI 8080 · **FIF** | `disks\FIF\` | `GO F800` then `BO` |
| `dazzler` `tek4010` `mandel` `comms` `midi` `midi2` `GameNight` `quiet` | IMSAI 8080 · FIF (each adds a card/demo) | `disks\FIF\` | `GO F800` then `BO` |
| `altair` | MITS Altair 8800 · **88-DCDD** | `disks\DCDD\` | `GO F800` (ALTMON) then `*BOOT` |
| `altair63k` | Altair 8800, 63 K build · 88-DCDD | `disks\DCDD\` | `GO FF00` (CDBL direct) |
| `altair8mb` | Altair 8800, 56 K CP/M for the FDC+ **8 MB drive** · 88-DCDD (8 MB on A:/B:, floppy on C:) | `disks\DCDD\` | `GO F800` (ALTMON) then `*BOOT`; prompt is `A0>` |
| `cromemco` | Cromemco System Two/Three · **16FDC** | `disks\CFDC\` | `GO C000` (RDOS → CP/M 2.2) |
| `cdos` | Cromemco System Two/Three · 16FDC, **CDOS 2.58** | `disks\CFDC\` | auto-boots to the CDOS `A.` prompt |
| `cromix` | Cromemco · 16FDC **+ WDI-II hard disk**, **Cromix 11.27** | `disks\CFDC\` | auto-boots; answer device `2`/`0`, date/time, then `Login: system` |
| `z1` | **Cromemco Z-1** · 16FDC | `disks\CFDC\` | `GO C000` boots CP/M · `GO E000` = the ZM1 chassis monitor |
| `sdi-demo` | Cromemco **SDI** colour graphics demo (16 colour bars) | *(none)* | auto-runs; start `sdi-display.exe` first |
| `cromemco-sdi` | Cromemco CP/M 2.2 · 16FDC **+ SDI** colour card | `disks\CFDC\` | auto-boots to `A>`; start `sdi-display.exe` first |

Notes:
- The three disk controllers use **incompatible on-disk formats**, so their
  images live in separate folders (`disks\FIF\`, `disks\DCDD\`, `disks\CFDC\`) —
  don't cross them.
- The **Cromemco Z-1** was Cromemco's first system: an IMSAI 8080 chassis with a
  reworked front panel running Cromemco cards. Its ROM image (`z1-boot.hex`)
  holds two entry points — RDOS at **C000** (`GO C000` → CP/M) and the z1mon
  chassis monitor at **E000** (`GO E000` → `CROMEMCO ZM1.4`, a debug `:` prompt).
- RDOS-based boots (`cromemco`, `z1`) print *"Preparing to boot … Standby"* and
  pause a few seconds on the 16FDC handshake before `A>` — that delay is normal.
- **CDOS** (`cdos` profile) is Cromemco's CP/M-compatible OS. It boots from the
  larger **RDOS 3.08** ROM and bank-switches via port 40h, so its profile adds
  `CROMEMCO_BANK = on` (one-hot port-40h banking + a C000 boot-ROM overlay that
  drops on the first `OUT 40h`) and `SWITCHES = 10` (presets CP-A switch 4 =
  fixed baud so RDOS doesn't wait for a RETURN). It lands at the CDOS `A.`
  prompt. `CDOS` is required alongside CP/M 2.2 for full Cromemco coverage.
- **Cromix** (`cromix` profile) is Cromemco's multi-user, multitasking
  Unix-like OS. It boots its kernel from the 16FDC floppy, then mounts its
  **root filesystem from the WDI-II hard disk** (`hd0.hdd`), so the profile
  adds `WDI = on` on top of the CDOS set; its scheduler runs off the console
  TU-ART's hardware timer interrupt (built in). Boot answers: root device `2`
  (hard disk) then `0` (hd0), a date + time, then `Login: system` (no
  password) → a `# ` shell (`ls`, `cat`, `who`, …). Early bring-up notes: the
  year may display as 19xx, and its ~10 MB HDD image makes this the one
  profile that ships a hard-disk file.
  Two more ~10 MB WDI drives, `hd1.hdd` and `hd2.hdd`, hold empty Cromix
  filesystems that `/etc/startup.cmd` mounts at `/hd1` and `/hd2` on every
  boot (`mount` lists them). Leave Cromix with `shutdown` before closing the
  window: closing it mid-session leaves the filesystem unclean, and the next
  boot asks for `check -s` (which repairs it and restarts). Don't run `flush`
  by hand - it is the buffer-flush daemon that startup already runs in the
  background, so in the foreground it never returns (Ctrl-C stops it).
- Each profile's `.cnf` header documents its own launch + boot steps.

---

## 4. Configuration files

When it starts, cpmemu looks for **`CPMEMU.CNF`** in the same directory as the
executable (or `profiles\<name>.cnf` with `--profile`). The file is a simple
list of `KEY = value` lines:

- Comments start with `#` or `;`.
- Keys are **case-insensitive**; boolean values accept `on/off`, `yes/no`,
  `true/false`, `1/0`.
- `[SECTION]` headers prepend `SECTION_` to the bare keys beneath them — so
  `[SIO2]` followed by `CHA = cmd` means `SIO2_CHA = cmd`. Close a section with
  an empty `[]` to return to global scope.
- `INCLUDE <path>` pulls in another config file (nestable up to 8 deep).
- Relative paths (for `ROM`, disk directories, etc.) resolve against the config
  file's own directory, **not** the current working directory.

### The card-enable pattern

Almost every emulated card follows the same convention: a bare on/off key named
after the card turns the whole card on or off, and additional keys configure it.
For example:

```ini
APU      = on            ; enable the Am9511 math coprocessor
SOUND    = on            ; enable the sound card
D7A      = on            ; enable the Cromemco D+7A (off by default — opt-in)
DAZZLER  = on            ; enable the Dazzler card
```

**Every card defaults to off.** A machine has only the cards its config turns
on, so each shipped profile (and `CPMEMU.CNF`) lists its whole card set
explicitly. A card that is off has no I/O ports registered at all, as if the
board had been pulled from the cage. The one key you *must* set is `FIF` (the
disk backend, §6). It has no default.

The full key reference is in [Appendix A](#appendix-a-cpmemucnf-key-reference).

---

## 5. Built-in cards (no companion program)

These cards live entirely inside `cpmemu.exe` — configure them in the config
file; nothing else to launch.

### CPU, clock, memory

| Key | Values | Default | Notes |
|-----|--------|---------|-------|
| `CPU` | `Z80`, `8080`, `8080-NOP`, `8080-TRAP` | `Z80` | `8080` turns the 12 Z80-only opcodes into NOPs; `8080-TRAP` halts to the monitor if one is executed. Changeable at runtime with the monitor's `MODE` command. |
| `CPU_SPEED` | 0–1000 (MHz) | 0 | `0` = run as fast as the host allows. `2` ≈ a period IMSAI 8080; `4` ≈ a later Z80 system. Runtime-changeable with `CLOCK`. |
| `CATCHUP_MS` | 0–60000 | per build | Caps post-stall catch-up so you don't see fast-forward bursts after an audio glitch or scheduler hiccup. |
| `ROM` | HEX file | none | Loads at the HEX file's addresses; the rest is RAM. With no ROM you get 64K RAM. |
| `AUTOSTART` | hex address | none | Release the CPU here at power-on instead of dropping to the monitor. |

### MMU, RTC, front panel

| Key | Default | What it is |
|-----|---------|------------|
| `MMU` | off | Z80pack-style bank-select MMU (ports 0x40/0xF3) — required for CP/M 3. See the cpm3 docs. |
| `RTC` | off | Z80pack-style real-time clock (ports 0x41/0x42). |
| `CPA` | off | IMSAI CP-A front panel: data switches (read at port 0xFF) and programmed-output LEDs (write 0xFF). |

### Serial cards and backends

This is the most flexible part of the machine. CPMEMU emulates several period
serial boards, and each channel can be wired to one of a handful of **backends**
— where its bytes actually go.

**The serial boards:**

| Key family | Card | Chip | Ports |
|------------|------|------|-------|
| `SIO2_CHA` / `SIO2_CHB` | IMSAI/Cromemco SIO-2 | 2× Intel 8251 | 0x02–0x05 |
| `SIO2B_CHA` / `SIO2B_CHB` | Second SIO-2 | 2× 8251 | 0x22–0x25 |
| `SIO88_CHA` / `SIO88_CHB` | MITS/Altair 88-2SIO | 2× Motorola 6850 | 0x10–0x13 |
| `SIO88B_CHA` / `SIO88B_CHB` | Second 88-2SIO | 2× 6850 | 0x14–0x17 |
| `TUART0A` / `TUART1A` / `TUART1B` | Cromemco TU-ART | UART + timers/parallel | 0x00.., 0x20.., 0x50.. |

Each card also has a bare enable key (`SIO2 = on`, `SIO88 = off`, …) and the
SIO-2 / 88-2SIO channels support a `*_BAUD` TX throttle (e.g.
`SIO2_CHB_BAUD = 1200` to pace a slow Tek plot). TU-ART `*_BAUD` is currently
informational only.

**More cards, other addresses.** Up to four SIO-2s (`SIO2`, `SIO2B`, `SIO2C`,
`SIO2D`) and four 88-2SIOs (`SIO88` .. `SIO88D`) can be fitted. `<card>_BASE`
sets the jumpered address the way the real board's jumpers do: a SIO-2 takes
a 16-port block (`SIO2C_BASE = 60` puts its 8251s at 62–65 and its control
port at 68), an 88-2SIO any 4-port base (`SIO88C_BASE = 58`). The first two
of each default to the addresses above; C and D have no default and must set
`_BASE`. A base the jumpers can't produce (`SIO2B_BASE = 21`) stops cpmemu
with an error.

```ini
SIO2C      = on
SIO2C_BASE = 60
SIO2C_CHA  = tcp-listen:2324
```

**The backends** (the value you assign to a channel):

| Backend | Syntax | What it does |
|---------|--------|--------------|
| Console | `cmd` | The cpmemu window's own keyboard/screen (the default). |
| TCP listen | `tcp-listen:PORT` | cpmemu listens on `127.0.0.1:PORT`; attach a terminal (PuTTY raw, etc.) or a companion. |
| TCP connect | `tcp:HOST:PORT` | cpmemu dials out to a listener (IPv4 only). |
| Serial | `com:COMn[:baud[,DPS]]` | A real Windows COM port (USB-serial dongle or onboard). Default 9600,8N1; `DPS` like `8N1`, `7E1`. |
| Modem | `modem:[opt=val,...]` | Hayes-compatible modem with telnet "phone line": `phonebook=`, `listen=PORT`, `connect-rate=`. |
| File | `file:PATH` | Append all transmitted bytes to a host file (capture a spool). Receive side is empty. |
| MIDI | `midi:[index]` | Treat the channel as a **MIDI port**: its byte stream is forwarded to a host MIDI synth (the Windows default GM synth, or `midi:<index>` for a specific device / real gear). MIDI is just a 31250-baud UART, so any channel can drive a synth — license-free. See [§ MIDI](#midi-the-machine-speaks-to-a-synth). |
| Off | `off` | Disable the channel. |

There is also a special relay:

- **`CON_AUX = <backend>`** — the VT100/VT132 **AUX-port relay**. Console output
  bracketed by the VT's "media copy" escapes is diverted to this backend
  instead of the screen. This is how a Tektronix terminal can share the console
  port. `CON_AUX` must be in **global** scope (not inside an open `[SECTION]`).

### MIDI: the machine speaks to a synth

MIDI is just a serial UART running at 31250 baud, so cpmemu gives you a MIDI
port two ways — both forward the byte stream to a host MIDI synth (the Windows
default GM synth by default), so there's **no software synthesis and nothing to
license**:

- **Any serial channel** set to the `midi:` backend, e.g. `SIO2_CHB = midi:`.
  Use `midi:<index>` to target a specific device (real gear over USB-MIDI, or a
  chosen software synth); cpmemu lists the available devices at startup.
- **The sound card's optional on-board MIDI UART** — a Motorola 6850 ACIA, the
  classic MIDI chip. Off by default (period boards often left it unstuffed);
  turn it on with `SOUND_MIDI = on` and it appears at ports `B2`
  (control/status) and `B3` (data). Only installed when `SOUND = on`.

A CP/M program writes raw MIDI bytes (note-on/off, program change, SysEx) to the
port and the synth plays them — the period-correct way an 8-bit machine drove an
external sound module. Two ready demos: `--profile midi` → `MIDIPLAY` (via an
SIO-2 channel) and `--profile midi2` → `MIDPLAY2` (via the on-board 6850). See
[Demos/midi/README.md](Demos/midi/README.md).

### Printer (IMSAI PTR-300)

| Key | Default | Notes |
|-----|---------|-------|
| `PTR300_BACKEND` | none | Same backend syntax as a serial channel — `file:` to spool to disk, `tcp:` to a JetDirect-style network printer, `com:` to a serial printer. |
| `PTR300_PORT` | 0xF6 | Port the card answers on (matches the cpm2260k BIOS `LST:`). |
| `PTR300_IDLE_MS` | 0 | Auto form-feed after this many idle ms (flushes a network printer page). `0` = off. |

### Am9511 APU (math coprocessor)

`APU = on` (off by default) enables the Am9511 floating-point coprocessor at ports
0xA2/0xA3. Note CPMEMU's APU is **zero-latency** (results are instantaneous), so
it's great for getting correct numbers but is not a cycle-accurate timing model.
Deep dive: [APU_CARD.md](APU_CARD.md).

---

## 6. Disks: FIF backend, diskmap.json, .DSK vs .unpacked

CP/M needs drives. The emulated **FIF** disk controller (port 0xFD) reads and
writes disk images through one of three backends, selected by the `FIF` key in
the config (§5). **You must pick one — there is no default:** a config with no
`FIF =` line makes cpmemu exit with an error (use `--no-config` for a RAM-only
machine). The shipped configs use `internal`.

| `FIF =` | Backend | Needs a server? |
|---------|---------|-----------------|
| `internal` | Built-in disk core, linked into `cpmemu.exe`; serves disks in-process. | **No** — boots out of the box. |
| `fdcserver` | **fdcServer** (David McNaughton's disk server, part of "The High Nibble" tooling) over TCP port 13740, with a web UI at `http://localhost:8000`. | Yes — a separate program (`start.bat` launches it when this backend is selected). |
| `off` | No disk controller at all. | — |

`internal` and `fdcserver` read the same `diskmap.json` and the same disk-image
files, so you can switch freely. **`internal`** is the zero-dependency choice —
nothing extra to run. **`fdcserver`** is the developer path: fdcServer watches
the host files and offers a `/reload` so you can drop a file into a disk folder
and have CP/M see it live (see [Putting your own file on a drive](#putting-your-own-file-on-a-drive) below). The turnkey
build ([CPMEMUTK.md](cpmemu/CPMEMUTK.md)) always uses the in-process core.

> `internal`, `fdcserver`, and `off` are the only accepted values.
> The internal backend's drive map is named by `FIF_DISKMAP` (typically
> `disks\diskmap.json`); the fdcserver target is `FIF_HOST`/`FIF_PORT`.

### diskmap.json

Both backends read a **`diskmap.json`** that maps CP/M drive letters to host
paths:

```json
{
  "A": "qpm22d01.unpacked",
  "B": "dazzler_graphics.unpacked",
  "C": "RTRTET.unpacked",
  "D": "ALTAIR.unpacked",
  "I": "hd-sutil.unpacked"
}
```

Keys are single drive letters (`A`–`P`; `I` is the conventional hard disk).
Values are paths — either a **directory** (treated as `.unpacked`) or a **file**
(`.dsk`/`.hdd`, a raw image) — resolved relative to the `diskmap.json`.

### .DSK images vs .unpacked trees

CPMEMU serves disks two complementary ways:

| | **.DSK / .HDD** (binary image) | **.unpacked** (directory tree) |
|--|-------------------------------|--------------------------------|
| What it is | One file holding the raw CP/M sectors | A host folder where each CP/M file is a real host file |
| Directory | Stored in the image | **Synthesized on the fly** from the host files |
| Editing | Needs sector tools | **Drop a file in the folder** and it appears in CP/M on reload |
| Best for | Bootable system disks, archival fidelity, distribution | Development, file exchange, dynamic content |

A **`.unpacked`** folder looks like this:

```
qpm22d01.unpacked/
  $ATTR          (CP/M attribute metadata, see below)
  $BOOT          (boot-track image, see below)
  0/             user area 0  ← the default A> files
    PIP.COM
    STAT.COM
    ...
  1/             user area 1
  ...
  15/            user area 15
```

- **User areas are explicit:** subdirectories `0/`–`15/` correspond **one-to-one**
  to CP/M USER numbers 0–15. `0/` is the default area you see at `A>`; `USER 3`
  shows the contents of `3/`. (Yes — `0/` = USER 0; this trips people up, so it's
  worth stating outright.)
- **`$ATTR`** records the CP/M file attributes. CP/M 2.2 defines: **R/O**
  (read-only, T1′), **SYS** (system / hidden from `DIR`, T2′), **Archive** (T3′),
  the four user flags **F1′–F4′**, and reserved bits **F5′–F8′** (unused). The
  **Read-Only** bit is taken from the *host* file's read-only flag; the remaining
  CP/M-specific bits live in `$ATTR`, since the host filesystem has nowhere to put
  them. (The `SATTR` utility in the SDIR tool set views and sets all of these
  from inside CP/M.)
- **`$BOOT`** holds the disk's boot track. When a bootable `.DSK` is converted to
  `.unpacked` (with the `FDC-UNPACK` tool), its boot sectors are captured 1:1
  into `$BOOT`; the disk core (either backend) substitutes that data back
  whenever the boot sectors are read, so the synthesized-directory model still
  boots faithfully.

### Putting your own file on a drive

For an **.unpacked** drive (the usual development case):

1. Copy your file into the right user-area folder — e.g.
   `qpm22d01.unpacked/0/MYPROG.COM` for `A>` (user 0).
2. For **text** files, convert to CP/M conventions first (`CPMFMT.PY` handles
   line endings and the EOF marker).
3. Reload the drive so CP/M re-reads the directory. With `FIF=fdcserver`:
   fdcServer `POST /reload` or its web UI (no restart). With `FIF=internal`
   there's no live reload — restart cpmemu to pick up the change. In the
   turnkey tool, `.RELOAD`.
4. `DIR A:` — your file is there.

> **Disk-change caution ([B1] halt):** reloading or changing a drive that CP/M
> has **already logged into** changes the directory under its feet and trips
> CP/M's disk-change protection. Rule of thumb: mount/reload/add files to a drive
> letter *before* CP/M has used it.

Other routes: **XMODEM** over a serial/modem channel (`PCGET`/`PCPUT`) works for
any disk type; the turnkey tool's `.PUT`/`.GET` copy host↔drive and auto-reload.
Full details and the host-side layout are in the fdcServer documentation (the
`.unpacked` format is identical for both backends).

### Altair 88-DCDD floppy controller

Separate from the FIF path, CPMEMU emulates the **MITS Altair 88-DCDD** streaming
floppy controller (ports 0x08/0x09/0x0A) for Altair-flavored CP/M. It works on
raw `.dsk` images, configured directly in the config file:

```ini
DCDD          = on
DCDD_PATH     = altair-disks         ; prefix dir for bare filenames
DCDD_DRIVE_A  = cpm48k.dsk
DCDD_DRIVE_B  = blank.dsk
DCDD_READONLY = A                    ; comma-separated read-only drives
```

It coexists with FIF (disjoint ports). **8 MB images** (the **Mike Douglas FDC+**
"8Mb Altair 8 inch" drive: 2,048 tracks, 8,978,432 bytes) mount read/write.
Boot them with the FDC+ 8Mb CP/M (`CPM22-8MB-56K.DSK`), which expects
8 MB images on A:/B: and normal 77-track floppies on C:/D:. Z80pack's raw 8 MB
HDD format is a different thing and isn't used here. Deep dive:
[ALTAIR_FDC.md](ALTAIR_FDC.md).

### Cromemco 16FDC floppy controller

The **Cromemco 4FDC/16FDC** (`CFDC`) drives the Cromemco CP/M 2.2, CDOS,
Cromix, and Z-1 machines (the `cromemco`, `cdos`, `cromix`, and `z1`
profiles). Images live in `CFDC_DISKS_DIR`; each `CFDC_DRIVE_A..D` is a bare
`.dsk`/`.hdd` filename whose format is auto-detected by size. The boot ROM
(RDOS) loads via the normal `ROM=` key — RDOS 2.52 for CP/M 2.2, RDOS 3.08
(+ `CROMEMCO_BANK`) for CDOS and Cromix. **Cromix** additionally uses the
**WDI-II hard-disk controller** (`WDI = on`) for its root filesystem — the
16FDC floppy just boots the kernel. The WDI shares the CFDC disks directory,
so its `hd0.hdd` sits alongside the floppies.

Swap disks at runtime from the monitor, exactly like FIF/DCDD:

```
MON> CFDC                        list all 4 drives + the disks dir
MON> CFDC DIR                    list mountable images in the folder
MON> CFDC MOUNT B cdos236_8.dsk  mount an image on a drive
MON> CFDC UNMOUNT B              unmount
```

Mounts **persist**: the profiles keep their drive list in a dedicated
`CFDC.disks.cnf` (or `CFDC.disks-cdos.cnf`) that they `INCLUDE`, and each
`MOUNT`/`UNMOUNT` rewrites it — so a swap survives a restart. Full command
details in [MONITOR.md](MONITOR.md). Same disk-change caution as above: swap
before the OS has logged into the drive, or warm-boot after.

---

## 7. Display and player companions

Launch these alongside cpmemu when you enable the matching card. Each connects
over loopback TCP.

### Dazzler (graphics)

The Cromemco **Dazzler** raster graphics card. Enable the card and point it at
the display:

```ini
DAZZLER         = on
DAZZLER_DISPLAY = 127.0.0.1:13750
```

Launch the window with `dazzler-display.exe` (optional port argument; default
13750). Deep dive: [dazzler-display/README.md](dazzler-display/README.md).

### Tektronix 4010/4014 (storage-tube vector terminal)

`tek-display.exe` renders the Tek vector stream. cpmemu feeds it through a serial
channel set to `tcp-listen`, either a dedicated SIO-2 channel or the console AUX
relay:

```ini
SIO2_CHB = tcp-listen:13770      ; dedicated Tek wire
# or share the console:
CON_AUX  = tcp-listen:13770
```

```
tek-display.exe --connect 13770
```

Notable flags: `--connect [HOST:]PORT` (TCP), `--serial COMx[:BAUD]` (drive a
**real** IMSAI/Z80 over RS-232), `--input FILE` (replay a `.plt` capture),
`--TEK1024`/`--square` (full 1024×1024 canvas), `--fast`. Deep dive:
[TEK_DISPLAY.md](TEK_DISPLAY.md) and [tek-display/README.md](tek-display/README.md).

### Cromemco SDI (colour graphics)

The Cromemco **SDI** (Standard Display Interface) — the colour-graphics tier
above the Dazzler: a 16-colour palette, up to 754×482, nybble/bit-mapped modes,
auto-fill, dual-resolution, and two-page windowing. Enable the card and point it
at the display:

```ini
SDI          = on
SDI_HOST     = 127.0.0.1
SDI_PORT_TCP = 13752            ; default
```

Launch the window with `sdi-display.exe` (optional port argument; default
13752), then start cpmemu. Two ready profiles:

- `--profile sdi-demo` → 16 vertical colour bars, an immediate "it works" view.
- `--profile cromemco-sdi` → Cromemco CP/M 2.2 + the SDI card, for running your
  own SDI software.

**48KTP dual-port RAM (48K modes under CP/M).** A 48K SDI picture normally
*is* the memory at `0x4000–0xFFFF`, leaving no room for CP/M + a program.
The Cromemco **48KTP** board fixes that — the frame buffer lives on the
board, off the CPU's RAM. Fit one or two boards with:

```ini
SDI_48KTP    = 2                ; 0 = none (default), 1 or 2 boards
```

A program banks a page into `0x4000–0xFFFF` with `OUT 40h` (`20h` = page 0,
`40h` = page 1, `01h` = main memory back), and sets `TP=1` on port 83h so
the SDI scans the board. With `TP=0` the boards are inert and the SDI shows
main memory, so 12K and pre-48KTP programs keep working with boards fitted.
`MON> CARDS` shows the state on the SDI line as `48KTP:N(scanning|idle)`.
The **GameNight** profile ships with `SDI_48KTP = 2`.

Deep dive: [SDI_CARD.md](SDI_CARD.md) (§6a) and
[sdi-display/README.md](sdi-display/README.md).

### Sound card

```ini
SOUND          = on
SOUND_PORT     = B0              ; S-100 bus port for the card
SOUND_HOST     = 127.0.0.1
SOUND_PORT_TCP = 13751
```

The player is a Python program driven by a "cartridge" folder of music slots
(`.mid` slots render on the host MIDI synth via winmm; `.sid` via sidplayfp):

```
python sound_player.py --cart <cart-dir> [--port 13751]
```

The card can also carry an optional **on-board MIDI UART** (`SOUND_MIDI = on`,
ports B2/B3) — see [§ MIDI](#midi-the-machine-speaks-to-a-synth). That's a
separate output path (a real MIDI synth) from the cartridge audio above.

Deep dive: [SOUND_CARD.md](SOUND_CARD.md) and
[sound-player/README.md](sound-player/README.md).

### Cromemco D+7A I/O (analog + digital, audio, live input)

The **D+7A** card has seven analog channels and an 8-bit digital port. It is
**off by default** — opt in:

```ini
D7A           = on
D7A_PORT_BASE = 0x18             ; card occupies 0x18–0x1F
D7A_HOST      = 127.0.0.1
D7A_PORT_TCP  = 13753
```

`d7a-player.exe` renders the card's analog outputs as **live audio**, shows the
digital port as LEDs/buttons, and provides analog-input sliders. It has its own
config file, `d7a-player.cnf` (audio mix channels, sample rate, filter, and the
serial-input mapping). Flags: `--beep`, `--verbose`, `--tone`, `--serial
COMx[:BAUD]`, and an optional listen port (default 13753). Deep dive:
[D7A_CARD.md](D7A_CARD.md) and [d7a-player/README.md](d7a-player/README.md).

---

## 8. External hardware

Two companions can bridge to **real** equipment:

- **USB analog input → emulated D+7A.** A cheap STM32-based 10-channel USB ADC
  board (the `adc10-f103-firmware` project) streams live voltages; running
  `d7a-player --serial COMx` maps those onto the D+7A's analog inputs, so a real
  potentiometer or joystick drives an emulated CP/M program. The board reads
  0–3.3 V and is mapped to the D+7A's signed ±2.54 V range (a joystick swept end
  to end reads centered = 0 V). Bench tools to view the raw stream live are in
  [cpmemu/test/](cpmemu/test/).

- **Tek over real serial.** `tek-display --serial COMx` drives (and reads GIN
  from) a *physical* IMSAI/Z80 over an RS-232 port instead of cpmemu — the same
  renderer, pointed at real hardware.

---

## 9. Control and automation

- **Monitor (MON>).** A built-in machine monitor for examining memory, setting
  the CPU mode and clock, mounting disks, and saving/restoring state. See
  [MONITOR.md](MONITOR.md).
- **Save / restore.** Snapshot and restore full machine state (CPU, RAM, MMU
  banks, cards). See [SNAPSHOT.md](SNAPSHOT.md).
- **MCP bridge.** A Python bridge (`mcp-bridge/`) exposes cpmemu's control port
  (JSON-RPC on 13760, set with `CONTROL_PORT`) as tools for an AI assistant —
  CPU control, memory access, console scripting, build helpers, screenshots.
- **Headless builds (CPMEMUTK).** The turnkey build runs a `.tks` script to
  assemble/compile/link CP/M programs and returns an exit code — for build
  pipelines and CI. See [CPMEMUTK.md](cpmemu/CPMEMUTK.md).

---

## 10. Where to read more (component index)

| Topic | Document |
|-------|----------|
| Adding a new emulated card | [ADDING_A_CARD.md](ADDING_A_CARD.md) |
| Am9511 APU | [APU_CARD.md](APU_CARD.md) |
| Altair 88-DCDD floppy controller | [ALTAIR_FDC.md](ALTAIR_FDC.md) |
| Cromemco D+7A I/O | [D7A_CARD.md](D7A_CARD.md) · [d7a-player/README.md](d7a-player/README.md) |
| Dazzler graphics | [dazzler-display/README.md](dazzler-display/README.md) |
| Cromemco SDI colour graphics | [SDI_CARD.md](SDI_CARD.md) · [sdi-display/README.md](sdi-display/README.md) |
| Tektronix 4010/4014 | [TEK_DISPLAY.md](TEK_DISPLAY.md) · [tek-display/README.md](tek-display/README.md) |
| Sound card | [SOUND_CARD.md](SOUND_CARD.md) · [sound-player/README.md](sound-player/README.md) |
| MIDI (serial `midi:` + on-board 6850 UART) | [Demos/midi/README.md](Demos/midi/README.md) |
| Modem card | [MODEM_CARD.md](MODEM_CARD.md) |
| Machine monitor (MON>) | [MONITOR.md](MONITOR.md) |
| Save / restore state | [SNAPSHOT.md](SNAPSHOT.md) |
| Headless / turnkey builds | [cpmemu/CPMEMUTK.md](cpmemu/CPMEMUTK.md) |
| Roadmap / design principles | [PLAN.md](PLAN.md) |
| Benchmarks | [BENCHMARKS.md](BENCHMARKS.md) |

---

## Appendix A: CPMEMU.CNF key reference

Grouped by subsystem. Boolean keys accept `on/off`, `yes/no`, `true/false`,
`1/0`. Hex values may be written `0x18` or `18`.

### System / boot
| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `ROM` | HEX file path | none | ROM image; remainder is RAM. The shipped config loads `rom\memon80.hex` (MEMON/80 boot ROM at F800) — ROMs are build-local in `build\rom\`, so the `build\` folder stays portable. A configured-but-missing ROM errors and exits. Overridden by `--rom`. |
| `AUTOSTART` | hex address | none | Release CPU here at power-on (else drop to the `MON>` monitor; type `GO F800` then `BO` to boot CP/M). |
| `SWITCHES` | hex byte 00–FF | none | Preset the CP-A DATA switches (port FF input) at startup. RDOS reads these as boot options (e.g. switch 4 = `10` for fixed baud, needed by the `cdos` profile). Otherwise settable live via `MON> KEY`. |
| `VERBOSE` | 0–2 | 1 | Startup message verbosity. |
| `INCLUDE` | path | — | Include another config file (8 levels deep). |
| `CONTROL_PORT` | 0–65535 | 13760 | JSON-RPC control port (0 = off). Loopback only. |

### CPU
| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `CPU` | `Z80`/`8080`/`8080-NOP`/`8080-TRAP` | `Z80` | CPU personality. |
| `CPU_SPEED` | 0–1000 MHz | 0 | Emulated clock; 0 = unlimited. |
| `CATCHUP_MS` | 0–60000 | per build | Catch-up cap after a host stall. |

### Memory / system cards
| Key | Default | Meaning |
|-----|---------|---------|
| `MMU` | off | Binary bank-select MMU (0x40/0xF3), needed for CP/M 3. (Cromemco CDOS uses `CROMEMCO_BANK` on the same port instead.) |
| `CROMEMCO_BANK` | off | Cromemco RDOS-3 / CDOS memory banking on port 0x40: one-hot bank select + a C000–DFFF boot-ROM overlay that drops on the first `OUT 40h`. Replaces the binary `MMU` on port 0x40; the `cdos` profile turns it on. |
| `RTC` | off | Real-time clock (0x41/0x42). |
| `CPA` | off | IMSAI front panel (port 0xFF). |

### Serial cards
| Key | Default | Meaning |
|-----|---------|---------|
| `SIO2` / `SIO2B` / `SIO2C` / `SIO2D` | off | Enable SIO-2 card 1-4 (2x 8251). |
| `SIO2_BASE` (and `SIO2B_BASE` ...) | 00 / 20 / none / none | Jumpered 16-port block; 8251s at block+2..+5, control at block+8. C and D must set it. |
| `SIO2_CHA` / `_CHB` (per card) | none | Per-channel backend (card 1: ports 0x02–0x05). |
| `SIO88` / `SIO88B` / `SIO88C` / `SIO88D` | off | Enable 88-2SIO card 1-4 (2x 6850). |
| `SIO88_BASE` (and `SIO88B_BASE` ...) | 10 / 14 / none / none | Jumpered 4-port base. C and D must set it. |
| `SIO88_CHA` / `_CHB` (per card) | none | Per-channel backend (card 1: 0x10–0x13). |
| `TUART0A` / `TUART1A` / `TUART1B` | none | Cromemco TU-ART channel backends. |
| `*_BAUD` (SIO2/SIO88 channels) | 0 | TX throttle in baud (0 = unthrottled). |
| `SIO_BACKEND` | `cmd`* | Legacy single-USART placeholder; suppressed if any real serial card key is set. |
| `CON_AUX` | none | VT100 AUX-port relay backend (global scope only). |

Backends: `cmd` · `tcp-listen:PORT` · `tcp:HOST:PORT` · `com:COMn[:baud[,DPS]]` ·
`modem:[opts]` · `file:PATH` · `midi:[index]` · `off`.

### Printer
| Key | Default | Meaning |
|-----|---------|---------|
| `PTR300_BACKEND` | none | PTR-300 line-printer backend (same syntax as serial). |
| `PTR300_BASE` | 0xF6 | Port the card answers on (alias `PTR300_PORT`). |
| `PTR300_IDLE_MS` | 0 | Idle auto-form-feed timeout (0 = off). |

### Graphics / I/O cards
| Key | Default | Meaning |
|-----|---------|---------|
| `DAZZLER` | off | Dazzler card (ports 0x0E/0x0F). |
| `DAZZLER_BASE` | 0x0E | Strapped port pair. Stock Dazzler software expects 0E/0F. |
| `DAZZLER_DISPLAY` | none | `host:port` of dazzler-display (IPv4; e.g. 127.0.0.1:13750). |
| `D7A` | **off** | Cromemco D+7A card (opt-in). |
| `D7A_BASE` | 0x18 | Jumpered 8-port block (multiple of 08). Alias `D7A_PORT_BASE`. |
| `D7A_HOST` / `D7A_PORT_TCP` | 127.0.0.1 / 13753 | d7a-player address. |
| `D7A_DIG_IN_DEFAULT` | 0x00 | Digital-in value when the player is offline. |
| `SOUND` | off | Sound card. |
| `SOUND_BASE` | 0xB0 | S-100 bus port for the card (alias `SOUND_PORT`). |
| `SOUND_HOST` / `SOUND_PORT_TCP` | 127.0.0.1 / 13751 | sound-player address. |
| `SOUND_MIDI` | **off** | On-board 6850 MIDI UART (opt-in; needs `SOUND = on`). |
| `SOUND_MIDI_BASE` | 0xB2 | UART base (B2 = control/status, B3 = data). Alias `SOUND_MIDI_PORT`. |
| `SOUND_MIDI_BACKEND` | `midi:` | Where its bytes go (any serial backend). |
| `SOUND_MIDI_BAUD` | 31250 | TX throttle; 0 = unthrottled. |
| `APU` | off | Am9511 math coprocessor (0xA2/0xA3). |

### Disk

> **Every card defaults OFF.** Each shipped profile (and `CPMEMU.CNF`)
> lists all cards explicitly, so a machine's card set is complete and
> reviewable at a glance. The exception is `FIF`, which has no default: a
> loaded config must set it (§6).
>
> **The disk controllers `FIF` / `DCDD` / `CFDC` are mutually exclusive** —
> only one may be active. If a config enables more than one, the **last one
> enabled wins** and cpmemu prints a warning naming the one it turned off,
> e.g. `config: DCDD turned off - FIF is the active disk controller (only
> one at a time)`. (`WDI` is a *hard*-disk controller and coexists with the
> floppy controller — `cromix` uses `CFDC` + `WDI` together.)

| Key | Default | Meaning |
|-----|---------|---------|
| `FIF` | **required** (no default) | FIF disk controller (port 0xFD) backend: `internal` (built-in disk core, no server), `fdcserver` (fdcServer over TCP), or `off`. A loaded config without a `FIF =` line exits with code 2; `--no-config` runs RAM-only with FIF off. |
| `FIF_DISKMAP` | `disks\diskmap.json` | `internal` backend: path to the `diskmap.json` served in-process (alias `FIF_LOCAL`). |
| `FIF_HOST` | `127.0.0.1` | `fdcserver` backend: fdcServer host (CLI `--host` overrides). |
| `FIF_PORT` | `13740` | `fdcserver` backend: fdcServer TCP port (CLI `--port` overrides). |
| `DISKS_ROOT` | `<exe>/disks` | Root of the `.unpacked` tree (exposed to the control port). |
| `DCDD` | off | Altair 88-DCDD floppy controller (0x08–0x0A). |
| `DCDD_PATH` | none | Prefix dir for bare `DCDD_DRIVE_*` filenames. |
| `DCDD_DRIVE_A..D` | none | `.dsk` image per drive. |
| `DCDD_READONLY` | none | Comma-separated read-only drive letters. |
| `CFDC` | off | Cromemco 4FDC/16FDC controller. |
| `CFDC_DISKS_DIR` | none | Directory of `.dsk` images for the CFDC. |
| `CFDC_DRIVE_A..D` | none | `.dsk` image per drive (format auto-detected by size). Runtime `MON> CFDC` mounts persist to a dedicated `CFDC.disks.cnf`. |
| `WDI` | **off** | Cromemco WDI-II hard-disk controller (ports E0–EF). The `cromix` profile boots its root filesystem from it (`hd0.hdd`). |
| `WDI_DISKS_DIR` | `CFDC_DISKS_DIR` | Directory of `hd0.hdd`..`hd2.hdd` images (defaults to the CFDC disks dir — the WDI and 16FDC share one disks directory). |

\* `SIO_BACKEND` defaults to `cmd` only when no other serial card key is present.

---

## Appendix B: default TCP ports

| Port | Service |
|-----:|---------|
| 13740 | fdcServer disk protocol |
| 8000  | fdcServer web/HTTP UI |
| 13750 | dazzler-display |
| 13751 | sound-player |
| 13752 | sdi-display |
| 13753 | d7a-player |
| 13760 | cpmemu control port (JSON-RPC) |
| 13770 | tek-display / serial-over-TCP wire |

All loopback (`127.0.0.1`) by default and individually configurable.
