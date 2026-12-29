# CPMEMU Linux Port - Plan

Build and run the CPMEMU suite on Linux (x86-64, Ubuntu 24.04 first) from
the same source tree as the Windows build. The Windows build and package
stay exactly as they are.

Status: decisions D1-D6 made 2026-12-18 (all as recommended in section
9). Phase 0 done 2026-12-18. Phase 1 (headless core) done 2026-12-18.
Phase 2 (display programs and autostart) done 2026-12-18. Phase 3
(serial ports) done 2026-12-18 (6.6); MIDI and the real-IMSAI serial test
moved to phase 5 (decided 2026-12-18, see 6.7). Phase 4 (profile
editor, package, docs) done 2026-12-18 (6.11, 7). Released as the
1.7 Linux preview on 2026-12-19, tested under WSL only. Phase 5 is
paused (Neil, 2026-12-29) until a real Linux machine is set up; see
"Phase 5 machine" in section 10. Section 5
records how the platform layer changed from the plan.

## Contents

1. Goals
2. Non-goals
3. Ground rules
4. What the survey found
5. The platform layer
6. Design, area by area
7. Build system
8. Testing without a Linux PC
9. Decisions
10. Phases
11. Risks

---

## 1. Goals

- **cpmemu and cpmemutk build and run on Linux** with the same profiles,
  ROMs, disks and MON> commands as on Windows.
- **The display programs run on Linux**: tek-display, dazzler-display,
  sdi-display, disk-display, d7a-player and frontpanel-display, started
  by cpmemu's autostart as on Windows.
- **Host serial ports and MIDI work on Linux**, so a real IMSAI can be
  driven over a USB serial adapter.
- **One source tree.** A fix made on one platform is a fix on both.
- **A Linux package**: an unpack-and-run `.tar.gz`, like the Windows zip.
- **A Linux build on every push** (GitHub Actions), so Linux doesn't
  quietly break while work happens on Windows.

## 2. Non-goals

- macOS. Most of the POSIX work carries over, but it is not tested or
  shipped.
- Distribution packages (`.deb`, Flatpak, Snap) or installing into
  `/usr/bin`. The Linux package unpacks into one folder and runs from
  there, as the Windows zip does.
- ARM Linux (Raspberry Pi). Probably works; not a target for this plan.
- fdcServer (`FIF=fdcserver`). It is not in the package; the built-in
  disk server (`FIF=internal`) is the Linux path.
- Changing any behaviour on Windows, apart from the path-separator tidy-up
  in the profile templates (section 6.3).

## 3. Ground rules

- **No fork, no `#ifdef` forest.** Windows-only code moves behind a small
  platform layer (section 5). Where a whole file is platform-specific
  (the console, serial ports, starting programs), there are two files:
  `tty_win.c` and `tty_posix.c`, chosen by the build. A `#ifdef _WIN32`
  inside an ordinary source file is the exception, kept to a line or two.
- **Windows stays the reference.** Every phase ends with the Windows build
  rebuilt and ZEXALL passing on Windows, as well as on Linux.
- **The core stays SDL-free** (decision D2, section 9). cpmemu and
  cpmemutk keep running headless with no graphics libraries.

## 4. What the survey found

A search of the source tree on 2026-12-18 (about 62,000 lines of C).

| Part | Size | Windows use | Port difficulty |
|---|---|---|---|
| cpmemu core | ~32,000 lines, 31 files touch Win32 | Sockets, console, serial, starting programs, MIDI, timers | Medium |
| fifc (built-in disk server) | ~4,000 lines | `_findfirst` in 2 files | Low: already uses `/` and `stat` |
| Cromemco FDC, TU-ART, WDI (from z80pack) | - | None: Linux code with Windows stand-in headers | None |
| 6 display programs (SDL3) | ~22,000 lines | Winsock startup, console check, COM ports in 2 | Low |
| profile-editor | ~2,400 lines | `CreateProcess` with pipes, `FindFirstFile` | Low |
| sound-player (Python) | - | winmm MIDI through ctypes | Low |
| mcp-bridge (Python) | - | None | None |
| Build and packaging | 11 `build.bat`, `make-dist.ps1` | MSVC, PowerShell | Medium |

What makes the port easier than its size suggests:

- **The core has no threads.** One loop polls everything, so there are no
  thread or lock calls to port.
- **Every display is a separate program talking TCP.** No shared memory,
  pipes or window handles between programs.
- **The socket code is standard BSD sockets** under Winsock names
  (`closesocket`, `ioctlsocket`, `WSAGetLastError`, `INVALID_SOCKET`).
  Those map one-for-one.
- **The front panel already builds its SDL3 path** (`WANT_SDL`); the
  z80pack X11 and Win32 paths are not compiled.
- **Arrow and function keys already become ANSI escape sequences** on
  Windows (`push_vk_sequence` in `tty.c`). A Linux terminal sends the same
  sequences, so they pass straight through.
