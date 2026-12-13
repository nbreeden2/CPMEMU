# Companion programs: launched from the profile

Status: agreed with Neil 2026-12-02. All six steps built (section 12).

## Contents

1. Why
2. Decisions so far
3. The companions
4. New profile keys
5. `cpmemu --show-companions`
6. Autostart
7. Focus
8. Console and logging
9. Profile editor changes
10. Retiring the splash screen and the generated GameNight.bat
11. Open questions
12. Implementation order
13. Window places (every companion follows this)

## 1. Why

A profile says which cards are in the machine. The windows and players
those cards talk to (the companion programs) are started by hand, or by a
`.bat` that someone keeps in step with the profile. `GameNight.bat` works
only because its arguments happen to match `GameNight.cnf`. For example,
`tek-display.exe --connect 13770` matches `[SIO2] CHB = tcp-listen:13770`.
Change the port in the profile editor and the launcher breaks without any
error.

The fix: the profile becomes the only record of what to start. cpmemu
works out each companion's command line from the profile it has loaded,
can print those command lines, and can start the companions itself.

## 2. Decisions so far

Agreed with Neil, 2026-12-02:

- **Say what is plugged in.** New keys record what is attached to a
  serial channel (`CHB_DEVICE = tek`) and which sound cartridge to load
  (`SOUND_CART`).
- **Autostart, per companion.** A checkbox in the editor (an `_AUTOSTART`
  key in the profile) tells cpmemu to start that companion itself.
- **Command lines in the profile.** For every companion, the profile shows
  the command that starts it, written as an editor-maintained comment line.
- **`cpmemu --profile X --show-companions`** prints the command lines.
- **GameNight autostarts everything.**
- **cpmemu keeps focus.** After the companions open, the cpmemu console
  must be the active window.
- **Companion output leaves the console.** Messages from companion
  programs must not bury the `MON>` prompt.
- **The splash screen goes.** It adds nothing.

Rejected: a generated `.bat` with an editor-maintained section and a
hand-maintained section. Autostart removes the need for it. A `.bat` that
stays is written by hand only.

## 3. The companions

Where each companion's settings come from, as the code stands now:

| Started when | Program | Arguments, from the profile | Default port | Who connects |
|---|---|---|---|---|
| `DAZZLER = on` | `dazzler-display.exe` | `<port>` positional, from `DAZZLER_DISPLAY` host:port | 13750 | cpmemu connects to it |
| `SDI = on` | `sdi-display.exe` | `<port>` positional, from `SDI_PORT_TCP` (`SDI_HOST`) | 13752 | cpmemu connects to it |
| `D7A = on` | `d7a-player.exe` | `<port>` positional, from `D7A_PORT_TCP` (`D7A_HOST`) | 13753 | cpmemu connects to it |
| `SOUND = on` | `sound-player.exe` | `--cart <SOUND_CART> --port <SOUND_PORT_TCP>` (`SOUND_HOST`) | 13751 | cpmemu connects to it |
| `FRONTPANEL = on` | `frontpanel-display.exe` | `--port <port>` from `FRONTPANEL_DISPLAY` | 13785 | cpmemu connects to it |
| a channel with `_DEVICE = tek` | `tek-display.exe` | `--connect <port>` from that channel's `tcp-listen:PORT` | 13770 | **it connects to cpmemu** |

Notes:

- **Startup order.** cpmemu already retries its outgoing connections once
  a second (Dazzler and SDI) or with a backoff (D+7A), so a display that
  opens a moment late is fine. Tek is the other way round: `tek-display`
  connects to cpmemu, so cpmemu must open its `tcp-listen` socket first.
  Autostart therefore runs after cards and serial backends are set up
  (section 6).
- **The front panel follows `FRONTPANEL`, not `CPA`.** `CPA` is the IMSAI
  CP-A card on port FF. `FRONTPANEL` turns on the graphical panel
  display. GameNight has `CPA = on` and no `FRONTPANEL`, so no panel
  window opens.
- **The modem needs no companion.** `modem:listen=2323` is reached by
  whatever terminal program you point at it.
- **The MIDI UART** (`SOUND_MIDI`) drives a Windows MIDI device, not a
  companion.

