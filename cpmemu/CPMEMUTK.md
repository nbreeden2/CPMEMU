# CPMEMUTK — turnkey, scriptable CP/M-in-a-box

A headless build-tool variant of cpmemu: boots CP/M from local `.unpacked`
disks (FIF=local — **no fdcServer**), runs a build script over the emulated
console, and returns an exit code. One line in a `.BAT` runs a whole CP/M
assemble/compile/validate cycle. It links the `fifc` disk core (a C port of
David McNaughton's fdcServer core); David has released fdcServer and its tools
to the public domain, so CPMEMUTK is freely distributable.

## Build

```
cpmemu\build-tk.bat        ->  build-tk\cpmemutk.exe  (+ CPMEMU.CNF, sample.tks)
```

Same object set as `build.bat` but `main.c` -> `main_tk.c` (headless,
scriptable) and `-DFIF_LOCAL`. The default cpmemu build is untouched.

## Run

```
build-tk\cpmemutk.exe --script build.tks [--log out.log] [--report r.xml|.tap]
                      [--warnings-as-errors] [--quiet]
```

- Boots automatically (the driver injects the MEMON/80 `BO` command, waits for
  the CP/M `A>` prompt), then runs the script.
- `--log FILE` captures the full CP/M console session.
- `--report FILE` writes a machine-readable result file: **JUnit XML** by default,
  **TAP** if `FILE` ends in `.tap`. One entry per check/assert with the associated
  command and its timing — feed it to a CI dashboard.
- `--warnings-as-errors` (`--werror`) promotes any `.WARN` hit to a failure.
- `--quiet` suppresses mirroring CP/M output to stdout (capture still happens).
- **Exit code**: `0` if every check passes / explicit `EXIT 0`; the failing
  `EXIT n` or `1` on the first `CHECK`/`CHECKNOT` failure; `66` on an
  `EXIST`/`EXISTNOT`/`MOUNT`/`GET`/`PUT` failure (missing/unexpected file or bad
  mount, distinct so CI can tell "inputs not staged" from "build errored"); `124`
  on a timeout; `125` if a `.GOTO` loop blows the step budget; `70` if the CPU
  halts unexpectedly. Branch on `%ERRORLEVEL%` in your `.BAT`.

The CNF next to the exe (`build-tk\CPMEMU.CNF`, installed from `tk.cnf`) sets
`ROM=memon80`, `AUTOSTART=F800`, `FIF=internal`, `FIF_LOCAL=..\tk-diskmap.json`
(A: = qpm22d01, I: = hd-sutil from `build\disks`), and `SIO2 CHA/CHB=cmd`.
`build-tk.bat` installs it only on the first build; after editing `tk.cnf`,
delete `build-tk\CPMEMU.CNF` to re-install. For your own project, copy the exe
next to a CNF + diskmap of its own (see `Demos\SDI-Mandel\tk`).

## Script language (`.tks`) — RAW MODE

A **bare line is a CP/M command**, typed at the prompt verbatim (exactly what
you'd type at `A>`). **Control verbs are dot-prefixed.** `#`/`;` start a
full-line comment. A verb's argument is the rest of the line (or a `"quoted"`
span if you need to preserve leading/trailing spaces).

| line | effect |
|------|--------|
| `M80 =PGM1` | (bare) type this CP/M command, run until the CCP prompt, capture its output |
| `.CHECK No Fatal error` | the last command's output MUST contain this, else fail (exit 1) |
| `.CHECKNOT ?` | the last command's output must NOT contain this, else fail (exit 1) |
| `.EXPECT No * error*` | like `.CHECK` but with glob wildcards `*` (any run) and `?` (any char) |
| `.EXPECTNOT *Fatal*` | like `.CHECKNOT` with glob wildcards |
| `.CAPTURE ver "VERS "` | grab the rest of the line after `marker` into `$ver` |
| `.WARN warnings` | advisory: if output contains this, log a warning + count it — **non-fatal** |
| `.EXIST B:PGM1.MAC` | assert a file is present on directory drive `B:` (user 0), else fail (exit 66) |
| `.EXISTNOT B:PGM1.COM` | assert a file is **absent** (clean-build guard), else fail (exit 66) |
| `.MOUNT C: somedisk.unpacked` | mount a `.unpacked` dir (or `.dsk`/`.hdd` image) on a drive |
| `.UNMOUNT C:` | detach a drive (back to unmounted) |
| `.RELOAD C:` / `.RELOAD all` | re-scan one drive's directory (or the whole diskmap) after host edits |
| `.SAVE` | write the current mounts back to `diskmap.json` |
| `.GET B:PGM1.COM dist\` | copy a file off directory drive `B:` to the host (dir dest or file path) |
| `.PUT src\cfg.dat C:` | copy a host file onto directory drive `C:` (optional `C:NEWNAME`), then auto-`.RELOAD` |
| `.IF needle` ... `.ENDIF` | run the block only if the last command's output contains `needle` |
| `.IFNOT needle` ... `.ENDIF` | run the block only if the output does **not** contain `needle` |
| `.IFEXIST B:NAME` ... `.ENDIF` | run the block only if the file is present on `B:` |
| `.IFNOTEXIST B:NAME` ... `.ENDIF` | run the block only if the file is **absent** |
| `.ELSE` | (inside a block) the alternative branch |
| `.LABEL name` / `.GOTO name` | jump target / jump (for retry loops) |
| `.PRINT message` | echo to stderr + the log (not sent to CP/M) |
| `.TIMEOUT 90` | per-command timeout in seconds (default 60) |
| `.EXIT n` | stop and exit with code `n` |
| `.COMMAND text` | explicit command form (rarely needed; a CP/M line never starts with `.`) |

`.CHECK`/`.CHECKNOT`/`.WARN` search the output **after** the echoed command line.
End-of-script with no `.EXIT` -> exit 0. Comments must be on their own line.

**`.EXIST` / `.EXISTNOT`** query the live FIF directory of a mounted `.unpacked`
(directory) drive — so they prove the file is **visible to CP/M**, not merely on
the host disk. The directory is re-read on every CP/M write, so they also verify
files produced *during* the run (e.g. `.EXIST B:PGM1.REL` right after `M80`).
Explicit drive required (`B:NAME`); user 0; exact case-insensitive 8.3 match;
directory drives only. Both accept an optional `: custom message` after the name.

**`.WARN`** is the non-fatal sibling of `.CHECK`: it never changes the exit code,
just records an advisory (the runner prints `N warning(s)` at the end). Use it for
tool warnings you want surfaced but not failed on (e.g. M80's `,n warnings`).

**Interactive-tool `*` guard.** M80/L80/DDT drop to a lone `*` prompt and *wait*
on a missing file / bad command. That is not a CCP prompt, so the runner treats a
stable start-of-line `*` as "command done" and advances — letting `.CHECKNOT "*"`
fail fast (exit 1) instead of hanging until the timeout. (`"*"` is a literal here,
not a wildcard.)

### Mount control + artifact transfer (`.MOUNT`/`.GET`/`.PUT`)

`.MOUNT`/`.UNMOUNT`/`.RELOAD`/`.SAVE` drive the in-process disk map directly (no
fdcServer). `.MOUNT` paths resolve like `diskmap.json` entries — relative to the
diskmap's directory unless absolute; a directory mounts as `.unpacked`, a regular
file as a `.dsk`/`.hdd` image. `.GET`/`.PUT` move files between the host and a
directory drive (the `.unpacked` convention: CP/M files are host files under
numbered user dirs, so this is a host-side copy). `.PUT` auto-`.RELOAD`s the target
so CP/M sees the new file. **DIR drives only** for `.GET`/`.PUT` (`.dsk` images give
a clear error). On any failure these exit **66**.

> **Disk-change ([B1]) safety.** Re-mounting / `.RELOAD`-ing / `.PUT`-ing to a drive
> CP/M has **already selected** changes the directory under it and trips the CP/M
> disk-change halt (exit 70) on its next access to that drive. Rule of thumb: mount,
> reload, and put to a drive letter CP/M has **not yet logged in** (do it before the
> first `X:` / access). `.GET` only reads, so it is always safe.

### Control flow (`.IF`/`.ELSE`/`.ENDIF`, `.GOTO`)

Conditionals are **blocks**, not inline actions — one statement per line:

```
.IFEXIST B:PGM1.OVR        # condition: a file is present (or .IF needle on output)
PGM1 /OVERLAY             #   then-branch: ordinary script lines, incl. CP/M commands
.CHECK No Fatal error
.ELSE                      #   (optional)
PGM1
.ENDIF
```

`.IF needle` / `.IFNOT needle` test the **last command's output** (substring, same
as `.CHECK`); `.IFEXIST B:NAME` / `.IFNOTEXIST B:NAME` test a file's presence (same
directory query as `.EXIST`). Blocks **nest**. A false `.IF*` (with no `.ELSE`) is a
no-op — this is the clean way to do "do X only if Y", with **no `&` chaining**.

`.LABEL`/`.GOTO` give retry loops (e.g. assemble, and on an `*` strand or error
`.GOTO` back after a fix). A runaway loop is capped by a step budget — exceeding it
exits **125** rather than hanging.

### Pattern match, capture vars, and the report

`.EXPECT glob` / `.EXPECTNOT glob` are the wildcard cousins of `.CHECK`/`.CHECKNOT`:
`*` matches any run (including newlines), `?` any single char, and the pattern may
match anywhere in the output. Good for "the shape is right" assertions like
`.EXPECT *Bytes Free*` without pinning the exact number.

`.CAPTURE name marker` finds `marker` in the last command's output and grabs the
rest of that line (trimmed) into `$name`. The variable then **expands** in later
commands, `.CHECK`/`.EXPECT` patterns, and `.PRINT`:

```
DDT PGM1.COM
.CAPTURE end "next is "      # e.g. "next is 1A00"
^C
.PRINT load image ends at $end
```

`$name` is literal `[A-Za-z_][A-Za-z0-9_]*`; an unknown `$name` (or a bare `$`) is
left untouched. A `.CAPTURE` whose marker isn't found fails the run (exit 1).

`--report FILE` emits the whole run as **JUnit XML** (or **TAP** for a `.tap`
extension): one testcase per `.CHECK`/`.CHECKNOT`/`.EXPECT`/`.EXIST`/`.EXISTNOT`
(and a `# warning` for each `.WARN`), with the originating command as the classname
and its wall-time. `--warnings-as-errors` turns `.WARN` hits into failures.

### M80/L80 gotcha
CP/M tools have no exit codes — the console output is the only success signal.
**MACRO-80 prints `No Fatal error(s)` on success** (which contains the substring
`error`!), so test the positive signature, not a bare `error`:

```
B:
.EXIST B:PGM1.MAC : source not staged   # pre-flight, fail fast if missing
M80 =PGM1
.CHECKNOT "*"                  # M80 didn't strand at its prompt (state)
.CHECK No Fatal error          # M80 success line (content)
.WARN warning                  # advisory only: note M80's ",n warnings"
.EXIST B:PGM1.REL              # M80 actually produced the object
L80 PGM1,PGM1/N/E
.CHECKNOT "*"
.CHECKNOT ?                    # L80 flags errors with '?'
.EXIST B:PGM1.COM              # the build emitted a .COM
.EXIT 0
```

`.CHECKNOT "*"` and `.CHECK No Fatal error` are **not** redundant: the first
catches M80 *stranding at its prompt* (missing file → exit fast), the second
catches *fatal assembly errors* when M80 ran to completion. Each catches a case
the other misses.

## Worked example — a project build script

The pattern below stages source onto a CP/M work disk, builds it headless and
copies the `.COM` out on success. Complete, runnable examples live in
`Demos\SDI-Mandel` and `Demos\SDI-KSCOPE` (`build.bat` + `tk\build.tks`), and the
CPU regression test in `cpmemu\tests\cpu` (`run-zex.bat`).

```bat
@echo off
setlocal
set "HERE=%~dp0"
set "SRC=%HERE%..\Demos\mandel"
set "WORK=%HERE%mandel.unpacked\0"
copy /Y "%SRC%\MANDEL.MAC" "%WORK%\" >NUL
copy /Y "%SRC%\MANDEL.INC" "%WORK%\" >NUL
"%HERE%cpmemutk.exe" --script "%HERE%mandel.scr" --log "%HERE%build.log"
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" ( echo BUILD FAILED ^(exit %RC%^) & exit /b %RC% )
copy /Y "%WORK%\MANDEL.COM" "%SRC%\" >NUL       & rem only on success
```

Stage source → assemble+link headless (no fdcServer) → branch on the exit code →
copy the `.COM` out only when the build succeeded. **`.bat` files must be CRLF**
and capture `set "RC=%ERRORLEVEL%"` on its own line (a one-line `%ERRORLEVEL%`
expands at parse time and reads stale).

> A project's `tk\cpmemutk.exe` is a copy of `build-tk\cpmemutk.exe`. Have the
> project's `.bat` copy it fresh on every run (as `run-zex.bat` does) so it
> never goes stale.

## How it works (the driver model)

CP/M reads the console either by blocking in `tty_rx` (-> the idle hook fires)
or by busy-polling the SIO status register (-> driven between CPU batches), so
the script engine runs from **both** places, gated by CP/M-prompt detection
(`<A-P>[digits]>` at start-of-line). A `tty_set_tx_tap` hook captures every
console byte for prompt detection, `CHECK`, and the log. Single-threaded, no
locks. See `src/main_tk.c`.