- **Snapshots write RAM as plain bytes**, not C structs, so Linux's 64-bit
  `long` doesn't change the file format.

Counts behind the plan: 122 `INVALID_SOCKET`, 46 `closesocket`, 29
`WSAGetLastError`, 23 `WSAStartup`, 58 `_stricmp`/`_strnicmp`, 21
`QueryPerformanceCounter`/`Frequency`, 13 `Sleep`, 8 `_mkdir`, 9 files use
`MAX_PATH`, 91 uses of `long` to audit (section 11).

## 5. The platform layer

One header, `common/plat.h`, shared by cpmemu, cpmemutk and fifc (the
display programs join in phase 3). It is header-only: there are no
`plat_win.c` / `plat_posix.c` files.

**Changed during phase 1.** The plan was a set of new `plat_*` names
(`plat_closesocket`, `plat_now_us`, ...) replacing the Win32 calls
throughout. Instead, on Linux `plat.h` supplies the Win32 and Winsock
names the code already uses, with POSIX bodies. The Windows build then
compiles exactly the code it compiled before: no call site changed, so
nothing on Windows can have moved. On Windows `plat.h` adds only
`PLAT_EXE`, `PLAT_SEP`, `PLAT_SEP_S` and a no-op `plat_fix_path`.

Each source file keeps its Windows includes inside `#ifdef _WIN32` and
then includes `plat.h`. (Including `windows.h` everywhere instead would
bring its `IN` / `OUT` macros into files that use those words.)

What `plat.h` supplies on Linux:

| Area | Names | Linux body |
|---|---|---|
| Types | `DWORD`, `WORD`, `BYTE`, `BOOL`, `UINT`, `ULONGLONG`, `LONGLONG`, `LARGE_INTEGER`, `SYSTEMTIME`, `MAX_PATH` | `<stdint.h>` types, `PATH_MAX` |
| Sockets | `SOCKET`, `INVALID_SOCKET`, `SOCKET_ERROR`, `closesocket`, `ioctlsocket` (`FIONBIO`, `FIONREAD`), `WSAStartup`, `WSAGetLastError`, `WSAEWOULDBLOCK`, `WSAECONNREFUSED` | `int`, `-1`, `close`, `fcntl` / `ioctl`, ignore `SIGPIPE`, `errno` (with `EINPROGRESS` reported as would-block) |
| Strings | `_stricmp`, `_strnicmp`, `_strdup`, `strtok_s`, `localtime_s` | `strcasecmp`, `strncasecmp`, `strdup`, `strtok_r`, `localtime_r` |
| Time | `QueryPerformanceCounter` / `Frequency`, `GetTickCount`, `GetTickCount64`, `Sleep`, `GetLocalTime` | `clock_gettime(CLOCK_MONOTONIC)` in nanoseconds, `nanosleep`, `localtime_r` |
| Files | `_access`, `_stat`, `_mkdir`, `GetFileAttributesA`, `CreateDirectoryA`, `GetFullPathNameA`, `GetModuleFileNameA`, `_findfirst` / `_findnext` / `_findclose` | `access`, `stat`, `mkdir(p, 0777)`, folding `.` and `..` by name (no disk access), `readlink("/proc/self/exe")`, `opendir` with a case-blind `*` / `?` match |
| Other | `GetCurrentProcessId`, `GetLastError` | `getpid`, `errno` |
| Other (phase 2) | `LONG`, `InterlockedExchange`, `DeleteFileA`, `WSAEINTR`, `WSAECONNRESET` | `int`, `__atomic_exchange_n`, `unlink`, `EINTR`, `ECONNRESET` |
| New | `PLAT_EXE`, `PLAT_SEP`, `PLAT_SEP_S`, `PLAT_NFDS`, `plat_fix_path`, `plat_close_inherited_fds` | `""`, `'/'`, `"/"`, highest descriptor + 1, `\` to `/` (section 6.3), close descriptors 3 and up before `exec` |

`timeBeginPeriod` and the console handler in `main.c` stay under
`#ifdef _WIN32`; Linux has a signal handler instead (D1).

Started programs must not inherit cpmemu's listening ports. Rather than
creating every socket with `SOCK_CLOEXEC`, a forked child calls
`plat_close_inherited_fds()` just before `exec` (`docs_open_posix.c`
and `autostart_posix.c`). Windows gets the same effect from the handle
list in `autostart_win.c`.

**One Winsock name means something else on Linux** (found in phase 2):
`select()`'s first argument. Winsock ignores it and every call passed 0;
POSIX reads it as the highest descriptor + 1, so with 0 nothing is ever
ready. On Linux no card ever finished connecting to its display. Each
call now passes `PLAT_NFDS(sock)`: 0 on Windows (the code is unchanged
there), `sock + 1` on Linux. Linux also reports a refused connect as
writable (not in the except set, as Winsock does); every call site
already checks `SO_ERROR`, so that needed no change.