## 4. New profile keys

### 4.1 What is plugged into a serial channel

Per channel, beside the existing `CHA` / `CHB` / `_BAUD` keys, in the same
styles the parser already accepts:

```
[SIO2]
CHB        = tcp-listen:13770
CHB_BAUD   = 1200
CHB_DEVICE = tek
```

or flat: `SIO2_CHB_DEVICE = tek`.

- Values:

  | Value | Meaning | Companion |
  |---|---|---|
  | `none` | nothing, or not said (the default) | - |
  | `tek` | Tek 4010 terminal | `tek-display` |
  | `terminal` | a terminal program (Tera Term for XMODEM, say) | - |
  | `plotter` | pen plotter (HPGL) | the HP plotter window, once it exists |
  | `printer` | serial printer | - |
  | `midi` | MIDI device on a serial channel | - |
  | `serial` | some other serial device | - |

  Only `tek` starts a companion today. The others are accepted and
  recorded now so profiles can say what is attached. `plotter` gains its
  companion when the HP plotter program is built. The rest have none
  planned; to give one a companion later, add a row to
  `companions_resolve()` (section 5).
- It only describes the wiring and changes nothing in the emulator.
- Applies to every serial card with channels: SIO-2, 88-2SIO and TU-ART.
  The TU-ART has one channel, so its keys are `TUART0A_CHA_DEVICE` and
  `TUART0A_CHA_AUTOSTART` (beside its existing `TUART0A_CHA`).
- Validation: a value not in the table is an error, with file and line.
  `_DEVICE = tek` on a backend other than `tcp-listen:PORT` is fine on its
  own (a Tek on `com:` is a real terminal on a real port); only when that
  channel's `_AUTOSTART` is on does the dry run warn that tek-display can't
  be started.
- As built, `--show-companions` lists `plotter` channels as "not started -
  no plotter program yet" and leaves out the values with no companion.

### 4.2 Sound cartridge

