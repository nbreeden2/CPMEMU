# CPMEMU

CPMEMU is an emulator for S-100 bus computers of the late 1970s: the IMSAI
8080, the MITS Altair 8800 and the Cromemco Z-1. It runs CP/M 2.2 and
CP/M 3, Cromemco CDOS and Cromix, and the software written for them. It
emulates the cards those machines were fitted with, including the
graphics, sound and analog cards, and a working front panel.

It is the software side of the IMSAI Reproduction Project, which is
reproducing the original IMSAI S-100 boards.

**Just want to run it?** Ready-to-run packages for Windows and Linux are on
the [CPMEMU-Distribution releases page](https://github.com/nbreeden2/CPMEMU-Distribution/releases/latest).
Nothing to install: unpack and run.

## What it emulates

- **CPU:** Z80, or an 8080. The Z80 core passes all 67 ZEXALL tests.
- **Machines:** IMSAI 8080, Altair 8800 and Cromemco Z-1, each with its own
  boot ROMs and front panel.
- **Disk controllers:**
  - the IMSAI FIF;
  - the Altair 88-DCDD and the FDC+ 8 MB drive;
  - the Cromemco 16FDC and WDI hard disk.
- **Graphics:**
  - the Cromemco Dazzler;
  - the Cromemco SDI with the 48KTP dual-port video RAM board;
  - a Tektronix 4010 storage-tube terminal.
- **Analog and sound:**
  - the Cromemco D+7A analog I/O board (audio out, JS-1 joysticks in);
  - a sound card;
  - MIDI out through a 6850 UART.
- **Other cards:**
  - the Am9511 maths processor;
  - serial cards (SIO-2, 88-2SIO, TU-ART) with a modem;
  - a real-time clock, a paper-tape reader, a printer;
  - the Z80pack-style memory banking that CP/M 3 and Cromix use.

Each machine setup is a **profile**: a text file that lists the cards and
how they are wired. The profiles that ship (IMSAI with CP/M, Altair,
Cromemco with CDOS or Cromix, the Dazzler and SDI demo machines and others)
are in [cpmemu/profiles/](cpmemu/profiles/). The profile editor lets you
change them in a browser.

## The programs

The emulator is one program, `cpmemu`. Each display or sound device is a
separate companion program that cpmemu starts and talks to over a local
TCP connection. A device can also run on another machine, or drive real
hardware.

| Folder | Program |
|---|---|
| [cpmemu/](cpmemu/) | The emulator: CPU, cards, the `MON>` monitor, the control port. Also `cpmemutk`, a headless version for scripted CP/M builds ([CPMEMUTK.md](cpmemu/CPMEMUTK.md)). |
| [dazzler-display/](dazzler-display/) | Cromemco Dazzler window |
| [sdi-display/](sdi-display/) | Cromemco SDI window |
| [tek-display/](tek-display/) | Tektronix 4010 window. Can also be driven by a real machine over a serial port. |
| [d7a-player/](d7a-player/) | D+7A audio and joystick window |
| [frontpanel-display/](frontpanel-display/) | IMSAI, Altair or Z-1 front panel (uses the z80pack panel library) |
| [disk-display/](disk-display/) | Disk activity: drives, heads, sectors |
| [sound-player/](sound-player/) | Sound card player (Python) |
| [profile-editor/](profile-editor/) | Edits profiles in a web browser |
| [fifc/](fifc/) | The FIF disk core: a C port of David McNaughton's fdcServer core |
| [mcp-bridge/](mcp-bridge/) | MCP server, so an AI assistant can drive cpmemu through its control port |
| [common/](common/) | Code shared by the programs: the Windows/Linux layer, serial ports, window places |
| [Demos/](Demos/) | CP/M demo programs with their sources: Mandelbrot sets on the Am9511 + Tek 4010 and on the SDI, classic Dazzler programs and native SDI ports, MIDI |
| [packaging/](packaging/) | Builds the Windows zip and the Linux tar.gz |

The graphics and sound programs use [SDL3](https://libsdl.org/). The
emulator itself does not.

## Building

### Windows

You need Visual Studio with the C++ desktop workload (the Community edition is
fine; CPMEMU is built with Visual Studio 2026), and
the SDL3 3.4.4 development package for Visual C++
(`SDL3-devel-3.4.4-VC.zip` from the SDL releases page), unpacked into
`dazzler-display\SDL3-3.4.4\`. All the graphics and sound programs use that
one copy. To use SDL3 from somewhere else, set `SDL2_DIR` to its folder
before running `build.bat` (the variable keeps its old name).

Each program has a `build.bat` that finds Visual Studio by itself:

```
cd cpmemu
build.bat
```

This makes `cpmemu\build\cpmemu.exe` and seeds `cpmemu\build\` with the ROMs,
profiles and disks it needs. Build the other programs the same way from their
own folders. `cpmemu\build-tk.bat` builds `cpmemutk`. `sound-player\` is
Python: run its `install.bat`, then `build-exe.bat`.

Then `cpmemu\start.bat` runs it.

### Linux

Linux builds with CMake and GCC. On Ubuntu 24.04, install the packages listed
in [.github/workflows/linux.yml](.github/workflows/linux.yml), then from the
top of the tree:

```
cmake -S . -B build-linux -G Ninja
cmake --build build-linux
ctest --test-dir build-linux
```

SDL3 is downloaded and built the first time. Each program lands in its usual
`build/` folder (`cpmemu/build/cpmemu`, `tek-display/build/tek-display`, ...).
The Linux port is new. So far it has been tested under WSL only, and the
sound player and MIDI output are not ported yet. [LINUX_PORT.md](LINUX_PORT.md)
has the details and what is left to do.

### Tests

- `cpmemu\tests\cpu\run-zex.bat` runs ZEXALL, the Z80 instruction test. Run it
  after any change to the CPU.
- `python cpmemu\tests\boot\boot_smoke.py` boots each shipped kind of system
  (IMSAI and Cromemco CP/M, Altair, Z-1, CDOS, Cromix) and checks it reaches
  its prompt.
- On Linux, `ctest` runs these along with the config and profile checks. The
  GitHub Linux workflow runs `ctest` on every push.

## Using it

At the `MON>` prompt, `GO F800` starts the MEMON/80 ROM. Then `BO` at its `>`
prompt boots CP/M to `A>`. To leave, press Ctrl-\ to get back to `MON>`, then
type `QUIT`.

The manuals:

| Document | About |
|---|---|
| [GUIDE.md](GUIDE.md) | Start here: running cpmemu, profiles, disks, the companions |
| [MONITOR.md](MONITOR.md) | The `MON>` monitor: examine, deposit, breakpoints, step, snapshots |
| [FRONT_PANEL.md](FRONT_PANEL.md), [COMPANIONS.md](COMPANIONS.md), [DISK_DISPLAY.md](DISK_DISPLAY.md), [PROFILE_EDITOR.md](PROFILE_EDITOR.md) | The front panel, how the companion programs start, the disk display, the profile editor |
| [SDI_CARD.md](SDI_CARD.md), [D7A_CARD.md](D7A_CARD.md), [APU_CARD.md](APU_CARD.md), [SOUND_CARD.md](SOUND_CARD.md), [MODEM_CARD.md](MODEM_CARD.md), [ALTAIR_FDC.md](ALTAIR_FDC.md), [TEK_DISPLAY.md](TEK_DISPLAY.md) | One manual per card or device |
| [SNAPSHOT.md](SNAPSHOT.md) | Saving and restoring the whole machine |
| [ADDING_A_CARD.md](ADDING_A_CARD.md) | How to add a new S-100 card to the emulator |
| [BENCHMARKS.md](BENCHMARKS.md), [PLAN.md](PLAN.md), [LINUX_PORT.md](LINUX_PORT.md) | Benchmarks, design principles and open work, the Linux port |

## Licence

The CPMEMU code and assets written for this project are released to the
**public domain** ([packaging/licenses/CPMEMU.txt](packaging/licenses/CPMEMU.txt)).
CPMEMU is free and is not a commercial product.

Some parts come from others and keep their own licences:

- the Am9511 core (MIT, Fred Weigel);
- the TU-ART code and the front panel library and artwork (z80pack, Udo Munk and others);
- SDL3 (zlib);
- the FDC+ examples (GPL-3).

CP/M, the CP/M disk images and the Microsoft tools on them belong to their
owners. [packaging/licenses/](packaging/licenses/) covers each one.
