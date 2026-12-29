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
`fdcserver` (its live-`/reload` developer workflow). fdcServer is **not part of
the package**; get it separately if you want that backend. The graphics/audio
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
| 13785 | **frontpanel-display** | cpmemu ↔ display |
| 13790 | **profile-editor** web UI | browser → editor |
| 13795 | **disk-display** | cpmemu ↔ display |

All ports are configurable; these are the defaults the docs and example configs
assume.

---

## 2. Getting started

### What's in the package

Unzip the package anywhere; there is nothing to install. Everything sits in
one folder:

| Item | What it is |
|------|------------|
| `cpmemu.exe` | the emulator |
| `start.bat` / `stop.bat` | start cpmemu with `CPMEMU.CNF` / close cpmemu and every companion window |
| `CPMEMU.CNF` | the default configuration (§4) |
| `GameNight.bat` | `cpmemu --profile GameNight` (the graphics + sound showcase) |
| `Christmas.bat` | `cpmemu --profile Christmas` (the Christmas cards with Christmas music) |
| `profile-editor.exe` | the profile editor (§4) |
| `dazzler-display.exe`, `sdi-display.exe`, `vio-display.exe`, `vdm-display.exe`, `tek-display.exe`, `d7a-player.exe`, `sound-player.exe`, `frontpanel-display.exe`, `disk-display.exe` | the companion programs (§7) |
| `pxsconv.exe` | makes Cromemco SDI pictures (`.PXS`) from ordinary pictures ([SDI_CARD.md §10](SDI_CARD.md#10-pictures-pxshow-pxsconv-and-pxs-files)) |
| `profiles\` | the machine profiles (§3) |
| `disks\` | the disk images: `FIF\`, `DCDD\`, `CFDC\` (§6) |
| `rom\` | the boot ROMs |
| `carts\` | sound-player cartridges |
| `docs\` | this guide and the other manuals |
| `logs\` | messages from cpmemu and the companions |

fdcServer and the turnkey build tool (cpmemutk) are **not** in the package.

### First boot

Double-click `start.bat` (or run it from a command prompt in the package
folder). It runs `cpmemu.exe` with `CPMEMU.CNF`, whose `FIF = internal`
backend serves the disks in-process, so no server is needed. The machine
powers up at the **`MON>` monitor prompt** (like a real S-100 box). Boot CP/M by
running its boot ROM — MEMON/80, loaded at F800 by default:

    MON> GO F800     (run the MEMON/80 monitor)
    >BO              (boot CP/M — you land at A>)

To stop: type `QUIT` at `MON>` (Ctrl-\ gets you there from CP/M), press
Ctrl-Break, or close the window. `stop.bat` closes cpmemu and all of its
companion windows.

Building from source is in [Appendix C](#appendix-c-building-from-source).

### On Linux

There is a Linux package too, `cpmemu-<version>-linux-x64.tar.gz`, for
64-bit x86 Linux (Ubuntu 24.04 or newer). Unpack it anywhere and run it from
a terminal in that folder; there is nothing to install. It works like the
Windows package, with these differences:

| On Windows | On Linux |
|------------|----------|
| `cpmemu.exe`, `tek-display.exe`, ... | `./cpmemu`, `./tek-display`, ... (no `.exe`) |
| `start.bat`, `stop.bat`, `GameNight.bat`, `Christmas.bat` | `./start.sh`, `./stop.sh`, `./GameNight.sh`, `./Christmas.sh` |
| `SDL3.dll` | `libSDL3.so.0`, beside the programs |
| Exit: Ctrl-Break, or `QUIT` at `MON>` | Exit: Ctrl-\ for `MON>`, then `QUIT`. Closing the terminal also stops cpmemu and its windows. |
| Serial port: `com:COM3:9600` | `com:/dev/ttyUSB0:9600` (USB adapters are `/dev/ttyUSBn` or `/dev/ttyACMn`). You need to be in the `dialout` group: `sudo usermod -aG dialout $USER`, then log in again. |
| `profiles\x.cnf`, `..\rom\x.hex` | Profiles may use `/` or `\`; Linux reads both. |

The display windows need a desktop (X11 or Wayland), and the front panel
also needs OpenGL (`libopengl0`, part of any desktop install). cpmemu itself
runs in any terminal, also over SSH.

**Not on Linux yet:** the sound card's player (`sound-player`) and MIDI
output (the `midi:` backend). A profile that uses them still runs, without
that sound.

---

## 3. Running cpmemu: command-line arguments

`cpmemu.exe` takes only a handful of options; almost all configuration lives in
the config file (§4–§5). All flags are optional.

| Flag | Argument | Meaning | Default |
|------|----------|---------|---------|
| `--rom` | HEX file | Load a ROM image (Intel HEX); overrides `ROM=` in the config | none (64K RAM) |
| `--profile` | name | Load `profiles\<name>.cnf` instead of `CPMEMU.CNF` | `CPMEMU.CNF` |
| `--no-config` | — | Ignore the config file entirely; 64K RAM, no autostart | config loaded |
| `--no-autostart` | — | Don't start the profile's companion programs (its `_AUTOSTART` keys); start them yourself | they start |
| `--show-companions` | [file] [`--json`] | List the companion programs the config uses and the command that starts each, then exit | — |
| `--host` | host | fdcServer host address (`FIF=fdcserver` only; overrides `FIF_HOST`) | `127.0.0.1` |
| `--port` | N | fdcServer TCP port (`FIF=fdcserver` only; overrides `FIF_PORT`) | `13740` |
| `--catchup-ms` | N | Cap how far the CPU "sprints" to catch real time after a host stall (overrides `CATCHUP_MS`) | `100` |
| `--trace` | file | Write an opcode + disk trace to a file (debugging) | off |
| `--dry-run` | [file] | Check a config without starting anything; prints JSON (below) | — |
| `--dump-schema` | — | Print every card, key and rule as JSON, then exit | — |
| `--dump-default-cnf` | — | Print the generated default profile (`profiles\default.cnf`), then exit | — |
| `--help`, `-h` | — | Print usage and exit | — |

**Exit codes:** `0` normal · `1` bad argument · `2` config/ROM error · `3` console
init failure · `4` trace-file error.

**Checking a profile.** `cpmemu --dry-run --profile NAME` (or `--dry-run FILE`)
reads the config with the real parser but installs no cards, so it opens no
ports, files or windows. It prints JSON with every key and the file and line
it came from, which card answers each I/O port (and where two overlap), the
memory map (ROM, 48KTP window, banking), any errors and warnings, and the exit
code a real start would give. Use it to try a hand-edited profile before
booting it.

**Profiles** are complete alternate configurations (not overlays). Use them to
keep distinct machine setups side by side — a comms terminal, a games machine, a
Cromemco — each in its own `.cnf`, and start one with `cpmemu --profile <name>`.

**Companion programs.** The display and player windows (dazzler-display,
sdi-display, d7a-player, sound-player, frontpanel-display, and tek-display
on a serial channel whose `_DEVICE` is `tek`) can be started by cpmemu
itself: set the card's `_AUTOSTART = on` (the profile editor's "Start
PROGRAM with cpmemu" switch, green = on). cpmemu then:

- skips a program that is already running (something listening on its port);
- looks for it next to `cpmemu.exe`; a missing one is reported and the machine
  runs without it;
- keeps the window you started cpmemu from in front;
- sends the program's messages to `logs\<program>.log` (`MON> LOG DAZZLER`
  and so on shows them);
- closes it when cpmemu exits.

`cpmemu --profile NAME --show-companions` lists a profile's companions with
the command that starts each one by hand, or why one can't start. The
`GameNight` profile starts all of its companions this way, and
`GameNight.bat` is just `cpmemu --profile GameNight`.

### Machine profiles and how to boot each

The shipped profiles cover IMSAI, Altair and Cromemco machines across
four floppy controllers. Because these are real front panels, "booting" means run the
boot code — at the `MON>` prompt, `GO <addr>` *is* the front-panel operation
(set the Address switches, EXAMINE, RUN, consolidated into one command).

| Profile | Machine / disk controller | Disks | Boot at `MON>` |
|---|---|---|---|
| *(default `CPMEMU.CNF`)* | IMSAI 8080 · **FIF** | `disks\FIF\` | `GO F800` then `BO` |
| `default` `dazzler` `GameNight` | IMSAI 8080 · FIF (dazzler and GameNight add cards/demos) | `disks\FIF\` | `GO F800` then `BO` |
| `Christmas` | GameNight's machine with the hd-SDI disk as `I:` (52 Christmas cards in user 15) and the `ChristmasMusic` cartridge | `disks\FIF\` (`diskmap-christmas.json`) | Music: `OUTP B0 40` at `MON>` (the songs in turn); then `GO F800`, `BO`, `I:`, `USER 15`, `PXSHOW XMAS.LST /D8 /L` |
| `imsai-sdi` | IMSAI 8080 · FIF **+ SDI** + two 48KTP boards + APU, PXSHOW and pictures on the hard disk `I:` | `disks\FIF\` (`diskmap-sdi.json`) | `GO F800` then `BO`; cpmemu starts `sdi-display.exe` itself |
| `imsai-vio` | IMSAI 8080 · FIF **+ VIO** video board; boots from the MPU-A ROM at D800 (the VIO's firmware is at F800, where MEMON/80 would be); 54K CP/M uses the VIO window as its console | `disks\FIF\VIO\` (`diskmap-vio.json`): A: CP/M, B: VIO games, C: VBASIC, D: IMDOS 2.02 | boots by itself to `A>` on the VIO screen; cpmemu starts `vio-display.exe` and the IMSAI front panel itself |
| `altair` | MITS Altair 8800 · **88-DCDD** | `disks\DCDD\` | `GO F800` (ALTMON) then `*BOOT` |
| `altair-vdm` | Altair 8800 · **Tarbell 1011D + VDM-1** screen and keyboard + **CUTS** cassette; CUTER in ROM at C000; 48K CP/M 2.2 uses the VDM window as its console (z80pack's VDM machine) | `disks\TARBELL\`: A: CP/M 2.2, B: VDM games; tapes in `tapes\` | starts in CUTER (`>` on the VDM); `RESET` then `GO` boots CP/M from the Tarbell ROM; cpmemu starts `vdm-display.exe`, the Altair front panel and `dazzler-display.exe` (for `KSCOPE`) itself |
| `altair-vdm14` | Altair 8800 · Tarbell 1011D + VDM-1, **no CUTER**, CP/M 1.4 | `disks\TARBELL\`: A: CP/M 1.4, B: VDM games | boots by itself from the Tarbell ROM; answer `HOW MANY DISKS?` with `2`; Backspace sends DEL, which CP/M 1.4 needs (`VDM_KBD_BACKSPACE = del`); front panel and Dazzler as altair-vdm |
| `altair63k` | Altair 8800, 63 K build · 88-DCDD | `disks\DCDD\` | `GO FF00` (CDBL direct) |
| `altair8mb` | Altair 8800, 56 K CP/M for the FDC+ **8 MB drive** · 88-DCDD (8 MB on A:/B:, floppy on C:) | `disks\DCDD\` | `GO F800` (ALTMON) then `*BOOT`; prompt is `A0>` |
| `cromemco` | Cromemco System Two/Three · **16FDC** | `disks\CFDC\` | `GO C000`, then press Return (RDOS → CP/M 2.2) |
| `cdos` | Cromemco System Two/Three · 16FDC, **CDOS 2.58** | `disks\CFDC\` | auto-boots to the CDOS `A.` prompt |
| `cromix` | Cromemco · 16FDC **+ WDI-II hard disk**, **Cromix 11.27** | `disks\CFDC\` | auto-boots; answer device `2`/`0`, date/time, then `Login: system` |
| `z1` | **Cromemco Z-1** · 16FDC | `disks\CFDC\` | `GO C000`, then press Return, boots CP/M · `GO E000` = the ZM1 chassis monitor |
| `cromemco-sdi` | Cromemco CP/M 2.2 · 16FDC **+ SDI** colour card | `disks\CFDC\` | auto-boots to `A>`; cpmemu starts `sdi-display.exe` itself |
| `cdos-sdi` | Cromemco · 16FDC, **CDOS 2.58 + SDI** + two 48KTP boards, with Cromemco's 1980 SDI demos | `disks\CFDC\` | auto-boots to the CDOS `A.` prompt; cpmemu starts `sdi-display.exe` itself |

Notes:
- The three disk controllers use **incompatible on-disk formats**, so their
  images live in separate folders (`disks\FIF\`, `disks\DCDD\`, `disks\CFDC\`) —
  don't cross them.
- The **Cromemco Z-1** was Cromemco's first system: an IMSAI 8080 chassis with a
  reworked front panel running Cromemco cards. Its ROM image (`z1-boot.hex`)
  holds two entry points — RDOS at **C000** (`GO C000` → CP/M) and the z1mon
  chassis monitor at **E000** (`GO E000` → `CROMEMCO ZM1.4`, a debug `:` prompt).
- RDOS-based boots (`cromemco`, `z1`) wait for a Return after `GO C000`
  before RDOS prints anything. They then print *"Preparing to boot … Standby"* and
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
- Each profile's `.cnf` header documents its own launch + boot steps, and its
  welcome text (shown before the first `MON>`) repeats the boot steps.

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
- Lines starting with `#:` are the profile's **welcome text**, printed just
  before the first `MON>` prompt (or before the machine starts, for a
  profile with `AUTOSTART`). The text after `#: ` is printed exactly as
  written; a bare `#:` is a blank line; `#:` lines in an `INCLUDE`d file
  count too. `MON> WELCOME` shows it again. Older versions of cpmemu read
  these lines as plain comments. Every shipped profile has one, with its
  boot steps.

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
on, so a profile only needs to list the cards it fits and their settings
(the shipped profiles also list the cards they leave off, so each machine is
reviewable at a glance). A card that is off has no I/O ports registered at
all, as if the board had been pulled from the cage. A card that is on is
fitted even with nothing attached to it: a serial card with no channel
backend still answers its ports, its channels just stay idle.

The full key reference is in [Appendix A](#appendix-a-cpmemucnf-key-reference).

### Editing profiles with the profile editor

**`profile-editor.exe`** is a visual editor for the profiles in `profiles\`.
Double-click it (it sits next to `cpmemu.exe`). A small console window opens
and your web browser shows the editor. The editor only answers on this PC
(127.0.0.1, port 13790). To stop it, close that console window.

- **Pick a profile at the top, or New...** to start one from `default`
  (every setting, commented) or from any existing profile.
- **The backplane on the left lists every card.** Switch a card on to fit
  it; switching it off removes its line, so a profile lists only what it
  fits. A card that needs a connection to be useful gets a sensible start:
  - TU-ART 0A gets the console (`cmd`);
  - the PTR-300 prints to `printer.txt`.

  An "unverified" tag means that card's hardware details haven't been
  checked against a real board yet.
- **The middle panel holds the selected card's settings:**
  - jumpered addresses offer only the settings the board allows;
  - serial channels offer your PC's COM ports and MIDI devices;
  - ROMs, disk images, diskmaps and sound cartridges (`carts\`) come
    from pickers.
  - A card with a companion program (a display, a player, the Tek window
    on a serial channel whose "plugged in" device is `tek`) shows the
    command that starts it, with a Copy button, and a "Start PROGRAM
    with cpmemu" switch: on (green), cpmemu starts the program itself; off
    (grey, the default), you start it yourself. Every switch in the editor
    reads the same way: what it does, the switch, then "on" or "off". The
    switch is greyed out, with the reason, when cpmemu couldn't start it (no display address, a
    display on another PC, no cartridge).

  "Use default" removes a setting.
- **The tabs on the right are cpmemu's own view of the machine.** After
  every change the editor asks cpmemu to check the profile without starting
  it (`--dry-run`, §3).
  - **Ports:** which card answers each I/O port, with overlaps in red.
  - **Memory:** ROM and the banked areas, with FFFF at the top.
  - **Problems:** click one to jump to the setting.
  - **Source:** the file as it will be saved.
- **Save** writes only the lines you changed. Comments, layout and keys the
  editor doesn't know are kept. A setting that lives in an `INCLUDE`d file is
  saved in that file. Save also writes each companion's command as a
  comment starting `#>` under the card's on/off line
  (`#> dazzler-display.exe 13750`), and rewrites those lines every time, so
  don't edit them by hand; `--dry-run` warns about one that no longer
  matches.
- **Save is refused in two cases:**
  - cpmemu would refuse to start the profile; fix the problems first;
  - the file changed on disk since you opened it, for example after a
    `MON> CFDC MOUNT`. Reload it to see the change.
- **Docs** (top right) opens these manuals in your web browser.

Options: `profile-editor.exe [--profiles DIR] [--cpmemu PATH] [--port N]
[--no-browser]`. The editor edits the profiles folder, not `CPMEMU.CNF`.

---

## 5. Built-in cards (no companion program)

These cards live entirely inside `cpmemu.exe` — configure them in the config
file; nothing else to launch.

### CPU, clock, memory

| Key | Values | Default | Notes |
|-----|--------|---------|-------|
| `CPU` | `Z80`, `8080`, `8080-NOP`, `8080-TRAP` | `Z80` | `8080` turns the 12 Z80-only opcodes into NOPs; `8080-TRAP` halts to the monitor if one is executed. Changeable at runtime with the monitor's `MODE` command. |
| `CPU_SPEED` | 0–1000 (MHz) | 0 | `0` = run as fast as the host allows. `2` ≈ a period IMSAI 8080; `4` ≈ a later Z80 system. Runtime-changeable with `CLOCK`. |
| `CATCHUP_MS` | 0–60000 | 100 | Caps post-stall catch-up so you don't see fast-forward bursts after an audio glitch or scheduler hiccup. |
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
| `TUART0A_CHA` / `TUART1A_CHA` / `TUART1B_CHA` | Cromemco TU-ART (fitted by `TUART0A = on` etc.; the older `TUART0A = cmd` form also works) | UART + timers/parallel | 0x00.., 0x20.., 0x50.. |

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
| Console | `cmd` | The cpmemu window's own keyboard/screen. It is the default only for the legacy `SIO_BACKEND` console; a card channel with no backend set has nothing attached and stays idle. |
| TCP listen | `tcp-listen:PORT` | cpmemu listens on `127.0.0.1:PORT`; attach a terminal (PuTTY raw, etc.) or a companion. |
| TCP connect | `tcp:HOST:PORT` | cpmemu dials out to a listener (IPv4 only). |
| Serial | `com:COMn[:baud[,DPS]]` | A real Windows COM port (USB-serial dongle or onboard). Default 9600,8N1; `DPS` like `8N1`, `7E1`. On Linux, a device: `com:/dev/ttyUSB0:9600,8N1`. |
| Modem | `modem:[opt=val,...]` | Hayes-compatible modem with telnet "phone line": `phonebook=`, `listen=PORT`, `connect-rate=`. |
| File | `file:PATH` | Append all transmitted bytes to a host file (capture a spool). Receive side is empty. |
| MIDI | `midi:[index]` | Treat the channel as a **MIDI port**: its byte stream is forwarded to a host MIDI synth (the Windows default GM synth, or `midi:<index>` for a specific device / real gear). MIDI is just a 31250-baud UART, so any channel can drive a synth — license-free. See [§ MIDI](#midi-the-machine-speaks-to-a-synth). Windows only for now. |
| VIO keyboard | `vio:` | The IMSAI VIO keyboard: keys typed in the vio-display window, and keys typed at the cpmemu console when the program is reading this channel. Transmitted bytes are dropped. Usually `SIO2_CHB = vio:`. See [VIO_CARD.md](VIO_CARD.md). |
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
external sound module. The CPMEMU source tree has two demo profiles (not in
the package): `cpmemu\profiles\midi.cnf` → `MIDIPLAY` (via an SIO-2 channel)
and `midi2.cnf` → `MIDPLAY2` (via the on-board 6850), described in
`Demos\midi\README.md` in the source tree.

MIDI output is Windows-only for now: on Linux a `midi:` channel says so at
start-up and stays idle.

### Printer (IMSAI PTR-300)

| Key | Default | Notes |
|-----|---------|-------|
| `PTR300` | off | `on` fits the card. Without a `PTR300` line, a `PTR300_BACKEND` that isn't `off` also fits it (the older form). |
| `PTR300_BACKEND` | none | Same backend syntax as a serial channel — `file:` to spool to disk, `tcp:` to a JetDirect-style network printer, `com:` to a serial printer. None = no printer attached (the port reads FF). |
| `PTR300_BASE` | 0xF6 | Port the card answers on (matches the cpm2260k BIOS `LST:`). `PTR300_PORT` still works. |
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
the config (§5). Like every card it is off unless the config sets it: with
no `FIF =` line (or `FIF = off`) there is no FIF controller, so `GO F800`
then `BO` finds no disk to boot. The shipped configs use `internal`.

| `FIF =` | Backend | Needs a server? |
|---------|---------|-----------------|
| `internal` | Built-in disk core, linked into `cpmemu.exe`; serves disks in-process. | **No** — boots out of the box. |
| `fdcserver` | **fdcServer** (David McNaughton's disk server, part of "The High Nibble" tooling) over TCP port 13740, with a web UI at `http://localhost:8000`. | Yes — a separate program, **not part of the package**; you start it yourself. |
| `off` | No disk controller at all. | — |

`internal` and `fdcserver` read the same `diskmap.json` and the same disk-image
files, so you can switch freely. **`internal`** is the zero-dependency choice —
nothing extra to run. **`fdcserver`** is the developer path: fdcServer watches
the host files and offers a `/reload` so you can drop a file into a disk folder
and have CP/M see it live (see [Putting your own file on a drive](#putting-your-own-file-on-a-drive) below). The turnkey
build (source tree only, `cpmemu\CPMEMUTK.md`) always uses the in-process core.

> `internal`, `fdcserver`, and `off` are the only accepted values.
> The internal backend's drive map is named by `FIF_DISKMAP` (the shipped
> configs use `disks\FIF\diskmap.json`); the fdcserver target is `FIF_HOST`/`FIF_PORT`.

### diskmap.json

Both backends read a **`diskmap.json`** that maps CP/M drive letters to host
paths:

```json
{
  "A": "qpm22d01.unpacked",
  "B": "SDI-Tetris.unpacked",
  "C": "music.unpacked",
  "D": "SDI-Mandel.unpacked",
  "I": "hd-tek-1.unpacked"
}
```

Keys are the FIF's drive letters: `A`, `B`, `C`, `D` and `I` (the hard disk).
Any other letter is ignored.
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
2. For **text** files, convert to CP/M conventions first (`CPMFMT.PY`, in the
   source tree, handles line endings and the EOF marker).
3. Reload the drive so CP/M re-reads the directory. With `FIF=fdcserver`:
   fdcServer `POST /reload` or its web UI (no restart). With `FIF=internal`:
   mount the folder again at `MON>` (`FIF MOUNT A qpm22d01.unpacked`), which
   re-reads it (no restart). In the turnkey tool, `.RELOAD`.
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

### Tarbell 1011D floppy controller

The **Tarbell 1011D** (`TARBELL`) is a single-density 8-inch controller
(FD1771) at ports F8-FC, the disk of z80pack's VDM machine (the
`altair-vdm` and `altair-vdm14` profiles). Its disks are 256,256-byte
`.dsk` images (77 tracks x 26 sectors x 128 bytes) in `TARBELL_DISKS_DIR`;
each `TARBELL_DRIVE_A..D` is a bare filename there. A file the host will
not let cpmemu write (read-only) is a write-protected disk.

The card's 32-byte boot ROM shows at 0000-001F after power-on and every
reset, until the CPU reads above 001F; it loads track 0 sector 1 of drive
A and runs it. With the ROM fitted (`TARBELL_ROM = on`, the default),
`RESET` at `MON>` restarts at 0000, so the next `GO` boots from the disk;
power-on still starts at `AUTOSTART`. `TARBELL_ROM = off` leaves 0000 as
RAM and `RESET` goes to `AUTOSTART`.

```
MON> TARBELL                        list all 4 drives + the disks dir
MON> TARBELL DIR                    list mountable images in the folder
MON> TARBELL MOUNT B vdm-stuff.dsk  mount an image on a drive
MON> TARBELL UNMOUNT B              unmount
```

Mounts persist in the profile's `TARBELL.disks.cnf` (`TARBELL14.disks.cnf`
for `altair-vdm14`), as for the CFDC below. Only one disk controller is
on at a time: FIF, DCDD, CFDC and TARBELL (the last one enabled wins).

### CUTS cassette tapes

The Processor Technology **CUTS** (`CUTS = on`) is a cassette interface
with two tape units, the tapes CUTER's GET, SAVE, XEQ and CAT use. Its
two ports are status/control and data (`CUTS_PORT`, factory FA; the
`altair-vdm` profile puts it at 06/07, clear of the Tarbell). Tapes are
**Solace .SVT** files, the byte stream the card would read off the tape
(no audio); a bare name is looked for in `CUTS_TAPES`, by default the
`tapes` folder beside cpmemu. The recorders are worked from `MON>`:

```
MON> TAPE                    both units: tape, position, motor, PLAY or REC
MON> TAPE 1 NEW mytape       a new blank tape, tapes\mytape.svt
MON> TAPE 1 RECORD           press REC (TAPE 1 PLAY releases it)
CUTER> SAVE NAME 1000 1FFF   write memory to tape 1
MON> TAPE 1 PLAY             then TAPE 1 REWIND
CUTER> GET NAME              read it back; CAT lists a tape
```

The tape moves at its real speed, 1200 bps or 300 bps (CUTER's `SET
TAPE 1`), in emulated time: an 8K program takes over a minute, as it
did. `CUTS_SPEED = fast` hands the program each byte as soon as it has
read the last. A file recorded at one speed reads as noise at the other.
A tape recorded on is written back to its file when it is ejected,
replaced, saved in a snapshot or when cpmemu exits. A tape with a
`READONLY` line (or a read-only file) is write-protected. Ctrl-@ stops a
CUTER tape command. Processor Technology's own tapes are kept as .SVT
files on the Sol-20 archive's Virtual Media page (www.sol20.org); they
are not shipped, but load as they are. Details:
[VDM1_CARD.md](VDM1_CARD.md) section 5.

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
`CFDC.disks.cnf` (or `CFDC.disks-cdos.cnf`, `CFDC.disks-cromix.cnf`) that they `INCLUDE`, and each
`MOUNT`/`UNMOUNT` rewrites it — so a swap survives a restart. Full command
details in [MONITOR.md](MONITOR.md). Same disk-change caution as above: swap
before the OS has logged into the drive, or warm-boot after.

---

## 7. Display and player companions

Launch these alongside cpmemu when you enable the matching card. Each connects
over loopback TCP.

Each window reopens at the size and place you last left it, maximized if it
was. The places are kept in a small `<program>.window` file beside each exe
(for example `dazzler-display.window`); delete it to go back to the default
window. A place that is no longer on any screen is ignored.

### Dazzler (graphics)

The Cromemco **Dazzler** raster graphics card. Enable the card and point it at
the display:

```ini
DAZZLER         = on
DAZZLER_DISPLAY = 127.0.0.1:13750
```

Launch the window with `dazzler-display.exe` (optional port argument; default
13750).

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
[TEK_DISPLAY.md](TEK_DISPLAY.md).

### Cromemco SDI (colour graphics)

The Cromemco **SDI** (Standard Display Interface) — the colour-graphics tier
above the Dazzler: a 16-colour palette, up to 756×482, nybble/bit-mapped modes,
auto-fill, dual-resolution, and two-page windowing. Enable the card and point it
at the display:

```ini
SDI          = on
SDI_HOST     = 127.0.0.1
SDI_PORT_TCP = 13752            ; default
```

Launch the window with `sdi-display.exe` (optional port argument; default
13752), then start cpmemu. Three ready profiles start `sdi-display.exe`
themselves (the third, `cdos-sdi`, is below):

- `--profile imsai-sdi`: the IMSAI 8080 with CP/M 2.2, the SDI, two 48KTP
  boards and the APU. Drive B has SDI Tetris, D the APU Mandelbrot
  (`SDIMAND`), and the hard disk I: has **PXSHOW**, which shows Cromemco
  `.PXS` pictures one at a time or as a slide show:

  | Type | What you see |
  |---|---|
  | `I:` then `PXSHOW XMASTREE` | one picture (`.PXS` is assumed) |
  | `I:` then `PXSHOW SHOW.LST` | a slide show of 13 pictures: SPACE next, BACKSPACE back, ESC stop |
  | `I:`, `USER 15`, then `PXSHOW XMAS.LST /D8 /L` | 52 vintage Christmas cards, 8 seconds each, round and round |
  | `D:SDIMAND` | the Mandelbrot set in 16 colours |

  `TYPE PXSHOW.DOC` on I: lists the options. Make your own pictures with
  `pxsconv.exe` ([SDI_CARD.md §10](SDI_CARD.md#10-pictures-pxshow-pxsconv-and-pxs-files)).
- `--profile cromemco-sdi`: Cromemco CP/M 2.2 + the SDI card with two 48KTP
  boards, for your own SDI software; drive B has PXSHOW and its pictures.

To see what the card did in 1980, use `--profile cdos-sdi`: CDOS 2.58 with the SDI,
two 48KTP boards and three disks built from Cromemco's own SDI floppies.
Drive A holds the 1980 demonstration programs; drive B holds the SDI Graphics
Software (SDI BASIC and PIXLOAD) and four pictures; drive C holds MCAL,
PRESENT and the graphics libraries for C and FORTRAN. At the CDOS `A.` prompt:

| Type | What you see |
|---|---|
| `WEATHER` | the screen filled with "CROMEMCO" in rows of colour |
| `MATH` | a graph: a curve, its tangent line and labels (bit mode) |
| `HIROTL` | line art at 756×482, with Cromemco's own caption |
| `BATCH DEMO` | all three, one after the other |
| `B:` then `PIXLOAD NORMAN.PXS` | a photo (also `GULFBOWL`, `LANDSCAP`, `ZOM11`) |
| `B:` then `SDIBAS`, `ENTER "SDIDEMO.ASC"`, `RUN` | SDI BASIC drawing 15 filled circles |
| `B:` then `C:PRESENT SHOW.LST` | a slide show of the four pictures (Space = next slide) |
| `B:` then `C:PXSHOW SHOW.LST` | the same slide show with our PXSHOW: each change is instant |
| `C:MCAL` | Cromemco's monitor calibration patterns: colour bars, grids, dots (Ctrl-C exits) |

`SDIDEMO.ASC` and the slide list `SHOW.LST` are short files we added;
`SDIDEMO.ASC` uses the call numbers from Cromemco's `SDILIB` procedure library
on the same disk. `DOCUMENT.DOC` on drive C is Cromemco's list of the SDI
Graphics Software files. (Cromemco's own
`COLOUR.ASC` there was written for another SDI BASIC version and draws
nothing.) The welcome text (`WELCOME` at `MON>`) lists these too.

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

Deep dive: [SDI_CARD.md §5](SDI_CARD.md#5-48ktp-dual-port-ram-board).

### IMSAI VIO (text and block-graphics video)

The IMSAI **VIO** is a memory-mapped video board: 80x24 (or 40-column,
12-line) characters from 2K of screen RAM at F000, with its own firmware
at F800 and a character set that includes block graphics and line
drawing. Enable the card, point it at the display, and give it a
keyboard by setting a serial channel to `vio:`:

```ini
VIO          = on
VIO_HOST     = 127.0.0.1
VIO_PORT_TCP = 13758            ; default
SIO2         = on
[SIO2]
CHA = cmd                       ; the cpmemu window
CHB = vio:                      ; the VIO keyboard (ports 04/05)
```

Keys typed in the `vio-display.exe` window go to the `vio:` channel; keys
typed in the cpmemu window reach it too, when the program is reading that
channel. In the window, F1 shows the keys, F2 changes the colour (white,
green, amber) and F3 switches scanlines.

The VIO's firmware sits where MEMON/80 usually is, so a VIO machine boots
from the MPU-A ROM at D800 instead; a `ROM =` inside the VIO's block stops
cpmemu with a message. The ready profile does it all:

- `--profile imsai-vio`: CP/M boots by itself onto the VIO screen. B: has
  games (`B:PACMAN`, ALIENS, CRAWL), C: has VBASIC and its games, D: is
  IMDOS 2.02. The welcome text (`WELCOME` at `MON>`) lists what to type.

Deep dive: [VIO_CARD.md](VIO_CARD.md).

### Processor Technology VDM-1 (64x16 text video)

The **VDM-1** is a memory-mapped video board: 16 lines of 64 characters
from 1K of screen RAM at CC00, with one port (C8) that sets the first
line shown and how many lines at the top are blanked (the "window
shade"); software scrolls by moving the first line instead of copying
the screen. Bit 7 of a character shows it inverted, which is how CUTER
draws its cursor. Switches on the real board choose reverse video, a
blinking cursor, how control characters show and the character ROM;
here they are `VDM_VIDEO`, `VDM_CURSOR`, `VDM_CONTROL` and `VDM_CHARSET`
(Appendix A). The card's parallel keyboard (`VDM_KBD`, ports 04/05) is
on with it:

```ini
VDM           = on
VDM_HOST      = 127.0.0.1
VDM_PORT_TCP  = 13759           ; default
VDM_AUTOSTART = on              ; cpmemu starts vdm-display.exe itself
```

Keys typed in the `vdm-display.exe` window go to the VDM keyboard, and
so do keys typed in the cpmemu window. The arrow keys send CUTER's
cursor codes (^W up, ^Z down, ^A left, ^S right, Home ^N). In the
window, F1 shows the keys, F2 changes the colour (white, green, amber)
and F3 switches scanlines.

The ready profiles are z80pack's VDM machines, an Altair 8800 with the
Tarbell 1011D floppy controller (section 6):

- `--profile altair-vdm`: starts in CUTER, at its `>` prompt on the VDM
  screen. At `MON>`, `RESET` then `GO` boots CP/M 2.2 from the Tarbell.
  B: has the VDM games (`B:LIFE`, PONG, TARGET, CHASE, DEFLECT). The
  CUTS cassette is fitted for CUTER's tape commands (section 6).
- `--profile altair-vdm14`: no CUTER; CP/M 1.4 boots by itself and asks
  `HOW MANY DISKS?` (answer `2`).

Deep dive: [VDM1_CARD.md](VDM1_CARD.md).

### Sound card

```ini
SOUND           = on
SOUND_BASE      = B0              ; S-100 bus port for the card
SOUND_CART      = ..\carts\tetris  ; cartridge folder, relative to the .cnf
SOUND_AUTOSTART = on              ; cpmemu starts sound-player.exe itself
```

The player, `sound-player.exe`, plays a "cartridge" folder of music slots
(`.mid` slots render on the host MIDI synth via winmm; `.sid` via sidplayfp).
The package ships two cartridges: `carts\tetris` (Korobeiniki and SID tunes)
and `carts\ChristmasMusic` (Christmas songs, used by the Christmas
profile; its `README.txt` lists them). With `SOUND_AUTOSTART = on`
(as in the GameNight profile) cpmemu starts the player with the profile's
`SOUND_CART`; `SOUND_HOST` / `SOUND_PORT_TCP` (default `127.0.0.1` / `13751`)
say where it listens. To start it yourself instead:

```
sound-player.exe --cart carts\tetris --port 13751
```

The card can also carry an optional **on-board MIDI UART** (`SOUND_MIDI = on`,
ports B2/B3) — see [§ MIDI](#midi-the-machine-speaks-to-a-synth). That's a
separate output path (a real MIDI synth) from the cartridge audio above.

Deep dive: [SOUND_CARD.md](SOUND_CARD.md).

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
[D7A_CARD.md](D7A_CARD.md).

### Front panel (IMSAI 8080, Altair 8800, Cromemco Z-1)

`frontpanel-display.exe` draws a working front panel from photographs of the
real machines. The lights follow the emulated bus: each glows in proportion to
how often its line is high, so a tight loop shows a steady pattern rather than
a flicker. The switches run the machine.

The machine profiles in `profiles\` turn the panel on, and cpmemu starts the display
itself (`FRONTPANEL_AUTOSTART = on`). The default `CPMEMU.CNF` (what `start.bat`
runs) doesn't fit it. To see the Altair panel, for example:

```
cpmemu.exe --profile altair
```

To add the panel to another profile, set:

```ini
FRONTPANEL           = on
FRONTPANEL_MODEL     = altair      ; imsai | altair | cromemco
FRONTPANEL_AUTOSTART = on          ; or start frontpanel-display.exe yourself
```

If the display isn't running, cpmemu runs without it and connects when it
appears.

**The switches:**

| Switch | What it does |
|--------|--------------|
| RUN / STOP | Run or stop the CPU. At the MON> prompt RUN acts as `GO`. |
| SINGLE STEP | One machine cycle per press, as on the real CP-A: `IN FF` takes three presses (opcode, port byte, input cycle). The instruction itself runs on its first press. At MON>, acts as `STEP` when a new instruction is due. |
| EXAMINE / EXAMINE NEXT | Show the byte at the address toggles / at the next address. The CPU must be stopped. |
| DEPOSIT / DEPOSIT NEXT | Write the low eight toggles at the address / at the next address. |
| RESET / EXT CLR | RESET holds the CPU until released, then starts it at the power-on jump (`AUTOSTART`, else 0000). EXT CLR also resets every card. |
| PROTECT / UNPROTECT | Altair and Z-1: protect the 1K block at the address. |
| POWER | Off darkens the panel and holds the CPU. On is a full power-on reset: RAM comes up random, as real RAM does, and the CPU starts at the power-on jump. |
| Address toggles 8-15 | The sense switches a program reads with `IN FFh` (Kill the Bit, RDOS boot options). `MON> KEY` and `SWITCHES` set the same toggles. |

The Altair's switches work the other way up from the IMSAI's, as on the real
machine: STOP is up, RUN down, and POWER on is down. The IMSAI and Z-1 show
`OUT FFh` on their programmed-output lights; the Altair has none. On the Z-1,
the 4 MHZ light is on when `CPU_SPEED` is 4 or more (or unthrottled).

While a panel is connected, a HALT lights HLTA and leaves the machine halted
instead of opening MON>; press RESET, or Ctrl-\ for the monitor.
`MON> GO` and `STEP` wake a powered-off panel without a reset.

**Display options:** `--size W` (window width; dragging the window keeps its
shape), `--model imsai|altair|cromemco` (the panel shown while it waits; the
profile's `FRONTPANEL_MODEL` takes over when cpmemu connects), `--port N`
(default 13785), `--3d` (the IMSAI and Z-1 3D models), `--no-sound`, and
`--demo` (animated lights with no cpmemu, for trying the switches). The keys
are in [Appendix A](#graphical-front-panel). Design and wire protocol:
[FRONT_PANEL.md](FRONT_PANEL.md).

### Disk activity display

`disk-display.exe` shows what the disks are doing: a platter for the drive
in use, with each sector lighting up as it is read (green) or written
(orange) and fading out within a second; the head's track; 7-segment
DRV / TRK / SID / SEC / DMA / RES readouts of the last access; and the
drive list. Click a drive to keep it on the platter.

It works with the disk controllers whose disks are inside cpmemu:
`FIF = internal`, the 88-DCDD and the 16FDC (with the WDI-II). With
`FIF = fdcserver`, fdcServer has its own window and cpmemu leaves this one
off. To use it, add to a profile:

```ini
DISKVIEW           = on
DISKVIEW_AUTOSTART = on          ; or start disk-display.exe yourself
```

`disk-display.exe --demo` shows it with made-up disk traffic, no cpmemu
needed. `MON> DISK` prints the same record as text.

**Disk timing (IMSAI FIF).** Real disks were slow: a seek stepped track by
track and every sector waited for the disk to turn round. With
`FIF_TIMING = on` (or `MON> TIMING ON`, or the window's Timing switch) the
FIF takes as long as a real drive would - 8" floppy at 360 rpm, 10 ms a
track, 25 ms head load; the hard disk at 3000 rpm. The BIOS waits on the
FIF as it did on the real machine while everything else keeps running;
booting CP/M takes about 10 seconds, and the window's sectors light at the
real drive's pace. It is
for seeing how slow it was, so switch it off again for real work. Only the
FIF has timing, and only with `FIF = internal`. Design:
[DISK_DISPLAY.md](DISK_DISPLAY.md).

---

## 8. External hardware

Two companions can bridge to **real** equipment:

- **USB analog input → emulated D+7A.** A cheap STM32-based 10-channel USB ADC
  board (the `adc10-f103-firmware` project) streams live voltages; running
  `d7a-player --serial COMx` maps those onto the D+7A's analog inputs, so a real
  potentiometer or joystick drives an emulated CP/M program. The board reads
  0–3.3 V and is mapped to the D+7A's signed ±2.54 V range (a joystick swept end
  to end reads centered = 0 V). Bench tools to view the raw stream live are in
  the source tree, in `cpmemu\test\`.

- **Tek over real serial.** `tek-display --serial COMx` drives (and reads GIN
  from) a *physical* IMSAI/Z80 over an RS-232 port instead of cpmemu — the same
  renderer, pointed at real hardware.

---

## 9. Control and automation

- **Monitor (MON>).** A built-in machine monitor for examining memory, setting
  the CPU mode and clock, mounting disks, and saving/restoring state. See
  [MONITOR.md](MONITOR.md). At `MON>`, `DOCS` (or F1) opens these manuals in
  your web browser; `DOCS BR` or `BR` then F1 goes straight to that command.
- **Save / restore.** Snapshot and restore full machine state (CPU, RAM, MMU
  banks, cards) with `MON> SAVE` / `RESTORE`; see [MONITOR.md](MONITOR.md).
- **MCP bridge.** A Python bridge (`mcp-bridge\` in the source tree, not in
  the package) exposes cpmemu's control port
  (JSON-RPC on 13760, set with `CONTROL_PORT`) as tools for an AI assistant —
  CPU control, memory access, console scripting, build helpers, screenshots.
- **Headless builds (CPMEMUTK).** The turnkey build runs a `.tks` script to
  assemble/compile/link CP/M programs and returns an exit code — for build
  pipelines and CI. It is not in the package; build it and read
  `cpmemu\CPMEMUTK.md` in the source tree (Appendix C).

---

## 10. Where to read more (component index)

| Topic | Document |
|-------|----------|
| Am9511 APU | [APU_CARD.md](APU_CARD.md) |
| Altair 88-DCDD floppy controller | [ALTAIR_FDC.md](ALTAIR_FDC.md) |
| Cromemco D+7A I/O | [D7A_CARD.md](D7A_CARD.md) |
| Cromemco SDI colour graphics | [SDI_CARD.md](SDI_CARD.md) |
| IMSAI VIO text and block-graphics video | [VIO_CARD.md](VIO_CARD.md) |
| Processor Technology VDM-1 video, Tarbell 1011D, CUTS cassette | [VDM1_CARD.md](VDM1_CARD.md) |
| Tektronix 4010/4014 | [TEK_DISPLAY.md](TEK_DISPLAY.md) |
| Sound card | [SOUND_CARD.md](SOUND_CARD.md) |
| Modem card | [MODEM_CARD.md](MODEM_CARD.md) |
| Graphical front panel | [FRONT_PANEL.md](FRONT_PANEL.md) |
| Disk activity display, disk timing | [DISK_DISPLAY.md](DISK_DISPLAY.md) |
| Companion programs started by cpmemu | [COMPANIONS.md](COMPANIONS.md) |
| Machine monitor (MON>), save / restore | [MONITOR.md](MONITOR.md) |
| Benchmarks | [BENCHMARKS.md](BENCHMARKS.md) |

These are in the `docs\` folder. The source tree has more: the profile editor
(`PROFILE_EDITOR.md`, `profile-editor\README.md`), adding a card
(`ADDING_A_CARD.md`), save/restore internals (`SNAPSHOT.md`), the turnkey build
(`cpmemu\CPMEMUTK.md`), the MIDI demos (`Demos\midi\README.md`), the roadmap
(`PLAN.md`) and a `README.md` in each companion program's folder.

---

## Appendix A: CPMEMU.CNF key reference

Every key, card by card. Boolean keys accept `on/off`, `yes/no`,
`true/false`, `1/0`. Hex values may be written `0x18` or `18`.
`INCLUDE <file>` pulls in another config file (8 levels deep), and a
`[NAME]` line starts a section whose keys get the `NAME_` prefix
(`[SIO2]` then `CHA = cmd` is `SIO2_CHA`). For a key per instance
(`SIO2_CHA` / `SIO2B_CHA` / ...) the Default column lists the instances
in order.

`profiles\default.cnf` lists the same keys as a ready-to-edit profile, and
`cpmemu --dump-schema` prints them as JSON. To check a profile without
starting it, run `cpmemu --dry-run --profile NAME`.

> **Every card defaults OFF.** A profile only needs the cards it fits and
> their settings; a missing key means the card is not fitted, `FIF`
> included.
>
> **The disk controllers `FIF` / `DCDD` / `CFDC` are mutually exclusive**:
> only one may be active. If a config enables more than one, the **last one
> enabled wins** and cpmemu prints a warning naming the one it turned off,
> e.g. `config: DCDD turned off - FIF is the active disk controller (only
> one at a time)`. (`WDI` is a *hard*-disk controller and coexists with the
> floppy controller: `cromix` uses `CFDC` + `WDI` together.)

Serial backends (any channel, the printer, `CON_AUX`): `cmd` ·
`tcp-listen:PORT` · `tcp:HOST:PORT` · `com:COMn[:baud[,DPS]]` (Linux: `com:/dev/ttyUSBn[:baud[,DPS]]`) ·
`modem:[opts]` · `file:PATH` · `midi:[index]` · `vio:` · `off`.

<!-- BEGIN GENERATED: cnf-keys (packaging\gen-cnf-ref.py from cpmemu --dump-schema; edit card_desc.c, not this) -->

Generated from the card descriptors of CPMEMU 2.02.

### System (CPU, ROM, boot, control port)

Global keys; no bus ports.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `ROM` | path (relative to the .cnf) | none | Boot ROM image (Intel HEX); the rest of memory is RAM. A missing file stops cpmemu (exit 2). --rom overrides it. |
| `AUTOSTART` | hex 0000–FFFF | none | The power-on jump: every reset (start-up, the panel's POWER and RESET, MON&gt; RESET) starts the CPU here. Unset = PC 0000, and start-up stops at MON&gt;. |
| `RAM_POWERON` | `zero` / `random` | `zero` | What RAM holds when cpmemu starts. A front panel's POWER switch always gives random, as real RAM wakes up. |
| `RAM_SEED` | 0–2147483647 | none | Make random power-on RAM repeatable (tests). Unset = a new pattern each time. |
| `VERBOSE` | 0–2 | `1` | Startup message level: 0 quiet, 1 default, 2 extra. |
| `CONTROL_PORT` | 0–65535 | `13760` | JSON-RPC control port on 127.0.0.1 (0 = off). |
| `CPU` | `Z80` / `8080` / `8080-NOP` / `8080-TRAP` | `Z80` | CPU personality. 8080-TRAP stops at Z80-only opcodes; 8080-NOP runs them as NOPs. |
| `CPU_SPEED` | 0–1000 | `0` | Emulated clock in MHz; 0 = unlimited. |
| `CATCHUP_MS` | 0–60000 | `100` | Throttle catch-up cap after a host stall, ms (0 = always catch up). |
| `DISKS_ROOT` | path (relative to the .cnf) | none | Root of the .unpacked disk tree shown to the control port (default &lt;exe&gt;\disks). |
| `CON_AUX` | serial backend | none | VT100/VT132 AUX-port relay: console ESC[?38h..ESC&lt;ETX&gt; runs go to this backend. |

### Legacy console placeholder

Ports 02-05 22-25.
Only used when no SIO-2, 88-2SIO or TU-ART is installed.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `SIO_BACKEND` | serial backend | `cmd` | Legacy one-channel console; ignored when any SIO2/SIO88/TUART card installs. |

### IMSAI SIO-2 serial

IMSAI; ports SIO2 02-05 08, SIO2B 22-25 28; decodes a 16-port block.
Unused ports in the block read FF.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `SIO2` / `SIO2B` / `SIO2C` / `SIO2D` | on / off | `off` | Install this SIO-2. A channel with no backend is idle. |
| `SIO2_BASE` / `SIO2B_BASE` / `SIO2C_BASE` / `SIO2D_BASE` | hex 00–F0 | 00 / 20 / none / none | Jumpered 16-port block (00, 10, ... F0). Default: SIO2 00, SIO2B 20; SIO2C/SIO2D must set it. |
| `SIO2_CHA` / `SIO2B_CHA` / `SIO2C_CHA` / `SIO2D_CHA` | serial backend | none | Channel A backend. |
| `SIO2_CHB` / `SIO2B_CHB` / `SIO2C_CHB` / `SIO2D_CHB` | serial backend | none | Channel B backend. |
| `SIO2_CHA_BAUD` / `SIO2B_CHA_BAUD` / `SIO2C_CHA_BAUD` / `SIO2D_CHA_BAUD` | 0–1000000 | `0` | TX throttle in baud (0 = unthrottled). |
| `SIO2_CHB_BAUD` / `SIO2B_CHB_BAUD` / `SIO2C_CHB_BAUD` / `SIO2D_CHB_BAUD` | 0–1000000 | `0` | TX throttle in baud (0 = unthrottled). |
| `SIO2_CHA_DEVICE` / `SIO2B_CHA_DEVICE` / `SIO2C_CHA_DEVICE` / `SIO2D_CHA_DEVICE` | `none` / `tek` / `terminal` / `plotter` / `printer` / `midi` / `serial` | `none` | What is plugged into the channel. Only describes the wiring; tek has a companion program (tek-display, needs a tcp-listen:PORT backend). |
| `SIO2_CHB_DEVICE` / `SIO2B_CHB_DEVICE` / `SIO2C_CHB_DEVICE` / `SIO2D_CHB_DEVICE` | `none` / `tek` / `terminal` / `plotter` / `printer` / `midi` / `serial` | `none` | What is plugged into the channel. Only describes the wiring; tek has a companion program (tek-display, needs a tcp-listen:PORT backend). |
| `SIO2_CHA_AUTOSTART` / `SIO2B_CHA_AUTOSTART` / `SIO2C_CHA_AUTOSTART` / `SIO2D_CHA_AUTOSTART` | on / off | `off` | Start the channel's companion program with cpmemu (tek: tek-display). |
| `SIO2_CHB_AUTOSTART` / `SIO2B_CHB_AUTOSTART` / `SIO2C_CHB_AUTOSTART` / `SIO2D_CHB_AUTOSTART` | on / off | `off` | Start the channel's companion program with cpmemu (tek: tek-display). |

### MITS 88-2SIO serial

MITS; ports SIO88 10-13, SIO88B 14-17; decodes a 4-port block.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `SIO88` / `SIO88B` / `SIO88C` / `SIO88D` | on / off | `off` | Install this 88-2SIO. A channel with no backend is idle. |
| `SIO88_BASE` / `SIO88B_BASE` / `SIO88C_BASE` / `SIO88D_BASE` | hex 00–FC | 10 / 14 / none / none | Jumpered 4-port base (00, 04, ... FC). Default: SIO88 10, SIO88B 14; SIO88C/SIO88D must set it. |
| `SIO88_CHA` / `SIO88B_CHA` / `SIO88C_CHA` / `SIO88D_CHA` | serial backend | none | Channel A backend. |
| `SIO88_CHB` / `SIO88B_CHB` / `SIO88C_CHB` / `SIO88D_CHB` | serial backend | none | Channel B backend. |
| `SIO88_CHA_BAUD` / `SIO88B_CHA_BAUD` / `SIO88C_CHA_BAUD` / `SIO88D_CHA_BAUD` | 0–1000000 | `0` | TX throttle in baud (0 = unthrottled). |
| `SIO88_CHB_BAUD` / `SIO88B_CHB_BAUD` / `SIO88C_CHB_BAUD` / `SIO88D_CHB_BAUD` | 0–1000000 | `0` | TX throttle in baud (0 = unthrottled). |
| `SIO88_CHA_DEVICE` / `SIO88B_CHA_DEVICE` / `SIO88C_CHA_DEVICE` / `SIO88D_CHA_DEVICE` | `none` / `tek` / `terminal` / `plotter` / `printer` / `midi` / `serial` | `none` | What is plugged into the channel. Only describes the wiring; tek has a companion program (tek-display, needs a tcp-listen:PORT backend). |
| `SIO88_CHB_DEVICE` / `SIO88B_CHB_DEVICE` / `SIO88C_CHB_DEVICE` / `SIO88D_CHB_DEVICE` | `none` / `tek` / `terminal` / `plotter` / `printer` / `midi` / `serial` | `none` | What is plugged into the channel. Only describes the wiring; tek has a companion program (tek-display, needs a tcp-listen:PORT backend). |
| `SIO88_CHA_AUTOSTART` / `SIO88B_CHA_AUTOSTART` / `SIO88C_CHA_AUTOSTART` / `SIO88D_CHA_AUTOSTART` | on / off | `off` | Start the channel's companion program with cpmemu (tek: tek-display). |
| `SIO88_CHB_AUTOSTART` / `SIO88B_CHB_AUTOSTART` / `SIO88C_CHB_AUTOSTART` / `SIO88D_CHB_AUTOSTART` | on / off | `off` | Start the channel's companion program with cpmemu (tek: tek-display). |

### Cromemco TU-ART serial

Cromemco; ports TUART0A 00-03 05-09, TUART1A 20-24, TUART1B 50-54.
Each instance is one TU-ART channel; 0A carries the timers.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `TUART0A` / `TUART1A` / `TUART1B` | on / off | `off` | Fit this TU-ART. (The older form, a backend here such as TUART0A = cmd, also fits it and sets its channel backend.) |
| `TUART0A_CHA` / `TUART1A_CHA` / `TUART1B_CHA` | serial backend | none | Channel backend. Not set = nothing attached (the channel is idle). |
| `TUART0A_BAUD` / `TUART1A_BAUD` / `TUART1B_BAUD` | 0–1000000 | `0` | Baud rate, for information only: TU-ART output is not throttled. |
| `TUART0A_CHA_DEVICE` / `TUART1A_CHA_DEVICE` / `TUART1B_CHA_DEVICE` | `none` / `tek` / `terminal` / `plotter` / `printer` / `midi` / `serial` | `none` | What is plugged into the channel. Only describes the wiring; tek has a companion program (tek-display, needs a tcp-listen:PORT backend). |
| `TUART0A_CHA_AUTOSTART` / `TUART1A_CHA_AUTOSTART` / `TUART1B_CHA_AUTOSTART` | on / off | `off` | Start the channel's companion program with cpmemu (tek: tek-display). |

### IMSAI FIF floppy interface

IMSAI; ports FD.
One disk controller at a time: FIF / DCDD / CFDC.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `FIF` | `internal` / `fdcserver` / `off` | none | Disk backend: internal (built-in disk core), fdcserver (fdcServer over TCP) or off. No FIF line = no FIF controller, like any card. |
| `FIF_DISKMAP` | path (relative to the .cnf) | none | internal backend: the diskmap.json to serve (default: diskmap.json in the folder cpmemu runs from). A missing file stops cpmemu (exit 2). Also accepted: `FIF_LOCAL`. |
| `FIF_HOST` | IPv4 host | `127.0.0.1` | fdcserver backend: fdcServer host (--host overrides). |
| `FIF_PORT` | 1–65535 | `13740` | fdcserver backend: fdcServer TCP port (--port overrides). |
| `FIF_TIMING` | on / off | `off` | Real drive timing: seeks, head load and rotation take as long as on real drives (8" floppy, hard disk) (FIF = internal only; fdcServer has its own switch). MON&gt; TIMING switches it live. |

### IMSAI CP-A front panel

IMSAI; ports FF.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `CPA` | on / off | `off` | Install the front panel. |
| `SWITCHES` | hex 00–FF | none | Preset the data switches at startup. RDOS reads them as boot options (10 = fixed baud, used by the cdos profile); MON&gt; KEY sets them live. |

### Graphical front panel

Lights and switches in frontpanel-display; start the display first.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `FRONTPANEL` | on / off | `off` | Connect to frontpanel-display and drive its lights and switches. |
| `FRONTPANEL_MODEL` | `imsai` / `altair` / `cromemco` | `imsai` | Which panel the display draws: IMSAI 8080, Altair 8800 or Cromemco Z-1. |
| `FRONTPANEL_DISPLAY` | host:port | `127.0.0.1:13785` | frontpanel-display address. |
| `FRONTPANEL_FPS` | 10–60 | `30` | Light frames per second sent to the display. |
| `FRONTPANEL_AUTOSTART` | on / off | `off` | Start frontpanel-display with cpmemu (only when its host is this machine). |

### Disk activity display

Drives, head and sector activity in disk-display. Only with FIF = internal, DCDD, CFDC or TARBELL: with FIF = fdcserver use fdcServer's own window.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `DISKVIEW` | on / off | `off` | Connect to disk-display and show what the disks are doing. Needs FIF = internal, DCDD, CFDC or TARBELL. |
| `DISKVIEW_DISPLAY` | host:port | `127.0.0.1:13795` | disk-display address. |
| `DISKVIEW_AUTOSTART` | on / off | `off` | Start disk-display with cpmemu (only when its host is this machine). |

### MITS 88-DCDD floppy controller

MITS; ports 08-0A.
Port 08 is also SIO-2 card 1's control port.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `DCDD` | on / off | `off` | Install the 88-DCDD floppy controller. |
| `DCDD_PATH` | path (relative to the .cnf) | none | Folder prefix for bare DCDD_DRIVE_* filenames. |
| `DCDD_DRIVE_A` | path (relative to the .cnf) | none | Drive A .dsk image. |
| `DCDD_DRIVE_B` | path (relative to the .cnf) | none | Drive B .dsk image. |
| `DCDD_DRIVE_C` | path (relative to the .cnf) | none | Drive C .dsk image. |
| `DCDD_DRIVE_D` | path (relative to the .cnf) | none | Drive D .dsk image. |
| `DCDD_READONLY` | drive letters | none | Read-only drive letters, e.g. A,C. |

### Cromemco 16FDC floppy controller

Cromemco; ports 04 30-34.
Port 04 sits in SIO-2 block 00-0F.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `CFDC` | on / off | `off` | Install the 16FDC floppy controller. |
| `CFDC_DISKS_DIR` | path (relative to the .cnf) | none | Folder of the .dsk images. |
| `CFDC_DRIVE_A` | text | none | Drive A image in CFDC_DISKS_DIR (format from its size). MON&gt; CFDC mounts are saved to a file that holds only CFDC keys, e.g. CFDC.disks.cnf. |
| `CFDC_DRIVE_B` | text | none | Drive B image (in CFDC_DISKS_DIR). |
| `CFDC_DRIVE_C` | text | none | Drive C image (in CFDC_DISKS_DIR). |
| `CFDC_DRIVE_D` | text | none | Drive D image (in CFDC_DISKS_DIR). |

### Tarbell 1011D floppy controller

Tarbell; ports F8-FC.
Single-density 8-inch (FD1771), as in z80pack's VDM machine. One disk controller at a time (FIF, DCDD, CFDC, TARBELL).

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `TARBELL` | on / off | `off` | Install the Tarbell 1011D floppy controller. |
| `TARBELL_BASE` | hex 00–F8 | `F8` | The ports, a multiple of 8 (base to base+4). Stock software expects F8. |
| `TARBELL_ROM` | on / off | `on` | The boot ROM: shows at 0000-001F after power-on and reset, until a read above 001F. With it, RESET starts at 0000, not AUTOSTART. |
| `TARBELL_DISKS_DIR` | path (relative to the .cnf) | none | Folder of the .dsk images (8-inch SSSD, 256256 bytes). |
| `TARBELL_DRIVE_A` | text | none | Drive A image in TARBELL_DISKS_DIR. MON&gt; TARBELL mounts are saved to a file that holds only TARBELL disk keys, e.g. TARBELL.disks.cnf. |
| `TARBELL_DRIVE_B` | text | none | Drive B image (in TARBELL_DISKS_DIR). |
| `TARBELL_DRIVE_C` | text | none | Drive C image (in TARBELL_DISKS_DIR). |
| `TARBELL_DRIVE_D` | text | none | Drive D image (in TARBELL_DISKS_DIR). |

### Cromemco WDI-II hard-disk controller

Cromemco; ports E0-EF; decodes a 16-port block.
Coexists with any floppy controller.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `WDI` | on / off | `off` | Install the WDI-II hard-disk controller. Coexists with the floppy controller (cromix boots from hd0.hdd). |
| `WDI_DISKS_DIR` | path (relative to the .cnf) | none | Folder of hd0..hd2.hdd (default: CFDC_DISKS_DIR). |

### Cromemco Dazzler graphics

Cromemco; ports 0E-0F.
Stock software expects 0E/0F; moving it needs patched software.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `DAZZLER` | on / off | `off` | Install the Dazzler. |
| `DAZZLER_BASE` | hex 00–FE | `0E` | Strapped port pair. Stock Dazzler software expects 0E; moving it needs patched software. |
| `DAZZLER_DISPLAY` | host:port | none | dazzler-display address, e.g. 127.0.0.1:13750. |
| `DAZZLER_AUTOSTART` | on / off | `off` | Start dazzler-display with cpmemu (needs DAZZLER_DISPLAY on this machine). |

### Cromemco SDI colour graphics

Cromemco; ports 80-83.
Port 40 is used only with SDI_48KTP; the 48KTP pages sit at 4000-FFFF when banked in.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `SDI` | on / off | `off` | Install the SDI. |
| `SDI_HOST` | IPv4 host | none | sdi-display host (unset = no display). |
| `SDI_PORT_TCP` | 1–65535 | `13752` | sdi-display TCP port. |
| `SDI_48KTP` | 0–2 | `0` | 48KTP dual-port RAM boards (banks 5/6 on port 40h, 4000-FFFF). |
| `SDI_AUTOSTART` | on / off | `off` | Start sdi-display with cpmemu (needs SDI_HOST on this machine). |

### IMSAI VIO video

IMSAI.
Memory only, no ports: 4K block, screen RAM then firmware ROM. Keyboard: a serial channel set to vio: (stock: SIO2 CHB, ports 04/05).

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `VIO` | on / off | `off` | Install the VIO: screen RAM at VIO_BASE, firmware ROM 2K above it. |
| `VIO_BASE` | hex 0000–FFFF | `F000` | The board's 4K block (switch SW1). The stock firmware only works at F000. |
| `VIO_ROM` | path (relative to the .cnf) | none | Firmware HEX file for the 2K socket; none = empty socket. Unset = rom\viofm1.hex beside cpmemu. A ROM = image inside the VIO's block stops cpmemu (exit 2): boot a VIO machine from mpu-a-rom.hex at D800. |
| `VIO_HOST` | IPv4 host | none | vio-display host (unset = no display). |
| `VIO_PORT_TCP` | 1–65535 | `13758` | vio-display TCP port. |
| `VIO_AUTOSTART` | on / off | `off` | Start vio-display with cpmemu (needs VIO_HOST on this machine). |

### Processor Technology VDM-1 video

Processor Technology; ports C8-CB; decodes a 4-port block.
1K screen RAM at CC00 and one port, C8, which the board answers at C8-CB. Stock software expects CC00 and C8.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `VDM` | on / off | `off` | Install the VDM-1: 1K screen RAM at VDM_BASE, one port at VDM_PORT. |
| `VDM_BASE` | hex 0000–FFFF | `CC00` | Screen RAM address, a 1K boundary (ADDRESS SELECT). Stock software expects CC00. |
| `VDM_PORT` | hex 00–FC | `C8` | The port, a multiple of 4 (the board answers all four). Stock software expects C8. |
| `VDM_VIDEO` | `normal` / `reverse` / `off` | `normal` | Switches SW1-SW2: white on black, black on white, or no picture. |
| `VDM_CURSOR` | `steady` / `blink` / `off` | `steady` | Switches SW3-SW4: what bit 7 of a character does (an inverse cell). |
| `VDM_CONTROL` | `show` / `show-crvt` / `blank-crvt` / `cursor-only` | `show` | Switches SW5-SW6: control characters shown or blank, CR/VT blanking, or cursor blocks only. |
| `VDM_CHARSET` | `6574` / `6575` / `6576` | `6574` | The character ROM (IC4): MCM6574, MCM6575 or MCM6576. |
| `VDM_HOST` | IPv4 host | none | vdm-display host (unset = no display). |
| `VDM_PORT_TCP` | 1–65535 | `13759` | vdm-display TCP port. |
| `VDM_AUTOSTART` | on / off | `off` | Start vdm-display with cpmemu (needs VDM_HOST on this machine). |

### VDM-1 parallel keyboard

Ports 04-05.
Part of the VDM card, on with it unless VDM_KBD = off: a parallel ASCII keyboard as z80pack fits on an 88-PIO. Keys come from the vdm-display window and the cpmemu console.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `VDM_KBD` | on / off | `on` | The VDM card's parallel keyboard (needs VDM = on). |
| `VDM_KBD_PORT` | hex 00–FE | `04` | Keyboard status port, even; data is the next port. Stock software expects 04. |
| `VDM_KBD_BACKSPACE` | `bs` / `del` | `bs` | What the Backspace key sends: bs (08, ^H) or del (7F, which CP/M 1.4 needs to erase). |

### Processor Technology CUTS cassette

Processor Technology; ports FA-FB.
Two ports: status / control, then data. Bytes, not sound: tapes are Solace .SVT files, recorded and played with MON&gt; TAPE.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `CUTS` | on / off | `off` | Install the CUTS cassette interface: two tape units, Solace .SVT tapes. |
| `CUTS_PORT` | hex 00–FE | `FA` | Status / control port, even; data is the next port. Processor Technology software expects FA; altair-vdm uses 06 (the Tarbell is at F8-FC). |
| `CUTS_SPEED` | `real` / `fast` | `real` | Tape speed: real 1200 or 300 bps in emulated time, or fast (the next byte as soon as the program has read the last). |
| `CUTS_TAPE1` | text | none | Tape in unit 1 at start: an .SVT file (a bare name is looked for in CUTS_TAPES), or none. |
| `CUTS_TAPE2` | text | none | Tape in unit 2 at start (as CUTS_TAPE1). |
| `CUTS_TAPES` | path (relative to the .cnf) | none | Folder for bare tape names (default: tapes, beside cpmemu). |

### Cromemco bank select

Cromemco; ports 40.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `CROMEMCO_BANK` | on / off | `off` | Cromemco one-hot banking on 40h + C000-DFFF boot-ROM overlay (replaces MMU). |

### Cromemco D+7A analog I/O

Cromemco; ports 18-1F; decodes a 8-port block.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `D7A` | on / off | `off` | Install the D+7A analog I/O card. |
| `D7A_BASE` | hex 00–F8 | `18` | Jumpered 8-port block (00, 08, ... F8). Also accepted: `D7A_PORT_BASE`. |
| `D7A_HOST` | IPv4 host | `127.0.0.1` | d7a-player host. |
| `D7A_PORT_TCP` | 1–65535 | `13753` | d7a-player TCP port. |
| `D7A_DIG_IN_DEFAULT` | hex 00–FF | `00` | Digital-in value while the player is offline. |
| `D7A_AUTOSTART` | on / off | `off` | Start d7a-player with cpmemu (only when its host is this machine). |

### Am9511 APU

Ports A2-A3.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `APU` | on / off | `off` | Install the Am9511 floating-point coprocessor. |

### Chiptune sound card

Ports B0.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `SOUND` | on / off | `off` | Install the sound card. |
| `SOUND_BASE` | hex 00–FF | `B0` | Bus port the card answers on. Also accepted: `SOUND_PORT`. |
| `SOUND_HOST` | IPv4 host | `127.0.0.1` | sound-player host. |
| `SOUND_PORT_TCP` | 1–65535 | `13751` | sound-player TCP port. |
| `SOUND_CART` | path (relative to the .cnf) | none | Cartridge folder sound-player loads, e.g. ..\carts\tetris. Needed to start the player. |
| `SOUND_AUTOSTART` | on / off | `off` | Start sound-player with cpmemu (only when its host is this machine). |

### Sound card MIDI UART (6850)

Ports B2-B3.
Optional section of the sound card.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `SOUND_MIDI` | on / off | `off` | Fit the sound card's MIDI UART (needs SOUND = on). |
| `SOUND_MIDI_BASE` | hex 00–FE | `B2` | UART base (base = control, +1 = data). Also accepted: `SOUND_MIDI_PORT`. |
| `SOUND_MIDI_BACKEND` | serial backend | `midi:` | Where the MIDI bytes go. |
| `SOUND_MIDI_BAUD` | 0–1000000 | `31250` | TX throttle (0 = unthrottled). |

### IMSAI PTR-300 printer interface

IMSAI; ports F6.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `PTR300` | on / off | `off` | Fit the printer interface. (Without a PTR300 line, a PTR300_BACKEND that isn't off also fits it - the older form.) |
| `PTR300_BACKEND` | serial backend | none | Where printed output goes. Not set = no printer attached (the port reads FF). |
| `PTR300_BASE` | hex 00–FF | `F6` | Bus port the card answers on. Also accepted: `PTR300_PORT`. |
| `PTR300_IDLE_MS` | 0–600000 | `0` | Idle auto form-feed, ms (0 = off). |

### Z80pack MMU

Ports 40 F3.
Shares port 40 with CROMEMCO_BANK (which wins) and the SDI's 48KTP (cpmemu warns).

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `MMU` | on / off | `off` | Z80pack binary bank-select MMU (CP/M 3). Not for Cromemco software. |

### Z80pack real-time clock

Ports 41-42.

| Key | Values | Default | Meaning |
|-----|--------|---------|---------|
| `RTC` | on / off | `off` | Z80pack real-time clock. |

<!-- END GENERATED: cnf-keys -->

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
| 13758 | vio-display (the VIO keyboard comes back on the same link) |
| 13759 | vdm-display |
| 13760 | cpmemu control port (JSON-RPC) |
| 13770 | tek-display / serial-over-TCP wire |
| 13785 | frontpanel-display |
| 13790 | profile-editor web UI |
| 13795 | disk-display |

All loopback (`127.0.0.1`) by default and individually configurable.

---

## Appendix C: Building from source

This section is for the source tree, not the package. CPMEMU is built with the
Microsoft Visual C++ toolchain on Windows. Each component has a `build.bat`
that locates Visual Studio automatically:

```
cd cpmemu
build.bat
```

This produces `cpmemu\build\cpmemu.exe`. The companion programs build the same
way from their own folders (`dazzler-display\`, `tek-display\`, `sdi-display\`,
`d7a-player\`, `frontpanel-display\`, `disk-display\`, `profile-editor\`).
The graphics/audio companions use **SDL3**; their `build.bat` files find a
bundled SDL3 dev package automatically. `sound-player\` is Python: run its
`install.bat`, then `build-exe.bat` to make `sound-player.exe`.

In the source tree, `cpmemu\start.bat` runs `build\cpmemu.exe` with
`build\CPMEMU.CNF`. If that config selects `FIF = fdcserver`, it first starts
fdcServer (installed separately) in the background, serving `build\disks`;
that server keeps running after cpmemu exits, so stop it with
`taskkill /F /IM fdcServer.exe` when you're done.

### The two builds

| Build | Output | Disks | Use |
|-------|--------|-------|-----|
| **cpmemu** (standard) | `cpmemu\build\cpmemu.exe` | **in-process** disk core (`FIF=internal`, what the shipped configs use); optional **fdcServer** over TCP (`FIF=fdcserver`) | normal interactive use |
| **cpmemutk** (turnkey) | `cpmemu\build-tk\cpmemutk.exe` (from `cpmemu\build-tk.bat`) | **in-process** disk core, *no* fdcServer | headless scripted builds / CI |

The turnkey variant is documented in `cpmemu\CPMEMUTK.md`; the rest of this
guide is about the standard build.

The package itself is made by `packaging\make-dist.ps1`, which copies the
already-built programs listed in `packaging\manifest.psd1`.

### On Linux

Linux builds with CMake and GCC. The Ubuntu 24.04 packages it needs are the
`apt-get install` list in `.github/workflows/linux.yml` (the compiler, CMake,
Ninja, Python, and the X11, Wayland, OpenGL and audio development packages
SDL3 uses). SDL3 itself is downloaded and built the first time. From the top
of the source tree:

```
cmake -S . -B build-linux -G Ninja
cmake --build build-linux
ctest --test-dir build-linux
```

Each program lands in its usual `build/` folder (`cpmemu/build/cpmemu`,
`tek-display/build/tek-display`, ...), and `cpmemu/build/` gets the same
runtime files `build.bat` seeds. `packaging/make-dist.sh` makes the Linux
package from the same `manifest.psd1`. `LINUX_PORT.md` in the source tree
has the details.