The z80pack Cromemco sources (FDC, TU-ART, WDI) already target Linux.
Their Windows stand-in headers (`unistd.h`, `sys/poll.h`, `sys/time.h`)
now pass through to the real ones on Linux with `#include_next`.
`cromemco_tuart_card.c` can't include `plat.h` (z80pack's `sim.h` has its
own `BYTE` / `WORD`), so it has a local `GetTickCount` on Linux.

## 6. Design, area by area

### 6.1 Sockets (about 25 core files, all display programs)

Mechanical: replace the Winsock names with the `plat.h` names. Files with
the most: `serial_modem.c`, `serial_tcp.c`, `control.c`, `cromemco_d7a_card.c`,
`cromemco_sdi.c`, `dazzler.c`, `panel.c`, `diskview.c`, `fifc/fif_server.c`,
`fifc/fif_http.c`. `serial_modem.c` also uses `GetTickCount` (32-bit) nine
times: move to `plat_ticks_ms`.

Linux sends `SIGPIPE` when writing to a closed socket and kills the
process. cpmemu and every display program ignore `SIGPIPE` at start (or
use `MSG_NOSIGNAL` on `send`).

### 6.2 Console: `tty_posix.c`

`tty.h` is already a clean interface. `tty.c` becomes `tty_win.c`
unchanged, and `tty_posix.c` provides the same functions:

- **Raw mode** with `termios`: `cfmakeraw`-style flags with `ISIG` off, so
  Ctrl-C (0x03), Ctrl-Z (0x1A) and Ctrl-\ (0x1C) arrive as bytes. Ctrl-C
  and Ctrl-Z go to CP/M, as on Windows; Ctrl-\ is the monitor key, as on
  Windows. The saved mode is restored at exit and on a fatal signal.
- **Input** with `poll()` on stdin, then `read()`. The same path serves a
  terminal and a pipe (cpmemutk, test harnesses), so no separate pipe code
  is needed. The 1 ms throttle on status polls stays.
- **Keys** need no mapping: the terminal already sends `ESC [ A` and so
  on.
- **Output: code page 437.** On Windows, `tty_init` sets the console to
  code page 437, so CP/M's high bytes (box drawing, the IBM graphics set)
  show as intended. Linux terminals use UTF-8. When stdout is a terminal,
  `tty_tx` translates bytes 0x80-0xFF through a CP437-to-UTF-8 table. When
  stdout is a pipe or file, bytes go out unchanged so test captures match
  Windows byte for byte. Decision D5.
- **Exit**: see decision D1. Signals: `SIGTERM` and `SIGHUP` (terminal
  window closed) set the stop flag, the same as Windows' close event.
  `SIGINT` can't arrive from the keyboard with `ISIG` off; if one is sent
  with `kill`, it also stops.

### 6.3 Paths

**Exe folder.** `exe_dir` in `autostart.c`, `bglog.c`, `companions.c` and
`common/winpos.h` all find the program's folder; they move to
`plat_exe_dir`.

**Separators in profiles.** About 45 lines in the shipped profiles use
`\`, for example `ROM = ..\rom\memon80.hex` and
`PATH = ..\disks\DCDD\`. Two changes:

1. The profile templates change to `/`. Windows accepts `/` in every path
   cpmemu opens, so the same file works on both. `default.cnf` and GUIDE
   Appendix A are regenerated by the build as now.
2. On Linux, `plat_fix_path` turns `\` into `/` in every value read from a
   path key (the descriptor table in `card_desc.c` knows which keys are
   paths) and in `diskmap.json`. This keeps a user's old Windows profile
   working when copied over.

**Paths cpmemu builds itself**: `logs\%s.log` in `bglog.c`, the
`..\..\<name>\build\` dev-tree search in `autostart.c`, and the backslash
literals in `tooling.c` (6), `monitor.c` (4), `card_desc.c` (2),
`control.c`, `serial_com.c`, `docs_open.c`. These use `PLAT_SEP` or `/`.

**Filename case.** Linux filenames are case-sensitive. Checked: every ROM
the profiles name matches its file's case. Still to check in phase 1:
CNF keys that name files (carts, phonebook, CFDC disk images), the
`.unpacked` folders, and fifc (section 6.9).

### 6.4 Program names

`companions.c` names each display program with `.exe` built in
(`"tek-display.exe"` and six more), and `tooling.c` and `autostart.c`
compare against `"sound-player.exe"`. These become a bare name plus
`PLAT_EXE`. MON> CARDS and the autostart log show the name as the
platform spells it.

### 6.5 Starting the display programs: `autostart_posix.c`

`autostart.c` becomes `autostart_win.c`. The Linux version keeps the same
behaviour with different tools:

| Job | Windows | Linux |
|---|---|---|
| Find the program | beside cpmemu, else the dev-tree build folder | same, with `PLAT_EXE` |
| Skip it if already running | TCP table (`GetTcpTable`): something listens on its port | read `/proc/net/tcp` for a listening socket on that port |
| Start it | `CreateProcess`, stdout and stderr to `logs/<name>.log`, stdin from `NUL` | `fork` + `execv`; child opens `/dev/null` and the log, `dup2`s them |
| Close it when cpmemu exits, even on a crash | Job Object with kill-on-close | child calls `prctl(PR_SET_PDEATHSIG, SIGTERM)` before `execv`, and checks the parent is still alive |
| Don't take keyboard focus | `SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0` + a guard that puts the terminal back in front | the same SDL hint; the guard is dropped (window managers mostly honour the hint, and there is no portable way to refocus a terminal) |
| Let sound-player clean up | connect and hang up its port, wait up to 3 s | same; a Linux sound-player isn't a PyInstaller one-file exe, so this matters less |

`fork` is used instead of `posix_spawn` because `PR_SET_PDEATHSIG` must be
set in the child before it runs the program.

Built in phase 2. Details: the child resets `SIGPIPE` (cpmemu ignores it,
and an ignored signal survives `exec`); a failed `exec` is reported back
through a close-on-exec pipe, so the log says "could not start" rather
than "started"; a companion's command line is split into arguments with
`"` quoting. On a normal exit cpmemu sends `SIGTERM`, waits up to 2 s,
then `SIGKILL`. In the dev tree the programs are found in
`<name>/build/`, where CMake puts them.

