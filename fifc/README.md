# fifc — FIF disk core (C)

A C port of the disk-serving core of **David McNaughton's `fifDirSrv`**
(version **0.2.0**), used to serve a CP/M `.unpacked` directory tree or a raw
`.dsk` / `.hdd` image to the IMSAI FIF controller — in-process inside cpmemu
(`FIF=local`, Path A) and, later, as a standalone socket/HTTP server (Path B/F9).

## Provenance & licensing

This is a C port of the disk-serving core of **David McNaughton's `fifDirSrv`**.
David ("The High Nibble") has **released fdcServer and its tools to the public
domain**, so this port is freely distributable — it may be bundled in cpmemu /
CPMEMUTK releases and redistributed. (The original `fifDirSrv` source was
formerly proprietary and this port was, for a time, cleared for local use only;
that restriction no longer applies.)

One thing stays local: the **differential test harness (F2)** imports David's
Python `fifDirSrv` wheel directly as a golden oracle, so that *test* tooling
(`f2_golden.py` and the wheel under `D:\FIF`) is not part of any distribution —
but the `fifc` C core itself is.

Pinned to the **fifDirSrv 0.2.0** reference. David's stack (FDC controller, SHD
hardware, fifDirSrv) is under active development and David keeps us in the loop
on breaking changes; the F2 harness doubles as a drift detector against new
versions.

## Layout (build order F0..F9 — see project memory)

| file | role | status |
|------|------|--------|
| `fif_const.h` | constants + enums (constants.py) | **F0 done** |
| `fif_geom.h/.c` | disk geometries + sector skew (geometry.py) | **F0 done** |
| `fif_disk.h` | public API + DiskCommand + in-mem dir model | **F0 done** |
| `fif_disk.c` | DriveMap + execute_command dispatch + mounting (drive.py) | F0/F1; F6 full |
| `f0_selftest.c` | scaffold self-test (geometry + dispatch validation) | **F0 done** |
| `fif_image.h/.c` | raw .dsk/.hdd sector I/O + format_new (image.py) | **F1 done** |
| `f1_imgtest.c` | IMG backend test (format/mount/sector round-trip) | **F1 done** |
| `fif_directory.h/.c` | CP/M dir build/parse + 8.3 mangling (directory.py) | **F3 done** |
| `f3_dirtest.c` | directory build/parse + helpers test | **F3 done** |
| `fif_dirfs.h/.c` | folder-as-live-disk: read + write (dirfs.py) | **F4/F5 done** |
| `f4_dirfstest.c` | dirfs read test (boot/dir/data/skew/EOF/empty) | **F4 done** |
| `f5_dirfswritetest.c` | dirfs write test (create/buffer-flush/overwrite/rename/delete) | **F5 done** |
| `fif_diskmap.h/.c` | load diskmap.json -> mount IMG/DIR drives (drive.py) | **F6 done** |
| `f6_diskmaptest.c` | diskmap parse + mount test | **F6 done** |
| `fif_local_glue.h/.c` | in-process DD bridge for cpmemu FIF=local (Path A) | **F7 done** |
| `f7_gluetest.c` | DD-bridge test over mock RAM | **F7 done** |
| `fif_wire.h/.c` | socket wire protocol (base64+CRC framing + dispatch) | **F8 done** |
| `fif_server.c` | `cpmfifd` main: select() loop over FIF + HTTP — Path B | **F8/F9 done** |
| `f8_wiretest.c` | wire dispatch test (frame round-trips) | **F8 done** |
| `fif_http.h/.c` | HTTP control API (/reload /save /mount … on :8000) | **F9 done** |
| `f2_golden.py` + `f2_diff.c` + `f2_run.sh` | differential harness vs Python fifDirSrv | **F2 done** |

## Build the self-tests

```
CORE="fif_geom.c fif_disk.c fif_image.c fif_directory.c fif_dirfs.c fif_diskmap.c"
for t in f0_selftest f1_imgtest f3_dirtest f4_dirfstest f5_dirfswritetest f6_diskmaptest; do
  gcc -std=c11 -Wall -Wextra -o $t.exe $CORE $t.c && ./$t.exe
done
# f7 links the glue (needs the test's mock host-memory hooks); f8 links the wire layer:
gcc -std=c11 -Wall -Wextra -o f7_gluetest.exe $CORE fif_local_glue.c f7_gluetest.c && ./f7_gluetest.exe
gcc -std=c11 -Wall -Wextra -o f8_wiretest.exe $CORE fif_wire.c       f8_wiretest.c && ./f8_wiretest.exe
```

