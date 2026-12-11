# profile-editor

The visual editor for cpmemu `.cnf` profiles
([PROFILE_EDITOR.md](../PROFILE_EDITOR.md)). A small C program: a loopback
HTTP server on `127.0.0.1:13790` that serves the editor UI (embedded in the
exe) and does the file I/O. Every hardware fact and every check comes from
the `cpmemu.exe` it runs (`--dump-schema`, `--dry-run`).

```
profile-editor [--cpmemu PATH] [--profiles DIR] [--port N] [--no-browser]
profile-editor --roundtrip DIR
```

- `--cpmemu`: the cpmemu.exe to use. Default: the one beside
  profile-editor.exe. It must be 1.2 or later (it needs `--dump-schema`).
- `--profiles`: the folder to edit. Default: `profiles\` beside that
  cpmemu.exe. In the dev tree, `--profiles ..\cpmemu\profiles` edits the
  templates.
- `--roundtrip DIR`: the line-model self-test. Loads and re-serializes
  every `.cnf` in DIR and exits 0 if every one comes back byte-identical.

## Build and test

```
profile-editor\build.bat                     builds build\profile-editor.exe,
                                             then --roundtrip ..\cpmemu\profiles
python profile-editor\tests\api_check.py     every endpoint, on a scratch copy
python profile-editor\tests\ui_check.py      the UI in headless Chrome/Edge
```

`ui_check.py` drives the real UI over the Chrome DevTools protocol, using
a small standard-library WebSocket client, so nothing extra needs
installing. It covers:

- load, and fitting a card;
- the base drop-down (impossible bases aren't offered);
- an error, and clearing it with "Use default";
- the Source view's highlighting of unsaved edits;
- Save, jumping from a problem to its key, New, and dark mode.

It leaves screenshots in `tests\rt\shots\`.

## The UI (PROFILE_EDITOR.md section 10.3)

`ui\index.html`, `ui\app.css` and `ui\app.js` are plain HTML, CSS and
JavaScript with no external libraries, so the editor works offline.

- **Top bar:** the profile picker (include files listed apart), New,
  Revert, Save (also Ctrl+S), the count of unsaved changes, and the
  "Starts OK / won't start" status from the last dry run.
- **Backplane:** a slot for every card instance, with an on/off switch,
  the ports at its current base, an "installed" dot from the dry run, and
  an "unverified" tag on hardware facts not yet checked. "Only fitted
  cards" hides the rest.
  - **Switching a card on** writes its enable key (`on`; for FIF its last
    backend, else `internal`). It also writes the instance's starting
    values from the schema (`"start"`) for keys not yet set:
    `TUART0A_CHA = cmd` and `PTR300_BACKEND = file:printer.txt`.
  - **Switching a card off removes its enable line**, since every card
    defaults to off, so profiles list only what's fitted. There are two
    exceptions. If the file already said `off`, nothing changes. If another
    file in the profile also sets the key, it writes `off`, so that file
    can't switch the card back on.
  - **The older `TUART0A = cmd` form counts as fitted.**
- **Card panel:** one control per key type:
  - drop-downs for enums and for jumpered bases (`base_choices` only);
  - checked hex fields for strappable ports;
  - number fields with their range;
  - a structured form for serial backends, offering the host's COM
    ports and MIDI devices;
  - host + port fields;
  - drive-letter boxes;
  - file pickers for ROMs, diskmaps and disk images.

  "Use default" removes the key. Keys set in an `INCLUDE` say which file
  they live in.
- **Ports:** the 16 x 16 map. Each cell is one card, shared by design,
  overlap (red), decoded-but-unused (hatched) or free. Click a cell to
  see who answers it.
- **Memory:** the 64K map from the dry run: ROM, the 48KTP window and the
  banking notes.
- **Problems:** the dry run's errors and warnings. Clicking one tied to a
  line opens that key's card, or the Source view.
- **Source:** each file read-only, with unsaved edits highlighted and
  removed lines struck out.

Edits stay in the page until Save. Each edit runs a debounced validate,
and the hash (`#quiet`) selects the profile.

`build.bat` compiles `tools\embed.c` first, which turns `ui\*` into
`build\ui_files.c`. The exe then serves those files at `/<name>`, and
`/` serves `/index.html`. No Python is needed to build.