### 6.6 Serial ports: `serial_com_posix.c`

`serial_com.c` becomes `serial_com_win.c`. The Linux version opens the
device with `O_RDWR | O_NOCTTY | O_NONBLOCK`, sets raw mode, speed and
data/parity/stop with `termios`, and keeps the same ring buffer and
`tick()` shape. The CNF syntax keeps its form with a Linux device name
(decision D3):

```
SIO2_CHA = com:/dev/ttyUSB0:9600,8N1
```

tek-display and d7a-player each have their own copy of COM-port code
(`--serial COMx[:BAUD]`). It moves into one shared `common/hostserial.h`
used by both, with the Windows and Linux versions side by side.

As built: `common/hostserial.h` is header-only and is used by all three
programs (`serial_com_posix.c` is a ring buffer on top of it, the same
shape as `serial_com_win.c`). On Linux:

- The port opens non-blocking, raw, `CLOCAL | CREAD | HUPCL`, no XON/XOFF,
  `VMIN = VTIME = 0`, and raises DTR and RTS as the Windows code does.
  Only standard speeds are accepted. A permission error says to join the
  `dialout` group.
- A `read()` that returns 0 does **not** mean "unplugged": with
  `VMIN = VTIME = 0` it is the normal "nothing waiting" answer. A hang-up
  is found with `poll()` (`POLLHUP` / `POLLERR` with no data), and the
  port is closed with "device closed (hang-up)".
- A full output buffer (`EAGAIN`) drops the byte, as a real UART with no
  handshake would.
- Device names can be long (`/dev/serial/by-id/...`), so the name buffers
  grew to 256 characters.

Tested in WSL on `socat` pseudo-terminal pairs: Memon/80 and CP/M 2.2
over `com:` (banner, boot, DIR), tek-display drawing from the line and
sending keys back, d7a-player counting ADC frames with no bad checksums.
Real hardware over `usbipd` is still to do.

### 6.7 MIDI

- **cpmemu** (`serial_midi.c`, winmm `midiOut*`): the Linux version uses
  the ALSA sequencer (`libasound2`). `midi:<name>` picks an ALSA client by
  name, as it picks a winmm device by name on Windows. `midi_parse.c`
  (message framing, SysEx) is shared unchanged.
- **sound-player** (`audio.py`, winmm through ctypes): already uses `mido`
  to read files. On Linux it sends through `mido` with the
  `python-rtmidi` backend. `sidplayfp` is a standard Linux package.
- **Testing in WSL**: not possible as planned. Found 2026-12-18: the WSL
  kernel is built without the ALSA sequencer (`# CONFIG_SND_SEQUENCER is
  not set`; `/dev/snd` holds only `timer`), so no ALSA client, software
  synth or `python-rtmidi` port can exist there. Decided 2026-12-18: MIDI
  (cpmemu and sound-player) moves to phase 5 and is built and tested on
  real Linux. Until then `midi:` on Linux reports "MIDI output is not supported on
  Linux yet" and the channel stays idle.

### 6.8 Timing

`main.c`'s speed control uses `QueryPerformanceCounter` and `Sleep`, and
`timeBeginPeriod(1)` for 1 ms sleep accuracy. Linux `nanosleep` is
already that accurate. All of it moves to `plat_now_us` and
`plat_sleep_ms`. `speed_meter.c`, `disk_timing.c`, `panel.c`,
`diskview.c` and `serial_modem.c` move to `plat_ticks_ms`.