`SOUND_CART = ..\carts\tetris`: the cartridge folder, relative to the
profile file like `ROM` and `FIF_DISKMAP` (so `..\carts` from
`profiles\` is the package's `carts\`). Without it, the sound player has
nothing to load (`--cart` is required), so the companion can't be started
and `--show-companions` says so; the same goes for a folder that doesn't
exist. The command line gives the path relative to cpmemu.exe's folder
(`--cart carts\tetris`) when it is inside it, else in full.

Dev-tree note: `cpmemu\build\profiles\..\carts` is `cpmemu\build\carts`,
which doesn't exist yet. Step 6 has `build.bat` seed it from
`sound-player\carts`, as it seeds the disks.

### 4.3 Autostart

One on/off key per companion:

| Key | Starts |
|---|---|
| `DAZZLER_AUTOSTART` | dazzler-display |
| `SDI_AUTOSTART` | sdi-display |
| `D7A_AUTOSTART` | d7a-player |
| `SOUND_AUTOSTART` | sound-player |
| `FRONTPANEL_AUTOSTART` | frontpanel-display |
| `<card>_<ch>_AUTOSTART` (`[SIO2] CHB_AUTOSTART`) | the channel's `_DEVICE` companion |

- Default `off`, matching "all cards default OFF".
- Ignored, with a dry-run note, when the card is off, when the host is not
  local (anything but `127.0.0.1` or `localhost`), or when the companion
  can't be started (no `SOUND_CART`, Tek not on `tcp-listen`).
- `DAZZLER_DISPLAY` and `SDI_HOST` have no default: without them the card
  has no display to talk to, so there is nothing to start.

### 4.4 Each key also needs

The usual: parsing in `config.c`, an entry in the card's schema
descriptor (so the editor shows it), the `tests\config\keys.py` check, and
a GUIDE Appendix A regeneration.

## 5. `cpmemu --show-companions`

```
cpmemu --profile GameNight --show-companions
```

Parses the profile exactly as `--dry-run` does (no CPU, no sockets), then
prints one line per companion:

```
dazzler-display.exe 13750                         autostart
sdi-display.exe 13752                             autostart
d7a-player.exe 13753                              autostart
sound-player.exe --cart carts\tetris --port 13751 autostart
tek-display.exe --connect 13770                   autostart  (SIO2 CHB)
```

and a line with the reason for each companion it can't start ("SDI_HOST
is 192.168.1.20: start sdi-display on that machine").

- `--show-companions --json` gives the same as JSON for the profile
  editor. `--dry-run` output gains the same `companions` block.
- It lives in `tooling.c` with the other tooling flags. The command-line
  builder is one function, `companions_resolve()` in `companions.c`, used
  by `--show-companions`, `--dry-run` and (step 4) autostart. That is the
  only place the mapping in section 3 is written.
- `--show-companions [FILE]` takes a file like `--dry-run`; without one it
  uses `--profile`, else CPMEMU.CNF. Exit 2 if the config has errors or the
  profile is missing.
- Each JSON entry: `id`, `channel`, `program`, `args`, `command`, `host`,
  `port`, `connects_to_cpmemu`, `autostart_key`, `autostart` (the key),
  `startable`, `starts` (both), `reason`.
- `tests\config\companions_check.py` (run by `build.bat`) compares the
  output for every shipped profile with `companions_expected.txt`.
- The editor gets everything through cpmemu, as it does with
  `--dump-schema` and `--dry-run`, so it never has its own copy of the
  rules.

## 6. Autostart

When cpmemu starts with a profile that has autostart companions:

1. Parse the profile, set up cards and serial backends (so Tek's
   `tcp-listen` socket is open).
2. For each autostart companion from `companions_resolve()`:
   - **Skip if it is already running.** Try to connect to its port (for
     Tek, check for a client), and skip it if something answers, with a
     log line. A second display on the same port fails or fights over it.
   - **Find the exe** next to `cpmemu.exe` (the package layout). In the
     dev tree the programs are in their own `build\` folders, so fall back
     to `..\..\<name>\build\<name>.exe`. Not found is a warning, not a
     startup failure: the machine still runs, without that window.
   - **Start it** with `CreateProcess`:
     - in a Windows job object set to close all its processes when cpmemu
       exits, so the windows go away with cpmemu even if it crashes. This
       replaces `--exit-on-disconnect` for autostarted companions, and
       `stop.bat` is only needed for hand-started ones;
     - with stdout and stderr redirected to its log file (section 8);
     - with `CREATE_NO_WINDOW` for the console programs (`d7a-player`,
       `sound-player`), so they don't open a console window;
     - with the focus settings from section 7.
3. Bring the cpmemu console to the front (section 7) and show `MON>`.

CPMEMUTK (the headless build tool) ignores every autostart key.

Risk to check: `sound-player.exe` is a PyInstaller one-file build. Killing
it when the job closes may leave its `_MEI*` temp folder behind. If so,
close it politely first (autostart passes `--exit-on-disconnect`, so it
exits when cpmemu's connection drops) and
let the job object act only as a backstop.

## 7. Focus

The cpmemu console must be the active window once the companions are
open. Windows only lets the program currently in front pass focus on, and
often blocks a program from taking it back, so the plan is to stop the
companion windows taking focus in the first place:

1. **Primary:** set `SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0` in the environment
   passed to each companion. All the display programs are SDL3, and SDL
   reads its settings from environment variables, so their windows open
   without taking focus. No change to the companion programs is needed.
   Also set `STARTUPINFO.wShowWindow = SW_SHOWNOACTIVATE`.
2. **Backup:** after each companion is idle (`WaitForInputIdle`, 2 second
   limit), cpmemu calls `SetForegroundWindow(GetConsoleWindow())`. It is
   allowed to, because it was in front when the user started it.
3. **Windows Terminal:** there the console window belongs to the terminal
   app, not to cpmemu, so step 2 may do nothing. Step 1 still works, which
   is why it comes first. Test both classic conhost and Windows Terminal.

The windows still open on top of each other wherever Windows puts them.
Saving window positions is outside this design.

### 7.1 As built (step 4)

`cpmemu\src\autostart.c`, called from `main.c` after every card, serial
backend and the control port are set up and before `bglog_go_live()`, so
its lines print with the rest of start-up (and go to `logs\cpmemu.log`):

```
autostart: started dazzler-display.exe 13750 (output in logs\dazzler-display.log)
autostart: dazzler-display.exe is already running (127.0.0.1:13750 is taken); not starting another
autostart: tek-display.exe not found next to cpmemu.exe; start it by hand: tek-display.exe --connect 13770
autostart: sound-player.exe can't be started: SOUND_CART is not set, so the player has no cartridge
```

Differences from the plan in sections 6 and 7:

- **Already running** is read from the TCP table (`GetTcpTable`): a
  program listening on 127.0.0.1:port. Nothing connects to it, so a
  display doesn't see a client come and go. Tek has no check: cpmemu is
  the listener there.
- **Inheritance:** each companion inherits only its log file and `NUL`
  as stdin (`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`), never cpmemu's sockets,
  which would keep cpmemu's ports open after it exits.
- **Focus:** the window in front when cpmemu starts (conhost, or Windows
  Terminal, or whatever started it) is remembered. After the companions
  are idle cpmemu watches for about a second; if a companion's window is
  in front, it puts the remembered one back (`SetForegroundWindow`, with
  `AttachThreadInput` if Windows refuses). It never takes focus from a
  window that isn't a companion's, and this works the same in Windows
  Terminal. Start-up is about one second longer when something was
  started.
- **sound-player:** the sound card connects only when a program first
  uses it, so in a session that never played sound the player had no
  client to lose and `--exit-on-disconnect` never fired; the job then
  killed it and its `_MEI*` temp folder stayed behind. At exit cpmemu now
  connects to its port and hangs up at once, waits up to 3 seconds for it
  to leave, and only then closes the job. If cpmemu itself is killed, the
  job still closes the player and the temp folder can remain.
- **Display output:** dazzler-display, sdi-display and tek-display used
  to attach to their parent's console unconditionally, so when cpmemu
  started them their messages landed under `MON>` and their logs stayed
  empty. They (like frontpanel-display already) now keep an output that
  goes to a file or a pipe and borrow the console only otherwise, so
  started by hand from cmd they print as before.
- Hand-started companions are not in the job. dazzler-display and
  sound-player (with `--exit-on-disconnect`) still close when cpmemu's
  connection drops, as before.

Tested with every companion on spare ports (no mouse input or screen
capture; the foreground window, processes, ports and logs were read
directly): all six start once, the foreground window is unchanged, Tek
connects, each writes its own output to its log (cpmemu runs with a
console of its own, hidden, as when started by hand), all close on `QUIT`
with no `_MEI` folder left, and a hand-started dazzler-display is
reported and not doubled.

## 8. Console and logging

### 8.1 Where the noise comes from

- The displays (`dazzler`, `sdi`, `tek`, `frontpanel`) are built as
  Windows GUI programs, so their output goes nowhere today. They are not
  the problem.
- `d7a-player` is a console program, and `GameNight.bat` starts it with
  `start /B`, so it shares and writes into cpmemu's console.
- cpmemu's own background messages, such as
  `dazzler: cannot reach display at ... (will retry)`, appear at random
  times and leave `MON>` above the last line.

### 8.2 Companion output goes to log files

Autostarted companions write to `logs\<program>.log` next to cpmemu.exe,
replaced on each start. Their output never reaches the console. For the GUI
programs this also captures output that is lost today.

### 8.3 cpmemu's background messages

All of cpmemu's background messages (connect, disconnect, retry, companion
started or skipped) go through one function, which:

- always appends the message to `logs\cpmemu.log`;
- **at `MON>`:** clears the input line, prints the message, and redraws
  `MON>` with whatever had been half-typed, so the prompt is always the
  last line;
- **while CP/M owns the console:** prints nothing, because the console
  then belongs to the guest program and a message would corrupt its
  screen. The next `MON>` prompt says "3 new log messages (LOG to view)".

Startup messages printed before the first `MON>` stay as they are.

Good news (a display or the disk view connected, the modem rang or
answered, a companion's stolen focus given back) goes to the log only once
`MON>` is up: not printed, not counted. Problems (a drop, an unreachable
display, a failed serial link) and the POWER switch still show.

### 8.4 Reading the logs

- `MON> LOG` shows the last 20 lines of `cpmemu.log`. `MON> LOG DAZZLER`
  (or `SDI`, `D7A`, `SOUND`, `TEK`, `PANEL`) shows that companion's log.
  As with all MON> commands, a unique prefix of two or more letters works.
- `cpmemu --log-window` (optional, later) opens a minimized window that
  shows the logs as they grow. Not the default: it is one more window
  competing for focus.

### 8.5 As built (step 3)

- `bglog()` in `cpmemu\src\bglog.c` is the one function. `main.c` opens
  `logs\cpmemu.log` (replaced each start; a header with the version, time
  and config) right after the config loads, and calls `bglog_go_live()`
  just before power-on. Every line is timestamped `HH:MM:SS`.
- Routed through it: display connect / drop / unreachable (Dazzler, SDI,
  front panel), the front panel's POWER switch, `tcp:` serial links that
  fail or can't connect, the modem's inbound ring / answer / hang-up, and
  COM-port read / write failures. Start-up messages and the replies to
  MON> commands are unchanged.
- `bglog_info()` is the same, for the good news above: after
  `bglog_go_live()` it writes the log only. Used for display / disk-view
  connected, modem ringing / auto-answered, focus given back.
- The redraw (`monitor_show_message`) goes to the local console only.
  Control-protocol clients wait for `MON> ` in `monitor.output`, so a
  redrawn prompt must not reach them. The "N new log messages" line is
  local only for the same reason.
- A message is shown live only at the main `MON>` prompt; a sub-prompt
  (NEXT's `switches (hex):`) or a busy command counts it instead.
- `MON> LOG [name] [n]`: n is 1-1000, default 20. `LOGIO`'s shortest
  prefix is now `LOGI` (it was `LOG`); MONITOR.md 6.8 and 8.1 document
  both.
- CPMEMUTK never calls `bglog_go_live` or `bglog_open`, so it prints
  every message to stderr as before and writes no log.
- Tested live with a fake front-panel display and the console piped: the
  redraw keeps a half-typed command, nothing prints while the CPU runs,
  the count appears at the next prompt, `LOG` / `LOG n` / `LOG DA` work,
  and the control stream never sees the redraw. `boot_smoke.py` and
  `dryrun_check.py` pass.

## 9. Profile editor changes

This reverses the PROFILE_EDITOR.md non-goal "launching cpmemu or its
companion programs". The editor still launches nothing. It edits the keys
that tell cpmemu what to launch. That section should be updated to say
so.

- **Card panels** gain a "Start PROGRAM with cpmemu" switch (the
  `_AUTOSTART` key), greyed out with the reason when it doesn't apply
  (remote host, no cartridge).
- **Serial channel forms** gain a "Plugged in" drop-down (`_DEVICE`).
- **Sound panel** gains a cartridge picker (a folder under `carts\`).
- **Each card panel shows its companion's command line,** read-only with
  a copy button, from `--dry-run`'s `companions` block. It is always
  current because it updates with every validate.
- **Command comment lines in the file.** On save, the editor writes each
  companion's command as a comment with its own prefix, on the line after
  the card's on/off key:

  ```
  DAZZLER = on        # ports 0E, 0F    - Cromemco Dazzler graphics
  #> dazzler-display.exe 13750
  ```

  The editor rewrites every `#>` line on save and adds or removes them as
  cards change. It never touches ordinary `#` comments. If someone edits a
  profile by hand and a `#>` line goes stale, the next editor save fixes
  it, and `--dry-run` warns about a `#>` line that doesn't match.
  `.cnf` comments are ASCII only, as today.

### 9.1 As built (step 5)

- **Data:** everything comes from the `companions` block of `--dry-run`,
  so the editor holds no companion rules of its own.
- **Card panel:** a "Companion:" box per companion of the selected card
  instance (its `_AUTOSTART` key is `<inst>_AUTOSTART` or
  `<inst>_CHx_AUTOSTART`): the program, the channel, whether cpmemu starts
  it or why it can't, and the command with a Copy button. The command is
  shown only when there is one to run (a Dazzler with no
  `DAZZLER_DISPLAY` has none).
- **`_AUTOSTART` switch:** a fixed label naming what it does ("Start
  sdi-display.exe with cpmemu"), the switch, then its state, "on" or "off".
  (It first showed its state as the label - "start by hand" - which reads
  as the switch's name, so grey looked like "start by hand is off". Every
  editor switch now reads label, switch, state.) Greyed
  out with the reason when the companion can't start, unless it is
  already on, so it can still be switched off.
- **No display set** (`DAZZLER_DISPLAY`, `SDI_HOST`; 2026-12-06): these keys
  have no default, so the schema gives them a `suggest` value
  (`127.0.0.1:13750`, `127.0.0.1`). The editor shows it as the field's
  hint, says "not set: the card has no display" with a "Use ..." button
  instead of "default", and leaves the `_AUTOSTART` switch usable:
  switching it on also writes the suggested value. A `host:port` key
  with a default (`FRONTPANEL_DISPLAY`) shows that default's port as its
  hint.
- **`_DEVICE`** is the schema's drop-down, as before; no special control.
- **Cartridge picker:** `/api/files?kind=cart` lists the folders in
  `carts\` beside the profiles folder, as `..\carts\<name>`.
- **`#>` lines** (`cnf_set_commands` in `profile-editor\src\cnf.c`): on
  save, after the edits and a clean dry-run, every `#>` line in the
  profile's writable files is removed and one is written for each
  companion that has a command, on the line after its card's on/off key
  (`SIO2_CHB_AUTOSTART` -> the `SIO2` line). A file whose text comes out
  the same is not touched. If a file changes the dry-run runs again, so
  problem line numbers match. Validate shows the same lines in the Source
  tab, but only once there is an edit, so opening a profile shows no
  changes.
- **`--dry-run`** warns about a `#>` line that is out of date (same
  program, different command) or names a companion the profile doesn't
  have, at its file and line; and, in a profile that has `#>` lines,
  about a companion without one.
- Tests: `api_check.py` (14 new checks: lines written, rewritten, removed,
  ordinary comments untouched, the stale-line warning and its line, the
  next save fixing it, the cartridge list) and `ui_check.py` (6: the
  greyed switch and its reason, the command and Copy button, switching
  autostart on, the cartridge picker). Two older checks now expect the
  `#>` line under `D7A = on`.

## 10. Retiring the splash screen and the generated GameNight.bat

### 10.1 Splash

Remove:

- the `splash\` project;
- `splash.exe` and `emu.bmp` from the package (`make-dist.ps1` build
  checks, file list and README text);
- the splash lines in `cpmemu\start.bat` and in the packaged `start.bat`
  and `GameNight.bat`;
- `splash.exe` from the `stop.bat` kill list.

### 10.2 GameNight

- `GameNight.cnf` gains the new keys and `_AUTOSTART = on` for Dazzler,
  SDI, D+7A, sound and the Tek on `SIO2` CHB, plus
  `SOUND_CART = ..\carts\tetris`. The header comment that lists the start
  commands by hand is replaced by the `#>` lines.
- `GameNight.bat` stays, as one hand-written line,
  `cpmemu.exe --profile GameNight`, so users can double-click it. The
  text that `make-dist.ps1` builds into it goes, and the packager copies
  the hand-written file instead.

## 11. Open questions

Answered by Neil, 2026-12-02:

1. **Key names:** `_AUTOSTART` and `_DEVICE`, as proposed.
2. **`_DEVICE` values:** add `plotter`, `printer`, `midi` and `serial`
   for future use (table in section 4.1).
3. **Tek in GameNight:** autostart it, like the Dazzler and the others.
4. **Log location:** `logs\` next to cpmemu.exe.
5. **Keep `GameNight.bat`:** yes, as the one hand-written line
   `cpmemu.exe --profile GameNight`, for double-clicking (10.2).

No questions open.

## 12. Implementation order

Each step builds, passes the existing tests, and is committed on its own.

1. **Splash removal** (section 10.1). Standalone. Done: `0a880b7`.
2. **Keys and resolution:** the new keys in `config.c` and the schema,
   `companions_resolve()`, `--show-companions` (text and `--json`), the
   `companions` block in `--dry-run`. Test: a script compares
   `--show-companions` for every shipped profile with expected output.
   Done.
3. **Logging:** the background-message function, the prompt redraw,
   `logs\cpmemu.log`, `MON> LOG`. Useful on its own, before autostart.
   Done (section 8.5).
4. **Autostart:** the job object, the already-running check, finding the
   exe, log redirection, and focus (section 7). Test by hand in conhost and
   Windows Terminal, checking which window has focus through an internal
   hook (no real mouse or screen capture). Done (section 7.1).
5. **Profile editor:** checkboxes, drop-down, cartridge picker, command
   display, `#>` lines on save. Update the PROFILE_EDITOR.md non-goals.
   Done (section 9.1).
6. **GameNight and packaging:** update `GameNight.cnf`, retire the
   generated `GameNight.bat`, seed `cpmemu\build\carts` from
   `sound-player\carts` in `build.bat`, update README.txt, GUIDE and the
   CHANGELOG. Done:
   - `GameNight.cnf`: `_AUTOSTART = on` for Dazzler, SDI, D+7A, sound
     (`SOUND_CART = ..\carts\tetris`) and the Tek on `SIO2` CHB
     (`CHB_DEVICE = tek`); the hand-kept command list in the header is
     replaced by `#>` lines, written to match what the editor writes (no
     `--dry-run` warnings). The SDI line's two-line comment became one,
     so a `#>` line can't split it.
   - `cpmemu\GameNight.bat` (new, hand-written) is
     `"%~dp0cpmemu.exe" --profile GameNight %*`; `build.bat` seeds it into
     `build\` and each cartridge into `build\carts\` (never overwriting);
     `make-dist.ps1` copies it instead of generating one.
   - New `cpmemu --no-autostart`: `boot_smoke.py` uses it, so booting
     GameNight in the tests opens no windows.
   - Tested: `boot_smoke.py` 12/12 (no companion started); GameNight from
     `build\` started all five companions, each logged its output, the
     foreground window stayed put, and all closed on `QUIT` with no `_MEI`
     folder left.

## 13. Window places (every companion follows this)

Every companion window reopens at the size and place it had when the
program last ran, maximized if it was. Added 2026-12-13 for
dazzler-display, sdi-display, tek-display, disk-display,
frontpanel-display and d7a-player.

**Any new companion program must do the same**, using the shared
header `common/winpos.h` (add `/I ..\common` to its `build.bat`):

```c
#include "winpos.h"
static winpos_t wp;
winpos_open(&wp, "my-display", port_string, test_mode);
win = SDL_CreateWindow(...);        /* at the default size */
winpos_apply(&wp, win);
/* event loop:   winpos_event(&wp, &ev);   once per pass: winpos_tick(&wp); */
winpos_close(&wp);                  /* before SDL_DestroyWindow */
```

How it behaves:

- **Where:** `<program>.window`, a small text file beside the exe, one
  line per instance key: `key x y width height maximized`. Delete it to
  go back to the defaults. A folder that can't be written to just means
  the default window every time.
- **Key:** the TCP port, so two copies on different ports keep separate
  places. Tek adds `-square` for the 1024-line canvas and uses the COM
  port name with `--serial`; the front panel adds the model
  (`13785-altair`), because each panel has its own shape.
- **One layout for every profile.** The Dazzler window sits in the same
  place whichever profile started it.
- **Saved as you go:** half a second after a move or resize settles, not
  only at exit, because cpmemu may end a companion without a clean
  close.
- **Off-screen guard:** a saved place that is no longer on any display
  (an undocked laptop) is ignored and the default is used.
- **Tests never touch it:** pass `test_mode = 1` for `--test-script` or
  any hidden window. The window keeps its default size, so test
  screenshots don't change, and the file is neither read nor written.
- **Packaging:** the `.window` files never ship. `make-dist.ps1` holds
  any in the staging folder aside while it rebuilds and puts them back
  after the zip, so testing from `dist\` keeps its layout. Git ignores
  `*.window`.
