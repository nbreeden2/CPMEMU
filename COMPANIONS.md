# Companion programs

A profile says which cards are in the machine. Some of those cards need a
program on the PC to show or play what they do: the Dazzler and SDI
pictures, the front panel, the disk activity display, the D+7A and sound
card audio, and a Tek 4010 terminal on a serial channel. These are the
companion programs.

cpmemu works out each companion's command line from the profile it has
loaded. It can print those command lines, and it can start the companions
itself when the profile asks it to.

New to companions? Start with the [Quick start](#quick-start). The
numbered sections after it are the reference.

---

## Quick start

### Start everything at once

The shipped `GameNight` profile turns on the Dazzler, SDI, sound card,
D+7A, front panel and a Tek 4010 on SIO-2 channel B, and has cpmemu start
all six companion windows and players:

```
cpmemu --profile GameNight
```

or double-click `GameNight.bat`, which runs just that.

### Have your own profile start a companion

Each companion has an `_AUTOSTART` key. Switch it on beside the card:

```
DAZZLER = on
DAZZLER_DISPLAY   = 127.0.0.1:13750
DAZZLER_AUTOSTART = on
FRONTPANEL = on
FRONTPANEL_AUTOSTART = on
```

In the profile editor, this is the "Start <program> with cpmemu" switch on
the card's panel.

### See what will start

```
cpmemu --profile GameNight --show-companions
```

prints one line per companion and exits without starting anything:

```
dazzler-display.exe 13750                            autostart
sdi-display.exe 13752                                autostart
d7a-player.exe 13753                                 autostart
sound-player.exe --cart carts\tetris --port 13751 --exit-on-disconnect autostart
frontpanel-display.exe --port 13785                  autostart
tek-display.exe --connect 13770                      autostart   (SIO2 CHB)
```

Each line is also the command for starting that companion by hand from
cpmemu's folder.

### Start without the companions

```
cpmemu --profile GameNight --no-autostart
```

boots the same machine and opens no companion windows.

### Read a companion's messages

Companions that cpmemu starts write their output to `logs\<program>.log`
in cpmemu's folder, not to the console. At `MON>`:

```
MON> LOG
MON> LOG DAZZLER
MON> LOG SOUND 50
```

`LOG` alone shows the last 20 lines of cpmemu's own log (section 5).

---

## 1. The companions

| Card key | Program | Address keys | Default port | Autostart key | Command line |
|---|---|---|---|---|---|
| `DAZZLER = on` | `dazzler-display.exe` | `DAZZLER_DISPLAY` (host:port, must be set) | 13750 | `DAZZLER_AUTOSTART` | `dazzler-display.exe 13750` |
| `SDI = on` | `sdi-display.exe` | `SDI_HOST` (must be set), `SDI_PORT_TCP` | 13752 | `SDI_AUTOSTART` | `sdi-display.exe 13752` |
| `VIO = on` | `vio-display.exe` | `VIO_HOST` (must be set), `VIO_PORT_TCP` | 13758 | `VIO_AUTOSTART` | `vio-display.exe 13758` |
| `VDM = on` | `vdm-display.exe` | `VDM_HOST` (must be set), `VDM_PORT_TCP` | 13759 | `VDM_AUTOSTART` | `vdm-display.exe 13759` |
| `D7A = on` | `d7a-player.exe` | `D7A_HOST`, `D7A_PORT_TCP` | 13753 | `D7A_AUTOSTART` | `d7a-player.exe 13753` |
| `SOUND = on` | `sound-player.exe` | `SOUND_HOST`, `SOUND_PORT_TCP`, `SOUND_CART` (must be set) | 13751 | `SOUND_AUTOSTART` | `sound-player.exe --cart carts\tetris --port 13751 --exit-on-disconnect` |
| `FRONTPANEL = on` | `frontpanel-display.exe` | `FRONTPANEL_DISPLAY` (host:port) | 13785 | `FRONTPANEL_AUTOSTART` | `frontpanel-display.exe --port 13785` |
| `DISKVIEW = on` | `disk-display.exe` | `DISKVIEW_DISPLAY` (host:port) | 13795 | `DISKVIEW_AUTOSTART` | `disk-display.exe --port 13795` |
| a serial channel with `_DEVICE = tek` | `tek-display.exe` | the channel's `tcp-listen:PORT` | 13770 | `<card>_<ch>_AUTOSTART` | `tek-display.exe --connect 13770` |

- The port in each command line is the one the profile gives (or the
  default when it gives none). The sound card's `--cart` is the profile's
  `SOUND_CART` (section 2.3).
- The display and player programs listen on their port and cpmemu
  connects to them, retrying until they are there, so they can start
  before or after cpmemu. The VIO link also carries keys back: what you
  type in the vio-display window goes to the serial channel set to
  `vio:` (VIO_CARD.md section 7), and the VDM link carries what you type
  in the vdm-display window to the VDM keyboard (VDM1_CARD.md section 8).
  Tek is the other way round: cpmemu listens on
  the channel's `tcp-listen` port and `tek-display` connects to it.
- `DAZZLER_DISPLAY`, `SDI_HOST`, `VIO_HOST` and `VDM_HOST` have no default. Without them the card
  has no display, so there is nothing to start.
- The disk activity display needs a disk controller run inside cpmemu
  (`FIF = internal`, DCDD, CFDC or TARBELL). With `FIF = fdcserver` or no
  controller it can't be started. See [DISK_DISPLAY.md](DISK_DISPLAY.md).
- The front panel window follows `FRONTPANEL`, not `CPA`. `CPA` is the
  IMSAI CP-A card on port FF; `FRONTPANEL` turns on the graphical panel
  window. See [FRONT_PANEL.md](FRONT_PANEL.md).
- The modem needs no companion: `modem:listen=2323` is reached by any
  terminal program you point at it. See [MODEM_CARD.md](MODEM_CARD.md).
- The sound card's MIDI UART (`SOUND_MIDI`) drives a Windows MIDI device,
  not a companion.

## 2. Profile keys

### 2.1 Autostart

`DAZZLER_AUTOSTART`, `SDI_AUTOSTART`, `VIO_AUTOSTART`, `VDM_AUTOSTART`,
`D7A_AUTOSTART`,
`SOUND_AUTOSTART`, `FRONTPANEL_AUTOSTART`, `DISKVIEW_AUTOSTART`, and `<card>_<ch>_AUTOSTART`
for a serial channel. Values: on/off, yes/no, true/false, 1/0. Default
off.

- **Card off:** the key is ignored silently. Nothing is started and
  `--dry-run` says nothing about it.
- **Can't be started:** when the card is on but its companion can't be
  started, nothing is started and `--dry-run` warns. This happens when:
  - its host is not this machine (anything but `127.0.0.1` or
    `localhost`); start the companion on that machine instead;
  - `DAZZLER_DISPLAY`, `SDI_HOST`, `VIO_HOST`, `VDM_HOST` or `SOUND_CART`
    is not set;
  - the `SOUND_CART` folder does not exist;
  - a Tek channel is not on `tcp-listen:PORT`.

  For example:

  ```
  SDI_AUTOSTART is on, but sdi-display.exe can't be started: SDI_HOST is not set, so the card has no display
  ```

### 2.2 What is plugged into a serial channel

Each channel of an SIO-2, 88-2SIO or TU-ART card can say what is attached
to it, beside its existing `CHA` / `CHB` / `_BAUD` keys:

```
[SIO2]
CHA           = cmd
CHA_BAUD      = 9600
CHB           = tcp-listen:13770
CHB_BAUD      = 1200
CHB_DEVICE    = tek
CHB_AUTOSTART = on
```

or flat: `SIO2_CHB_DEVICE = tek`, `SIO2_CHB_AUTOSTART = on`. The TU-ART
has one channel, so its keys are `TUART0A_CHA_DEVICE` and
`TUART0A_CHA_AUTOSTART` (and the same for `TUART1A` and `TUART1B`).

| `_DEVICE` value | Meaning | Companion |
|---|---|---|
| `none` | nothing, or not said (the default) | - |
| `tek` | Tek 4010 terminal | `tek-display` |
| `terminal` | a terminal program (Tera Term for XMODEM, say) | - |
| `plotter` | pen plotter (HPGL) | none yet |
| `printer` | serial printer | - |
| `midi` | MIDI device on a serial channel | - |
| `serial` | some other serial device | - |

- `_DEVICE` only describes the wiring. It changes nothing in the
  emulator.
- Only `tek` starts a companion. `--show-companions` lists a `plotter`
  channel as "not started - no plotter program yet" and leaves out the
  values that have no companion.
- Any other value is an error, with the file and line.
- A Tek on `com:` is a real terminal on a real port, which is fine, but
  there is nothing to start. If that channel's `_AUTOSTART` is on,
  `--dry-run` warns.

### 2.3 Sound cartridge

`SOUND_CART = ..\carts\tetris` names the sound player's cartridge folder,
relative to the profile file like `ROM` and `FIF_DISKMAP` (so `..\carts`
from `profiles\` is the package's `carts\` folder). Without it the player
has nothing to load, so it can't be started. The command line gives the
path relative to cpmemu's folder (`--cart carts\tetris`) when it is inside
it, else in full. See [SOUND_CARD.md](SOUND_CARD.md).

## 3. `cpmemu --show-companions`

```
cpmemu --show-companions [FILE]
cpmemu --profile NAME --show-companions
cpmemu --profile NAME --show-companions --json
```

Reads the profile exactly as `--dry-run` does (no CPU, no sockets, no
windows) and prints one line per companion, then exits. With a file
named, it reads that file; otherwise it reads `--profile`, or else
`CPMEMU.CNF`. It exits with 2 if the profile has errors or is missing.

Each line is one of:

```
tek-display.exe --connect 13770                      autostart   (SIO2 CHB)
frontpanel-display.exe --port 13785                  manual
sound-player.exe: not started - SOUND_HOST is 192.168.1.20: start sound-player.exe on that machine
PLOTTER (SIO2B CHA): not started - no plotter program yet
```

- `autostart`: cpmemu starts it.
- `manual`: start it yourself with that command, or switch its
  `_AUTOSTART` on.
- `not started`: it can't be started, and the reason follows.

`--json` gives the same as JSON (one entry per companion, with `program`,
`command`, `port`, `autostart`, `startable`, `starts` and `reason`). The
`--dry-run` output has the same `companions` block.

## 4. When cpmemu starts the companions

After every card and serial backend is set up (so a Tek channel's
`tcp-listen` port is already open), cpmemu starts each companion whose
`_AUTOSTART` is on and reports it with the rest of start-up:

```
autostart: started dazzler-display.exe 13750 (output in logs\dazzler-display.log)
autostart: dazzler-display.exe is already running (127.0.0.1:13750 is taken); not starting another
autostart: tek-display.exe not found next to cpmemu.exe; start it by hand: tek-display.exe --connect 13770
autostart: sound-player.exe can't be started: SOUND_CART is not set, so the player has no cartridge
```

- **Already running:** if something on this PC is already listening on
  the companion's port, cpmemu doesn't start a second copy. (Tek has no
  such check, because there cpmemu is the one listening.)
- **Where the programs are:** next to `cpmemu.exe`, as in the package. In
  the source tree cpmemu falls back to `..\..\<name>\build\<name>.exe`,
  or `..\..\sound-player\dist\sound-player.exe` for the sound player.
  If a program is not found, cpmemu warns and runs without it.
- **No extra consoles:** the companions open no console windows of their
  own. Their output goes to their log (section 5).
- **Focus:** the companion windows open without taking focus. If one
  takes it anyway, cpmemu gives focus back to the window that was in
  front when cpmemu started (the console, in conhost or Windows
  Terminal). It never takes focus from a window that isn't a
  companion's. Start-up takes about a second longer when something was
  started.
- **Closing:** companions that cpmemu started close when cpmemu exits,
  even if cpmemu crashes. The sound player is first asked to exit
  politely, so its temporary files are cleaned up. Companions you
  started by hand are not closed this way: `stop.bat` closes them, and
  dazzler-display and sound-player (with `--exit-on-disconnect`) also
  close when cpmemu's connection to them drops.
- `--no-autostart` skips all of this for one run.
- CPMEMUTK, the headless build tool, ignores every `_AUTOSTART` key.

## 5. Logs and `MON> LOG`

- Each companion that cpmemu starts writes to `logs\<program>.log` in
  cpmemu's folder (`logs\dazzler-display.log`, and so on), replaced each
  time it starts.
- cpmemu writes its own messages to `logs\cpmemu.log`, replaced each run,
  with a header (version, time, profile) and a `HH:MM:SS` stamp on every
  line.
- cpmemu's background messages (a display connecting or dropping, a
  serial link failing, the modem ringing, a companion started or
  skipped) go to that log. At `MON>` a problem is printed and the prompt
  is redrawn with whatever you had half-typed, so `MON>` stays the last
  line. While CP/M owns the console nothing is printed, because it would
  spoil the program's screen. The next `MON>` prompt says, for example,
  `3 new log messages (LOG to view)`. Routine good news (a display
  connected) only goes to the log.

`MON> LOG [name] [n]` shows the last `n` lines (1 to 1000, default 20) of
a log:

| Name | Log |
|---|---|
| (none) or `CPMEMU` | `cpmemu.log` |
| `DAZZLER` | `dazzler-display.log` |
| `SDI` | `sdi-display.log` |
| `VIO` | `vio-display.log` |
| `VDM` | `vdm-display.log` |
| `D7A` | `d7a-player.log` |
| `SOUND` | `sound-player.log` |
| `TEK` | `tek-display.log` |
| `PANEL` | `frontpanel-display.log` |
| `DISKVIEW` | `disk-display.log` |

The name can be shortened to any two or more letters that start it
(`LOG DA`, `LOG PA`). The command itself must be typed as `LOG`, all
three letters: `LO` is not enough, because of `LOAD`. `LOGIO` (needs at
least `LOGI`) is a different command. See [MONITOR.md](MONITOR.md).

## 6. Command lines in the profile (`#>` lines)

When the profile editor saves a profile, it writes each companion's
command as a comment starting `#>`, on the line after the card's on/off
key:

```
DAZZLER = on        # ports 0E, 0F    - Cromemco Dazzler graphics
#> dazzler-display.exe 13750
```

- The editor rewrites every `#>` line on save, and adds or removes them
  as cards change. It never touches ordinary `#` comments.
- If you edit a profile by hand and a `#>` line goes out of date,
  `--dry-run` warns at that line, and the next editor save fixes it. In a
  profile that has `#>` lines, it also warns about a companion that has
  none.
- The editor's card panel shows each companion: the program, whether
  cpmemu starts it or why it can't, and its command with a Copy button.
  The "Start <program> with cpmemu" switch is greyed out, with the
  reason, when the companion can't be started.
- The sound card panel has a cartridge picker listing the folders in
  `carts\`.

## 7. Window places

Every companion window reopens at the size and place it had when the
program last ran, maximized if it was. This covers dazzler-display,
sdi-display, vio-display, vdm-display, tek-display, disk-display,
frontpanel-display and d7a-player.

- **Where:** in `<program>.window`, a small text file beside the program's
  exe (`dazzler-display.window`, and so on). Delete it to go back to the
  default places. If the folder can't be written to, the window just
  opens in its default place every time.
- **One place per port:** two copies on different ports keep separate
  places. The Tek display also keeps a separate place for its square
  1024-line screen, and for each serial port with `--serial`. The front
  panel keeps one for each panel model.
- **The same for every profile:** the Dazzler window opens in the same
  place whichever profile started it.
- **Saved as you go:** half a second after you stop moving or resizing a
  window, not only when it closes.
- **Off-screen guard:** a saved place that is no longer on any display
  (an undocked laptop, say) is ignored and the default is used.