### 6.9 fifc (built-in disk server)

- `_findfirst` in `fif_directory.c` and `fif_http.c` becomes `opendir`,
  which the fifc test programs already use. `fif_os.h` gains the
  `dirent.h` include on Linux.
- **Case**: the directory builder already sorts host names ignoring case
  and keeps each file's real host name for reads and writes, so a file
  `game.com` shows to CP/M as `GAME.COM` and is opened by its real name.
  New on Linux: two host files whose names differ only in case
  (`GAME.COM` and `game.com`) would both appear as `GAME.COM`. The
  directory builder keeps the first (upper case sorts first) and logs a
  warning about the second. Done in phase 1, and it matters more than it
  looks: the builder renames each host file to its 8.3 upper-case name,
  and on Linux `rename()` silently replaces an existing file, so without
  this check `game.com` would overwrite `GAME.COM`. The warning goes to
  `logs/cpmemu.log` through `fif_warn_hook`.
- **Case in diskmap paths** (found in phase 1): the shipped
  `diskmap.json` says `hd-mbasic.unpacked` for the folder
  `hd-MBASIC.unpacked`. On Linux a drive path that doesn't exist as
  spelled is looked up again ignoring case (`fif_stat_ci`), for the
  diskmap and for MON> MOUNT.
- New files CP/M creates are named in upper case, as now.

### 6.10 Display programs

Each display program's Windows code is small:

- Winsock startup and the socket names: `plat.h`.
- `GetStdHandle`/`GetFileType` to check whether stdout is a console
  (dazzler, sdi, disk-display): `isatty` on Linux.
- `GetModuleFileNameA` (tek-display, `common/winpos.h`): `plat_exe_dir`.
- COM ports (tek-display, d7a-player): `common/hostserial.h` (section 6.6).

`common/winpos.h` (window places) is otherwise plain SDL3. Window
positions behave differently under Wayland, where programs can't place
their own windows; the saved size still applies. Under X11 and WSL both
work.

As built in phase 2: each program's Windows includes sit under
`#ifdef _WIN32` with `plat.h` after them; the parent-console attach is
Windows-only (on Linux the output already goes where it was sent).
`winpos.h` needed no change (`SDL_GetBasePath` ends in the platform's
separator). tek-display builds its hardcopy paths with `PLAT_SEP_S`.
`--serial` in tek-display and d7a-player says "not on Linux yet" until
phase 3. d7a-player stops on `SIGINT`/`SIGTERM`/`SIGHUP` as it does on
Ctrl-C under Windows. The vendored Tek decoder's Ctrl-W "screen dump"
runs `scrot` through `system()`; on Linux it does nothing, so a byte in
the Tek stream can't start a host program. The front panel builds its
z80pack SDL path (`WANT_SDL`) and links OpenGL.

### 6.11 profile-editor and docs_open

- `api.c` runs `cpmemu --dump-schema` and `--dry-run` with
  `CreateProcess` and pipes: on Linux, `posix_spawn` with a pipe for
  stdout.
- `FindFirstFile` (listing profiles and ROMs): `opendir`.
- Opening the browser and opening a manual: `plat_open_url`
  (`xdg-open`).

As built: the editor's Win32 calls stayed; `plat.h` gained the few it was
missing on Linux (`FindFirstFileA` family on top of `_findfirst`,
`CopyFileA`, `MoveFileExA` as `rename`, `SD_SEND`, `_strtoui64`) and
`plat_open_url` (shared with `docs_open_posix.c`). Only `run_cpmemu`
(fork/exec with a pipe) and `GET /api/host` have separate Linux code.
Lessons:

- The listening socket needs `SO_REUSEADDR` on Linux, or a restarted
  editor can't listen while the last run's connections sit in TIME_WAIT.
  (Windows uses `SO_EXCLUSIVEADDRUSE`.)