`api_check.py` stages `tests\rt\` (cpmemu.exe, the profiles, the ROMs and
dummy disks) and runs the editor on port 13791 with `--no-browser`, so it
never touches the real profiles.

## Source

| File | What it does |
|---|---|
| `src\main.c` | arguments, finding cpmemu and the profiles folder, opening the browser |
| `src\http.c` | the HTTP/1.1 server: one connection at a time, `Connection: close` |
| `src\api.c` | the endpoints; spawns cpmemu; writes the temp copies used for validation |
| `src\cnf.c` | the line model: load, classify, edit, serialize |
| `src\json.c` | string builder and a small JSON parser |
| `tools\embed.c` | build-time: UI files to a C array |

## The line model (PROFILE_EDITOR.md section 10.4)

Each file is a list of lines that keep their exact text and line ending,
so an unedited file serializes back byte-for-byte. Each line is classified
the way `config.c` reads it: `blank`, `comment`, `section`, `include`,
`key` or `invalid`. A key line records the spans of its key, value and
inline comment, plus its resolved name: a key inside `[SIO2]` named `CHA`
resolves to `SIO2_CHA`.

- **set** on a key that exists replaces only the value. Where it can, it
  keeps the inline comment in the same column.
- **set** on a new key goes into its card's block, in this order of
  preference:
  - after the last key of the same card instance, laid out like that
    line;
  - else into a `[SECTION]` whose prefix the key carries, written bare;
  - else into the flat part of the file, above the first `[SECTION]`.

  The file chosen is the one holding that card's keys. That may be an
  `INCLUDE`, as with `CFDC_DRIVE_B` going into `CFDC.disks.cnf`.
- **remove** deletes that key's lines and nothing else.
- **New lines** take the file's own line ending.
- **Values** must be printable ASCII, with no surrounding spaces and
  nothing the parser would read as an inline comment.

## API

All responses are JSON. Errors come back as `{"error": "..."}` with a
4xx or 5xx status.

**Requests are refused unless they come from this editor:**
- a `Host` other than `127.0.0.1:PORT` or `localhost:PORT` gets 403;
- an `Origin` other than ours gets 403;
- a POST whose `Content-Type` is not `application/json` gets 415.

| Method + path | Request | Response |
|---|---|---|
| `GET /api/schema` | - | `cpmemu --dump-schema`, run once at start-up |
| `GET /api/profiles` | - | `{"profiles": [{name, file, includes: [..], included_by: [..]}]}` |
| `GET /api/profile?name=N` | - | `{"name", "profile": MODEL}` |
| `POST /api/validate` | `{"name", "edits": [EDIT]}` | `{"exit_code", "changed": [file], "dryrun": DRYRUN, "profile": MODEL}`; nothing is written |
| `POST /api/save` | `{"name", "mtimes": {file: mtime}, "edits": [EDIT]}` | 200 `{"saved": [file], "dryrun", "profile"}`; 409 `{"conflicts": [file]}`; 422 `{"dryrun"}` |
| `POST /api/new` | `{"name", "from"}` (`from` defaults to `default`) | `{"name", "from"}`; 409 if the name is taken |
| `GET /api/files?kind=rom` | - | `{"files": [{path, first, last, bytes}]}`, ROMs from `..\rom` |
| `GET /api/files?kind=disk` | - | `{"files": [{path, size, format}]}`, `.dsk`/`.hdd` under `..\disks` (skips `.unpacked`) |
| `GET /api/files?kind=diskmap` | - | `{"files": [{path}]}` |
| `GET /api/host` | - | `{"com_ports": ["COM3", ..], "midi_out": [{index, name}]}` |
| `POST /api/docs` | `{}` | `{"opened": PATH}`: the editor opens the HTML manuals' `index.html` in the browser (`docs\` beside cpmemu.exe, else `docs-html\` above it); 404 if there are none. The top bar's Docs button |
| `GET /api/ping` | - | `{"ok": true}`. The page asks every 2 s; after two failures in a row it closes its tab, or shows "The profile editor has stopped" if the browser won't close it or there are unsaved edits |

- **EDIT** is `{"op": "set", "key", "value", "file"?}` or
  `{"op": "remove", "key", "file"?}`.
  - `key` is the resolved name (`SIO2_CHA`, not `CHA`).
  - Without `file`, the edit goes to the key's effective definition, the
    last one in parse order.
  - For a key that isn't set anywhere yet, the edit goes to its card's
    block (see above).
- **MODEL** is `{"files": [{file, mtime, writable, lines: [{n, kind,
  text, key?, raw_key?, value?, comment?, include?, section?}]}], "keys":
  [{key, value, file, line}]}`.
  - `keys` lists each key once, at its effective definition.
  - `file` is relative to the profiles folder.
  - `mtime` is a string; send it back in `mtimes` when saving.
- **DRYRUN** is the output of `cpmemu --dry-run`, with file names mapped
  back from the temporary copies to the real ones.

**Validate and save** apply the edits in memory. They then write a
temporary copy of each file beside the original (`.~pe<pid>-name.cnf`),
so relative paths like `ROM = ..\rom\...` still resolve, with `INCLUDE`
lines pointed at the copies. They run `cpmemu --dry-run` on the copy and
delete the copies.

**Save also checks two things before writing:**
- Each file it would write must still have the mtime the client loaded
  (§10.5). Otherwise it returns 409.
- The dry run must give exit code 0 (§11). Otherwise it returns 422.

It then writes each changed file through a temp file and an atomic
rename.