## F2: differential harness vs the Python reference (drift detector)

`f2_golden.py` imports David's fifDirSrv core (read path needs only stdlib —
no `crc`/`watchfiles`) and dumps the full-disk sector image it serves for a
`.unpacked` tree; `f2_diff.c` reproduces it through the C core and diffs
byte-for-byte. Re-run after a new fifDirSrv drop (set `WHEEL=`) to catch drift.

```
WHEEL=D:/FIF/_wheel sh f2_run.sh     # builds a test tree, golden, C diff (DSK + HDD)
```

PROVEN (2026-06-14, fifDirSrv 0.2.0): **DSK 2002/2002 + HDD 32640/32640 sectors
byte-identical** — covers build_directory, parse_dir, dirfs read, skew,
multi-extent file_offset, EOF padding, blk_mode (16-bit ptrs), and boot. (The
write path is covered by the f5 unit test + the live CP/M PIP/ERA boot test; a
write-side diff would need captured CP/M DD sequences — not yet.)

## Path B: the standalone C server (`cpmfifd`) — drop-in for fdcServer

```
gcc -O2 -o cpmfifd.exe \
    fif_geom.c fif_disk.c fif_image.c fif_directory.c fif_dirfs.c \
    fif_diskmap.c fif_wire.c fif_http.c fif_server.c -lws2_32
cpmfifd.exe --port 13740 --http-port 8000 --diskmap path\to\diskmap.json [-v]
```

Speaks the exact base64+CRC line protocol cpmemu's `fif.c` client expects, so
a normal `FIF=tcp` cpmemu (default port 13740) connects and boots through it
with **no Python**. A single-threaded `select()` loop also serves the HTTP
**control API** on :8000 (parity with fdcServer's web control endpoints):

| endpoint | effect |
|---|---|
| `POST /reload` | re-scan host files into CP/M (rebuild all drives) |
| `POST /save` | persist diskmap.json |
| `POST /mount/<D>?path=P` | mount drive D (dir or .dsk/.hdd) |
| `POST /unmount/<D>` | unmount drive D |
| `POST /timing` | no-op (no timer in this build) |
| `GET /files` | list .dsk/.hdd + dirs in CWD (JSON) |
| `GET /loglevel?level=N` | set server verbosity |
| `GET /guide` | this endpoint list |

PROVEN (F8/F9, 2026-06-14): `cpmfifd` + a `FIF=tcp` cpmemutk booted qpm22d01
CP/M 2.2 to `A>` and ran `DIR` (the `-v` log shows the `^` handshake then every
`&` sector served). **The full dev loop works:** drop a file into a `.unpacked`
folder host-side -> `POST /reload` -> `DIR D:` in CP/M shows it, no restart.

## Building cpmemu with FIF=local (Path A) — local build only

The disk core links into cpmemu so CP/M boots from a local `.unpacked` tree
with **no fdcServer process**. The default distributable build excludes all of
this; only a local build opts in. Add to cpmemu's `cl` line:

```
-DFIF_LOCAL  /I ..\fifc
   ..\fifc\fif_geom.c ..\fifc\fif_disk.c ..\fifc\fif_image.c
   ..\fifc\fif_directory.c ..\fifc\fif_dirfs.c ..\fifc\fif_diskmap.c
   ..\fifc\fif_local_glue.c
```

**This is wired up and PROVEN (F7b, 2026-06-14).** *(History: `build-local.bat`
was retired 2026-10-07; `build.bat` and `build-tk.bat` now link fifc and select
it with `FIF = internal`.)* `cpmemu/build-local.bat`
built `build-local/cpmemutk.exe` (`-DFIF_LOCAL` + the 7 fifc sources) and
installs `cpmemu/tk.cnf` as its `CPMEMU.CNF`. That CNF sets `ROM=memon80`,
`AUTOSTART=F800`, and `FIF_LOCAL=..\..\CPMEMUTK\diskmap.json`. Launching it (no
fdcServer) and sending `BO` at the MEMON/80 prompt boots **qpm22d01 CP/M 2.2 to
`A>`** entirely on the C disk core; `DIR`/`TYPE` (read), `PIP` (write -> host
file appears in the `.unpacked`), and `ERA` (delete) all validated live.

The config glue: `config.c/h` parse a `FIF_LOCAL = <diskmap.json>` key (always
parsed; resolved vs the CNF dir); `main.c` calls `fif_local_enable()` right
after `fif_init`, all `#ifdef FIF_LOCAL`. Without the key (or in the default
build) the hook stays inert and cpmemu uses the TCP transport as before.