- A profile written on Windows has `#> tek-display.exe ...` lines. The
  editor compares them as cpmemu does (ignoring `.exe` and `\` vs `/`),
  so opening it on Linux doesn't rewrite them.
- `cnf.c`'s own `dup()` clashed with POSIX `dup()`; renamed `str_dup`.

Tests: `--roundtrip` and `api_check.py` run in `ctest` on Linux.
`ui_check.py` (headless Chrome) stays Windows-only.

### 6.12 Line endings of CP/M files

The repo stores every text file with LF line endings; Windows git
(`core.autocrlf=true`) adds CR on checkout. CP/M needs CRLF, so the
`.MAC`, `.ASM`, `.SUB`, `.TXT` files in `Demos/` and in the `.unpacked`
disk folders only work because of that Windows setting. A Linux clone
checks them out with LF, and M80 and ED then fail on them.

Fix in phase 1: a `.gitattributes` that marks the CP/M side as
`text=auto eol=crlf` (the `.unpacked` folders and the CP/M source in
`Demos/`), leaving binaries (`.COM`, `.REL`) alone. Windows checkouts
don't change; Linux checkouts get CRLF for those files only. C sources and
shell scripts stay LF on Linux.

### 6.13 Python tools

- `tests/config/*.py`, `packaging/gen-cnf-ref.py` and
  `tests/boot/boot_smoke.py` name `cpmemu.exe`. They take the program
  name from one helper that adds `.exe` on Windows only.
- mcp-bridge needs nothing.

## 7. Build system

**CMake for Linux; `build.bat` stays for Windows** (decision D4). One
top-level `CMakeLists.txt` builds every C program:

- targets `cpmemu`, `cpmemutk`, `tek-display`, `dazzler-display`,
  `sdi-display`, `disk-display`, `d7a-player`, `frontpanel-display`,
  `profile-editor`;
- GCC with `-O2 -Wall`; new warnings are fixed, not silenced
  (MSVC builds with `/W3` today, so expect a batch on the first build);
- `ctest` runs ZEXALL through cpmemutk and the four Python checks
  `build.bat` runs today (`keys.py`, `default_cnf.py`,
  `gen-cnf-ref.py --check`, `companions_check.py`);
- **source lists can't drift**: a small check (in `ctest` and in
  `build.bat`) compares the `.c` files each Windows `build.bat` compiles
  with the CMake target's list, ignoring the `_win`/`_posix` pairs.

**SDL3**: Ubuntu 24.04 is not expected to package SDL3; phase 0 checks
with `apt show libsdl3-dev`. The build uses the system SDL3 if CMake finds one; otherwise it builds SDL3
3.4.4, the version the Windows build uses, from source with
`FetchContent`. Linux needs `libasound2-dev` (MIDI) and the usual X11,
Wayland and PulseAudio/PipeWire development packages for SDL3's video
and audio.

**Package**: `packaging/make-dist.sh` builds
`dist/cpmemu-<ver>-linux-x64.tar.gz` from the same
`packaging/manifest.psd1` allow-list (read by a small Python helper), with
`libSDL3.so` beside the programs and an `$ORIGIN` run path, so the package
needs no installed SDL3. `start.bat`, `GameNight.bat` and the other
launchers get `.sh` versions.

As built: `make-dist.sh` runs `make_dist_linux.py`, which reads
`manifest.psd1` itself (no PowerShell). It leaves out `sound-player` (phase
5) and the VC++ DLLs, and copies `libSDL3.so.0` from SDL3's build folder.
The display programs have RUNPATH `$ORIGIN:$ORIGIN/../../build-linux/...`
(CMake's `BUILD_RPATH_USE_ORIGIN`), so the same binaries run in the dev tree
and in the package. Tested: the tar.gz unpacked by a new Linux user into an
empty folder boots CP/M from `start.sh`, `GameNight.sh` opens all its
windows (under Xvfb) and they close with cpmemu, and `profile-editor` lists
the profiles.

## 8. Testing without a Linux PC

**WSL 2 with Ubuntu 24.04** is the main test machine. It covers:

| What | In WSL | How |
|---|---|---|
| GCC + CMake build | Yes | |
| cpmemu, cpmemutk, ZEXALL, CP/M boot | Yes | Ubuntu terminal |
| Display windows | Yes | WSLg shows Linux windows on the Windows desktop |
| SDL audio (d7a-player) | Yes | WSLg's sound support |
| TCP between programs | Yes | |
| Real serial port to the IMSAI | Yes | `usbipd-win` attaches the USB serial adapter to WSL |
| MIDI | No | WSL's kernel has no ALSA sequencer (see 6.7) |
| Filename case | Only from WSL's own disk | see below |

**The repo is cloned into WSL's own disk** (`~/CPMEMU`), not used through
`/mnt/d/VisualStudio/CPMEMU`. Windows drives seen from WSL ignore filename
case, which would hide exactly the bugs this port needs to find, and they
are also much slower to build on. Work moves between the two copies by
`git push` and `git pull`.

**GitHub Actions** runs on every push: Ubuntu 24.04, CMake build of every
program, `ctest` (ZEXALL, the Python checks, and `autostart`). No
hardware tests there.

**Display tests run on Xvfb**, a hidden X server, in WSL and in GitHub
Actions: `tests/companions/autostart_check.py` (in `ctest`) starts
cpmemu with GameNight and with the disk display, checks each program
starts and its link comes up (from the window titles, via `xwininfo`),
and that all of them close when cpmemu gets `SIGTERM`, `SIGKILL` or QUIT.
Nothing appears on the Windows desktop, so the tests can run while the
PC is in use. WSLg is for looking at the windows by hand.

**A final check on real Linux** before shipping (a USB live stick is
enough): window behaviour under a real window manager and Wayland, real
MIDI hardware, and serial without `usbipd`.

## 9. Decisions

All six were made on 2026-12-18 as recommended below.

| # | Decision | Options | Chosen |
|---|---|---|---|
| D1 | How to exit on Linux (Windows uses Ctrl-Break, which Linux terminals don't have) | (a) Ctrl-\ then `QUIT` at MON>, plus closing the terminal; (b) add a key, e.g. Ctrl-\ twice | (a): `QUIT` already exists, and every Ctrl key may be used by some CP/M program |
| D2 | SDL3 in the core, for starting programs, timers and directory listing | yes / no | No: cpmemu and cpmemutk stay headless with no graphics libraries, and the code it would replace is small |
| D3 | Serial port names in profiles | (a) `com:/dev/ttyUSB0`; (b) a new `tty:` backend name | (a): one backend name on both platforms, and the profile editor needs no new type |
| D4 | Build system | (a) CMake on Linux, `build.bat` on Windows, plus a source-list check; (b) CMake on both | (a) now; (b) can follow once CMake has proven itself |
| D5 | CP/M's high bytes on a Linux terminal | (a) translate CP437 to UTF-8 when stdout is a terminal; (b) pass through raw | (a): matches what Windows shows |
| D6 | Profile path separators | (a) change the templates to `/` and convert `\` on Linux; (b) convert only | (a): clean templates, and old profiles still work |

## 10. Phases

Each phase ends with: the Windows build rebuilt and ZEXALL passing on
Windows; Linux building with no new warnings.

| Phase | Work | Done when | Estimate |
|---|---|---|---|
| 0. Set-up | Ubuntu 24.04 in WSL, repo cloned to `~/CPMEMU`, packages installed, GitHub Actions skeleton | `cmake --version` and `gcc` run; an empty workflow passes | 0.5-1 d |
| 1. Headless core | `plat.h` + `plat_*.c`; sockets, timing, paths, `.exe` names; `tty_posix.c`; fifc `opendir` + case rule; profile templates to `/`; `.gitattributes` for CP/M line endings (6.12); CMake for cpmemu + cpmemutk; serial, MIDI and autostart report "not on Linux yet" | ZEXALL passes in WSL and in GitHub Actions; the default profile boots CP/M 2.2 from `~/CPMEMU` and DIR, a file copy and MBASIC work; `boot_smoke.py` passes | 5-7 d |
| 2. Display programs | CMake for the six SDL3 programs + SDL3 FetchContent; `autostart_posix.c`; logs; window places | each profile with a display opens it in WSLg through autostart, and it closes when cpmemu exits or is killed | 4-6 d |
| 3. Serial | `serial_com_posix.c`, `common/hostserial.h` for cpmemu, tek and d7a (MIDI moved to phase 5, see 6.7) | Memon/80 and CP/M over `com:`, tek-display and d7a-player `--serial` work on pseudo-terminal pairs in WSL (done) | 1-2 d |
| 4. Editor, package, docs | profile-editor, `plat_open_url`, `make-dist.sh` + `.sh` launchers, Linux sections in GUIDE and the card manuals | the tar.gz unpacked into an empty folder on a clean WSL user runs `start.sh` and boots CP/M | 4-6 d |
| 5. Real Linux, MIDI | test on a live USB stick or spare PC; ALSA MIDI in cpmemu, sound-player on `python-rtmidi` | everything in phase 2-4's "done when" also works there; tek-display `--serial /dev/ttyUSB0` shows MANDEL.COM running on a real IMSAI, with click-to-zoom; the `midi` profile and the tetris cart play through a software synth | 3-4 d |

Total: 17.5-26 working days (phase 3 shrank and phase 5 grew by the MIDI
work). Phase 1 alone gives a usable headless
Linux cpmemu.

### Phase 5 checklist

Things to check on real Linux, beyond the "done when" above:

- [ ] **Front panel switch clicks on time.** In WSL (Neil, 2026-12-18) the
  CP-A clicks came more than a second late. Probably WSLg's audio path (Linux
  sound reaches Windows over a remote-desktop audio link). If they are
  still late on real Linux, look at the audio buffer size frontpanel-display
  asks SDL for.
- [ ] **Companion windows resize.** In WSL (Neil, 2026-12-19) they would
  not. Under WSLg's default (Wayland, with SDL drawing its own borders) the
  corners could not be grabbed. With `SDL_VIDEO_DRIVER=x11` the resize
  cursor appeared, but dragging hung every companion window. All six
  windows are created resizable. If it still fails on real Linux, look first
  at `SDL_SetWindowAspectRatio` under X11, and then at whether the draw loop
  stops during a resize.
- [ ] **Tek over a real serial link** (moved from phase 3). A real IMSAI
  runs MANDEL.COM (`Demos/mandel/`, the Am9511 + Tek 4010 demo; not
  SDIMANDEL, which draws on the SDI board and uses no serial port). Its Tek
  output comes into the Linux PC through a USB serial adapter, and
  `tek-display --serial /dev/ttyUSB0:BAUD` (BAUD set to match the IMSAI's
  serial port) shows it. Clicking to zoom must
  work too, since the click reports go back to the IMSAI the same way. Done
  on Windows in June 2026 (`--serial COMx`, d98ddff); so far the Linux side
  has only run on simulated serial ports (pseudo-terminal pairs) in WSL.
- [ ] MIDI: `midi:` in cpmemu and sound-player on Linux (moved from phase 3,
  see 6.7).

Already checked by hand in WSL by Neil on 2026-12-18, from the package:
SDI Tetris and SDIMAND, the Tek 4010, Dazzler Tetris, FIF mount and
unmount at `MON>`, and the profile editor (browser opened by hand, as WSL
has no `xdg-open`).

### Phase 5 machine

Paused on 2026-12-29 until a real Linux machine is ready. It will most
likely be Neil's laptop (a later-generation Alienware AMD gaming laptop
with a fresh Windows 11 install), from a USB stick or installed beside
Windows, or this PC from a USB stick. Advice given then:

1. **Try a USB stick on the laptop first.** It costs nothing and changes
   nothing. Write Ubuntu 24.04 LTS (the current 24.04.x image, which
   has the newer kernel for new hardware) to an 8 GB stick with Rufus,
   boot from it and pick "Try Ubuntu". Check Wi-Fi, graphics, sound, the
   touchpad, sleep and an external monitor. Wi-Fi and graphics are
   where new gaming laptops most often fall short on Linux.
2. **If that works, install Ubuntu beside Windows on the laptop.** It
   gives phase 5 what it needs: a real Wayland desktop (the window
   resize check), real speakers (MIDI, the panel clicks) and USB ports
   (the serial adapter, when the IMSAI is back). Before installing:
   - Have the BitLocker (Device Encryption) recovery key at hand. It is
     usually on for a fresh Windows 11, and is kept in the Microsoft
     account. Windows may ask for it after the disk is changed.
   - Turn off Fast Startup in Windows. It leaves the Windows disk
     half-hibernated and locked.
   - If the laptop has a second M.2 SSD slot, put Linux on its own SSD
     there: Windows stays untouched and the system is picked at boot.
     Otherwise shrink the Windows partition and use the installer's
     "Install Ubuntu alongside Windows".
   - Leave Secure Boot on; Ubuntu boots with it.
   - Back up first.
3. **Don't install Linux beside Windows on this PC.** It is the
   development machine. A USB stick for a look is fine.
4. **Open: which graphics chip.** "Alienware AMD" may mean an AMD
   processor with an NVIDIA graphics card. AMD Radeon graphics work out
   of the box; NVIDIA needs its own driver, which Ubuntu offers but which
   is more fiddly, more so under Wayland. The laptop's model number
   settles it.

When the machine is ready, phase 5 starts with step-by-step set-up
instructions (USB stick, install, FluidSynth, then the checklist
above), and then, in order:

1. ALSA sequencer output for `midi:` in cpmemu (`serial_midi_posix.c`
   is a stub today), loading libasound only when a `midi:` port is
   used, so cpmemu still runs where ALSA is missing.
2. sound-player on Linux: MIDI through `mido` and `python-rtmidi`, SID
   through Ubuntu's `sidplayfp`; then into the Linux package.
3. A test session on the real machine with the checklist above.
4. Tek over a real serial link, once the IMSAI is available.

Questions still open: whether `midi.sh` starts FluidSynth itself (it
would be installed by the user, not shipped) or the docs only say how;
whether to build a WSL kernel with the ALSA sequencer so MIDI can be
tried in WSL first (about half a day); and whether the Linux
sound-player ships as one ready-to-run program, as on Windows, or as a
Python script that needs Python and two packages.

## 11. Risks

- **GCC finds real bugs.** MSVC at `/W3` lets through things GCC at
  `-Wall` reports (format mismatches, uninitialised variables). Each is a
  small fix, but the first build may take a day of them. They are
  likely real bugs on Windows too.
- **`long` is 64-bit on Linux.** 91 uses of `long` in cpmemu and fifc
  need a look for anything that assumes 32 bits: bit masks, wrap-around,
  and any `long` written to a file or the wire.
- **Window behaviour differs by desktop.** Under Wayland, programs can't
  place their own windows, so saved window places only partly apply, and
  focus-stealing rules vary. WSLg doesn't show these differences, which
  is why phase 5 exists.
- **SDL3 not packaged on Ubuntu 24.04.** Covered by building it from
  source; this adds a few minutes to a clean build and to GitHub Actions
  (cached after the first run).
- **The 1 ms console-poll throttle** was tuned for Windows' slow console
  calls. On Linux `poll()` is cheap; the throttle stays for identical
  behaviour, but CLOCK 0 speed should be measured on both.
