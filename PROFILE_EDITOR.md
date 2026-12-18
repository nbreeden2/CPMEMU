# CPMEMU Profile Editor - Design Specification

A visual editor for cpmemu `.cnf` profiles. It covers every board, port,
ROM, disk path, socket address and serial backend that a profile can set.
The editor does not keep its own copy of the hardware facts: it gets them
from `cpmemu.exe`. Building it starts with some groundwork in the core
emulator: a real S-100 bus model, per-card descriptors, and one driver able
to run several instances of a card.

Status: Phase 1 (bus model, §4) implemented 2026-11-12; Phase 2 (card
descriptors, §5), Phase 3 (multi-instance cards, §7) and Phase 4 (tooling
flags + generated default.cnf and GUIDE Appendix A, §8-9) 2026-11-13;
Phase 5 (editor backend, §10.1/10.4/10.5), Phase 6 (the UI, §10.3) and
Phase 7 (packaging) 2026-11-13: all phases are done.

## Contents

1. Goals
2. Non-goals
3. Architecture
4. Bus model
5. Card descriptors
6. Seed descriptor table (for Neil to correct)
7. Multi-instance cards
8. Schema and tooling flags
9. The default profile
10. The editor
11. Validation rules
12. Open questions
13. Implementation order
14. References

---

## 1. Goals

- **Every profile setting can be edited visually.** The editor covers card
  enables, port bases, serial backends and baud rates, ROM images, disk
  paths, socket addresses, CPU and clock, `INCLUDE` files and `[SECTION]`
  scope.
- **One source of truth.** The hardware facts (ports, decode rules,
  allowed values, defaults, help text) live in cpmemu's C code, next to the
  code that uses them. The editor, GUIDE Appendix A and the default profile
  are all *generated* from that one source. The editor keeps no dataset of
  its own.
- **The editor and the emulator always agree.** The editor validates a
  profile by asking `cpmemu.exe` (`--dry-run`), so no rule is
  re-implemented in JavaScript.
- **Saving keeps the file as written.** Comments, spacing, order, sections
  and `INCLUDE` structure survive an edit untouched. Only the values that
  changed are rewritten.
- **The emulator models the real bus.** A board decodes its whole address
  block, overlapping boards all see every write, reads wire-AND, and
  overlaps are reported, not silently resolved.

## 2. Non-goals (v1)

- Editing `diskmap.json`, `d7a-player.cnf` or other companion configs.
- Launching cpmemu or its companion programs from the editor. The editor
  does edit the keys that tell cpmemu which companions to start
  (`_AUTOSTART`, `_DEVICE`, `SOUND_CART`), shows each companion's command
  line, and writes it into the profile as a `#>` comment; cpmemu does the
  starting (COMPANIONS.md sections 6 and 9).
- Editing a profile while cpmemu is running it. cpmemu reads profiles only
  at startup; the one exception is the `*.disks.cnf` files, see §10.5.
- Cycle-level bus timing. The bus model covers who decodes which port and
  what value comes back, not electrical timing.
- A native window. The UI runs in the default browser.

## 3. Architecture

```
  +--------------------+   HTTP (loopback)   +------------------------+
  |  Browser UI        | <-----------------> |  profile-editor.exe    |
  |  (embedded HTML/JS)|                     |  C, tiny HTTP server   |
  +--------------------+                     |  reads/writes .cnf     |
                                             +-----------+------------+
                                                         | spawns
                                                         v
                                             +------------------------+
                                             |  cpmemu.exe            |
                                             |  --dump-schema         |
                                             |  --dry-run <profile>   |
                                             |  --dump-default-cnf    |
                                             +------------------------+
```

- **`profile-editor.exe`** is a small C program built next to cpmemu. It
  serves the UI on loopback, opens the default browser, and does all the
  file I/O. It contains no hardware knowledge.
- **`cpmemu.exe`** is the authority. The editor runs the `cpmemu.exe` that
  sits in its own folder, so the schema always matches the build that will
  run the profile.
- This keeps the project's rule that each UI runs as its own process, and
  ships with no Python, in line with the runtime distribution.

## 4. Bus model

### 4.1 Before Phase 1

`s100.c` kept `port_cards[256]`, one owner per port. `s100_register()`
overwrote that owner silently (last writer wins). `IN` called the owner, or
returned `FF` if nothing owned the port. `OUT` called the owner, or dropped
the write. Two consequences:

- Overlapping boards are not modelled. A card that decodes a whole block
  but only answers on a few ports cannot be expressed.
- Ports that are shared by design cannot work. Every bank-switched
  Cromemco memory board listens to `OUT 40h`, but because only one card can
  own port 40h, `cromemco_sdi.c` has to switch off the 48KTP boards
  whenever `CROMEMCO_BANK` or `MMU` is on. So CDOS and Cromix cannot use
  SDI + 48KTP today.

### 4.2 New model

Each board declares two port sets (§5):

- **decoded**: the ports where the board is selected. For example, the
  SIO-2 decodes A4-A7 only, so it is selected on all 16 ports of its block.
- **implemented**: the ports where something on the board answers.

Dispatch:

- `OUT p, v`: every card that **decodes** `p` gets `port_out(p, v)`. A card
  that decodes but does not implement `p` ignores the write.
- `IN p`: start with `FF`, the value the pull-ups leave on the bus. For
  each card that decodes `p`, AND in its value. A card that decodes but
  does not implement `p` contributes `FF`; Neil has confirmed that on every
  card he has tested. Low always wins: the model treats open-collector and
  tri-state contention alike (Neil, 2026-11-12). Every decoding card's
  `port_in` runs, so read side effects (such as an 8251 data read clearing
  RxRDY) happen on every board, as on real hardware.
- Ports that no card decodes behave as today: reads return `FF`, writes
  are dropped.

Implementation (done): `port_cards[256]` became a small owner list per
port (`port_owners[256][S100_MAX_SHARE]` + `port_nowners[256]`,
`S100_MAX_SHARE = 4`). A port with a single owner keeps a direct call, so
the hot path is unchanged; only shared ports loop. A card is listed once
per port, because the SIO-2 driver shares one `s100_card_t` across its
instances.

`s100_port_owner()` was replaced by `s100_port_owner_count()`,
`s100_port_owner_at()`, `s100_port_owned_by()` and
`s100_port_shared_by_design()`. `MON> CARDS` prints a `shared NN:` line
per multi-owner port, tagged `[by design]` or `[OVERLAP]`.

### 4.3 Overlap reporting

After all cards register, cpmemu walks the 256 ports:

- **Shared by design**: every owner of the port belongs to the same *share
  group*, for example `cromemco-bank` on 40h. Today a card declares this
  with `s100_register_shared(..., "cromemco-bank")`; from Phase 2 the
  descriptor's `share_group` supplies it. These overlaps are silent.
- **Any other overlap**: a startup warning, and the machine still runs:

  ```
  bus: ports 0E-0F decoded by SIO2 (block 00-0F) and DAZZLER
  ```

This matches the "period-correct user responsibility" principle: real
S-100 hardware let you strap two boards onto one port, and the emulator
runs that machine faithfully and tells you about it.

### 4.4 Memory side

The bus model above covers I/O ports. Memory-mapped claims (ROM ranges
from HEX files, the 48KTP window 4000-FFFF, MMU common area) feed the
editor's memory map (§10.3) and the dry-run warnings. Arbitration between
bank-select memory boards and 48KTP pages once both respond to 40h is open
question Q4.

### 4.5 Regression check

Run after every core phase:

- `cpmemu\tests\cpu\run-zex.bat`: ZEXDOC + ZEXALL, 67/67 each.
- `python cpmemu\tests\boot\boot_smoke.py`: boots `quiet`, `GameNight`,
  `dazzler`, `mandel`, `altair`, `altair8mb`, `cromemco`, `z1`,
  `cromemco-sdi`, `cdos` and `cromix` to their prompts and captures
  `MON> CARDS`. Diff `tests\boot\out\` against `tests\boot\baseline\`.
- `python cpmemu\tests\boot\bus_check.py`: shared-port behaviour (§4.2,
  §4.3).
- `_bench_work\verify_live.py` when the SDI send path changes.

Phase 1 result (2026-11-12): ZEXDOC and ZEXALL 67/67; boot suite 10
pass plus z1 known-fail (it also fails in the 1.1 package); every
`MON> CARDS` list is identical to the HEAD baseline; `bus_check.py`
passes.

## 5. Card descriptors

Every card has one `card_desc_t`, and all of them live in one data file,
`cpmemu\src\card_desc.c` (types in `card_desc.h`). One file rather than one
per card keeps the descriptors linkable from both cpmemu and cpmemutk
without tying them to a card's code. The descriptor is what
`--dump-schema` will emit, what overlap reporting reads, and what the
editor enforces.

As built in Phase 2 (see `card_desc.h` for the full comments):

```c
typedef struct {            /* one CNF key                                */
    const char *key;        /* "@_CHA": '@' = instance name (SIO2, SIO2B) */
    key_type_t  type;       /* KT_BOOL, KT_ENUM, KT_INT, KT_HEX8, KT_HEX16,
                               KT_STRING, KT_PATH, KT_HOST, KT_HOSTPORT,
                               KT_BACKEND, KT_DRIVES                      */
    const char *def;        /* default as CNF text, NULL = none           */
    const char *choices;    /* KT_ENUM: "internal|fdcserver|off"          */
    long        min, max;
    unsigned    flags;      /* KF_ENABLE, KF_REQUIRED, KF_REL_CNF,
                               KF_ALIAS, KF_GLOBAL                        */
    const char *alias_of;   /* KF_ALIAS: canonical key                    */
    const char *help;       /* one line                                   */
} key_desc_t;

typedef struct {            /* one implemented port (or a run of them)   */
    uint8_t offset, count;  /* from the instance base; count 0 = 1        */
    uint8_t rw, flags;      /* PR_R/PR_W/PR_RW; PR_OPTIONAL, PR_SHARED    */
    uint8_t inst_mask;      /* instances that have it; 0 = all            */
    const char *role;       /* "chA 8251 data"                            */
} port_role_t;

typedef struct { const char *name; uint8_t base; const char *s100_name; }
    card_inst_t;            /* "SIO2B", 0x20                              */

typedef struct {
    const char *id, *title, *maker, *s100_name;
    decode_t    decode;     /* FULL, BLOCK16, BLOCK8, BLOCK4, NONE        */
    uint8_t     base_step;  /* strap granularity; 0 = fixed               */
    const char *share_group;            /* "cromemco-bank" or NULL        */
    const card_inst_t *inst;  int n_inst;
    const port_role_t *ports; int n_ports;
    const key_desc_t  *keys;  int n_keys;
    const char *verified, *notes;
} card_desc_t;
```

- **decoded** ports = the instance's whole block (from `decode` and the
  base). **implemented** ports = base + each `port_role_t.offset`.
- **Global keys** (`ROM`, `CPU`, `CPU_SPEED`, `FIF_DISKMAP`, `CON_AUX`,
  `CONTROL_PORT`, ...) live in a pseudo-card descriptor `SYSTEM` with
  `DECODE_NONE`.
- **Fixed-address cards** use base 00 with absolute offsets (FIF at FD,
  MMU at 40 + F3). Strappable cards use their real default base.
- **Keeping the parser honest.** The hand-written `ieq(key, "...")` chain
  in `config.c` stays for now. A build-time test (`tests\config\keys.py`,
  run by `build.bat`) fails the build if any key literal in `config.c` has
  no `key_desc_t`, or if any `key_desc_t` names a key the parser does not
  handle. Simple keys can move to table-driven parsing later; that is not
  a v1 requirement.
- **Keeping the ports honest.** At startup `card_desc_check_registered()`
  compares each installed card's bus claims with its descriptor and prints
  a `desc:` line for any port one has and the other doesn't. Silent when
  they agree; `tests\boot` fails on any `desc:` line.
- **`verified`** records who checked the hardware facts and when, e.g.
  `"Neil 2026-11-12"`. Unverified descriptors are flagged in the editor and
  in `--dump-schema`.

## 6. Seed descriptor table (for Neil to correct)

The **ports now** column comes from the code today. Every other column is
a proposal. Entries marked **?** are unverified; ✔ means Neil has
confirmed the fact. Neil keeps a working copy in `card_info.xlsx`.

Where a decode is still **?**, the descriptor assumes `FULL` (the board
decodes only the ports it uses). Neil: a safe assumption for most cards.

| Card (key) | Maker | Ports now | Decode | Base jumper | Notes / questions |
|---|---|---|---|---|---|
| SIO-2 (`SIO2`, `SIO2B`) | IMSAI | 02-05 + 08 / 22-25 + 28 | BLOCK16 ✔ | block 00-F0 ? | 8251 A at +2/+3, B at +4/+5, card control at +8 (code: `port_base + 6`). Unused offsets read FF ✔. Baud jumper set 110, 150, 300, 600, 1200, 2400, 4800, 9600 ? Is the control port at +8 right? |
| 88-2SIO (`SIO88`, `SIO88B`) | MITS | 10-13 / 14-17 | BLOCK4 ✔ | any 4-port base ? | Two cards at 10 and 14 share one 16-port block, so the board can't be BLOCK16. 6850 A at +0/+1, B at +2/+3. Baud set ? |
| TU-ART 0A / 1A / 1B (`TUART0A`, `TUART1A`, `TUART1B`) | Cromemco | 00-03, 05-09 / 20-24 / 50-54 | ? | ? | 0A leaves port 04 unclaimed on purpose (16FDC uses 04). Timer ports 05-09 on 0A. Decode ? |
| FIF (`FIF`) | IMSAI | FD | FULL ? | fixed ? | Disk controllers FIF/DCDD/CFDC are mutually exclusive (existing rule). |
| CP-A front panel (`CPA`) | IMSAI | FF | FULL ? | fixed | Switches read / LEDs written at FF. |
| 88-DCDD (`DCDD`) | MITS | 08-0A | ? | fixed ? | Port 08 = SIO-2 card-1 control port: a conflict if both are on. |
| 16FDC (`CFDC`) | Cromemco | 04, 30-34 | ? | ? | 04 sits in block 00-0F, so it overlaps an SIO-2 at block 00. |
| WDI-II (`WDI`) | Cromemco | E0-EF | BLOCK16 ✔ | ? | Coexists with any floppy controller. |
| Dazzler (`DAZZLER`) | Cromemco | 0E-0F | ? | strappable ✔ | Stock software expects 0E/0F; moving it needs patched software (period practice: DDT patches). Overlaps an SIO-2 at block 00 (GameNight). |
| SDI (`SDI`) | Cromemco | 80-83 (+40 with 48KTP) | ? | ? | 48KTP: share group `cromemco-bank` on 40h; memory window 4000-FFFF. |
| Cromemco bank select (`CROMEMCO_BANK`) | Cromemco | 40 | FULL | fixed | Share group `cromemco-bank`. Also the C000-DFFF boot-ROM overlay. |
| D+7A (`D7A`) | Cromemco | 18-1F (`D7A_PORT_BASE`) | BLOCK8 ✔ | any 8-port base ? | Base is already configurable. |
| Am9511 APU (`APU`) | emulator construct ✔ | A2-A3 | NONE | fixed | No physical board is modelled ✔. |
| Sound card (`SOUND`) | emulator construct ✔ | B0 (`SOUND_PORT`) | NONE | configurable | No physical board; one port ✔. The optional 6850 MIDI UART at B2/B3 (`SOUND_MIDI_PORT`) is a separate descriptor, `SOUND_MIDI`. |
| PTR-300 (`PTR300_*`) | IMSAI | F6 (`PTR300_PORT`) | ? | configurable | |
| MMU (`MMU`) | Z80pack construct | 40, F3 | NONE | fixed | Not in `cromemco-bank`: MMU + 48KTP on 40h gives an overlap warning. |
| RTC (`RTC`) | Z80pack construct | 41-42 | NONE | fixed | |
| Legacy console (`SIO_BACKEND`) | emulator construct | 02-05, 22-25 | NONE | fixed | Retire once multi-instance SIO-2 lands (Q6). |

Building this table turned up one piece of profile-comment drift: every
profile says the SIO-2 uses "ports 02-05", but the code also claims its
control port, 08. Once the profile comments are generated from descriptors
(§9), drift like this goes away.

## 7. Multi-instance cards

`sio2.c` and `sio88.c` are already single drivers that take a `port_base`;
only the instance table in `io.c` is hard-coded (`sio2_init(0x02, ...)`,
`sio2_init(0x22, ...)`). The change:

- **Instances per card type**, named `<ID>`, `<ID>B`, `<ID>C`, `<ID>D`
  (up to `max_instances`). This keeps today's `SIO2` / `SIO2B` names.
- **A `_BASE` key per instance**, giving the jumpered base. For a BLOCK16
  card that is the block base (`SIO2_BASE = 00`, `SIO2B_BASE = 20`). The
  UART ports follow from the descriptor's offsets, so they cannot be set to
  something the wiring can't produce.
- **Defaults reproduce today's machine.** `SIO2` defaults to block 00 and
  `SIO2B` to block 20, so every existing profile behaves exactly as before
  with no edits.
- **Same pattern for other cards** wherever a base is strappable: `SIO88`,
  `DAZZLER`, `D7A` (`D7A_PORT_BASE` becomes an alias of `D7A_BASE`),
  `SOUND`, `PTR300`. Old key names keep working as aliases.

**As built (Phase 3, 2026-11-13):**

- `SIO2`..`SIO2D` and `SIO88`..`SIO88D`. The instance names and default
  bases come from the descriptors; `config.c` matches
  `<instance><suffix>` for each (`""`, `_BASE`, `_CHA`, `_CHB`,
  `_CHA_BAUD`, `_CHB_BAUD`) into `g_config.sio2[]` / `sio88[]`.
  `tests\config\keys.py` checks those suffixes against the descriptors.
- The C and D instances have no default base (descriptor base `-1`): an
  enabled one without `_BASE` is a config error. So is two cards of one
  family on the same base, since the emulator models one board per base.
- New canonical keys `D7A_BASE`, `SOUND_BASE`, `SOUND_MIDI_BASE`,
  `PTR300_BASE`, `DAZZLER_BASE`; the old `D7A_PORT_BASE`, `SOUND_PORT`,
  `SOUND_MIDI_PORT`, `PTR300_PORT` are `KF_ALIAS` entries.
- Every `_BASE` value is checked by `card_desc_base_problem()`: a multiple
  of the strap granularity, with all the card's ports at or below FF. A bad
  one is an error (exit 2), per §11. This tightens `D7A_PORT_BASE`: it now
  has to be a multiple of 08 (BLOCK8, Neil 2026-11-13).
- SIO-2 / 88-2SIO snapshots moved to format v2 (a slot-count byte); v1
  snapshots still restore.
- `tests\boot\instance_check.py` covers extra instances, moved cards,
  the error cases and a snapshot round trip.

## 8. Schema and tooling flags

All three flags print to stdout and exit without starting the CPU, opening
sockets, or connecting to companion programs.

### 8.1 `cpmemu --dump-schema`

Prints JSON built from the descriptor registry:

```json
{
  "cpmemu_version": "1.1",
  "schema_version": 1,
  "cards": [
    {
      "id": "SIO2", "title": "IMSAI SIO-2 serial", "maker": "IMSAI",
      "decode": "block16", "base_default": "00",
      "base_choices": ["00","10","20", "...", "F0"],
      "max_instances": 4,
      "ports": [ {"offset": 2, "role": "chA data",   "rw": "RW"},
                 {"offset": 3, "role": "chA status", "rw": "RW"} ],
      "share_group": null,
      "verified": "Neil 2026-11-12",
      "keys": [
        {"key": "CHA_BAUD", "type": "enum",
         "choices": ["0","110","150","300","600","1200","2400","4800","9600"],
         "default": "0",
         "help": "TX throttle in baud; 0 = unthrottled (emulator only)"}
      ]
    }
  ],
  "rules": [ {"kind": "exclusive", "cards": ["FIF","DCDD","CFDC"]} ]
}
```

Cross-card rules (disk-controller exclusivity, `SOUND_MIDI` needs `SOUND`,
`CON_AUX` is global-only) appear under `rules`.

### 8.2 `cpmemu --dry-run --profile NAME` (or `--dry-run FILE`)

Parses the profile with the real parser, applies the descriptors, and
prints JSON. It does **not** call card init, so it has no side effects. The
output:

- every resolved key, with the file and line it came from (`INCLUDE`
  aware) and its `[SECTION]` scope;
- the 00-FF port map, listing each card that decodes and implements every
  port;
- the memory map: ROM ranges read from the HEX files, the 48KTP window and
  bank-select effects;
- errors and warnings, each tied to a file and line: missing ROM, missing
  `FIF`, a bad value, a disk-controller conflict, a port overlap, an
  unknown key;
- the exit code the real start-up would give (0 or 2).

### 8.3 `cpmemu --dump-default-cnf`

Prints the generated default profile (§9).

### 8.4 Generated GUIDE Appendix A

A small script (`packaging\gen-cnf-ref.py`, build-time only) turns
`--dump-schema` output into the GUIDE Appendix A tables, between marker
comments. The defaults drift fixed in `74b22bb` then can't recur.

### 8.5 As built (Phase 4, 2026-11-13)

- All three flags live in `cpmemu\src\tooling.c`; `main.c` handles them
  right after argument parsing, before anything starts.
- **Schema:** as §8.1, plus per-instance `base_default` and
  `ports_at_default`, `per_instance` on keys, and `base_choices` for
  block-decoded cards. The baud `enum` in the §8.1 sketch is not used:
  `*_BAUD` stays an int until Neil confirms the jumper set (§6).
- **Dry run:** `config.c` gained observers (`config_set_observers`). Every
  key is reported as parsed, and every parser message goes through
  `cfg_err` / `cfg_note`, which print exactly as before and also feed the
  dry run's `errors` / `warnings` with file and line. Which cards install
  is restated from `io_init` in `card_installed()`;
  `tests\config\dryrun_check.py` compares that prediction with the live
  `MON> CARDS` of every shipped profile. The memory map lists the ROM's
  first-to-last loaded byte, the 48KTP window and banking notes.
  Decoded-but-unused ports (a SIO-2's spare block ports) appear in the
  port map as "decoded, not used (reads FF)" and are not overlaps.
- **Staleness:** `build.bat` runs `tests\config\default_cnf.py` and
  `packaging\gen-cnf-ref.py --check`, and fails the build if
  `profiles\default.cnf` or GUIDE Appendix A no longer match the
  descriptors. Regenerate with `default_cnf.py --write` and
  `gen-cnf-ref.py`.
- **User-facing text:** a descriptor's `help` and `notes` now reach users
  (default.cnf, GUIDE, editor), so they must stay free of design-doc
  references and ASCII-only (CMD shows the .cnf).

## 9. The default profile

`profiles\default.cnf` is **generated** by `--dump-default-cnf`:

- **Every key, commented.** Each card has a block listing every key with
  its ports, allowed values and help text. Keys the machine doesn't use
  are present but commented out.
- **The machine it configures is quiet.cnf's plus the front panel:**
  `FIF = internal`, an SIO-2 at block 00 with channel A as the `cmd`
  console, and `FRONTPANEL = on` with `FRONTPANEL_AUTOSTART = on` (and its
  `#>` line); every other card off. It boots with `GO F800` then `BO`.
  (Front panel added 2026-12-04 with the 1.4 profile set.)

**Decisions of 2026-11-13 (Neil), after using the Phase 6 editor:**

- **A profile lists only what is fitted.** Every card defaults to off,
  `FIF` included: the "a loaded config must set `FIF`" rule is gone. In
  the generated `default.cnf` an off card's line is a commented
  `# NAME = on`. The editor removes an enable line when a card is
  switched off, rather than writing `= off`. The editor's backplane is the
  list of every card.
- **A switched-on card is fitted even with nothing attached.** A serial
  card with no channel backend answers its ports with idle channels; a
  PTR-300 with no backend reads FF.
- **TU-ART and PTR-300 have on/off keys** (`TUART0A = on` +
  `TUART0A_CHA`, `PTR300 = on` + `PTR300_BACKEND`). The older backend-only
  forms still work.
- **Starting values are the editor's, not cpmemu's.** Switching a card on
  in the editor writes them (`TUART0A_CHA = cmd`,
  `PTR300_BACKEND = file:printer.txt`). They live in the descriptors
  (`card_start_t`) and reach the editor through the schema; cpmemu never
  applies them.
- **It replaces the hand-maintained 436-line `CPMEMU.CNF`** as the
  reference document. Whether `CPMEMU.CNF` itself becomes a copy of
  `default.cnf` is open question Q3.
- **A build-time check** regenerates `default.cnf` and fails if the
  committed copy differs, so it can't go stale.

Card blocks in generated files use one fixed layout, so the editor can
place new keys predictably (§10.4).

## 10. The editor

### 10.1 Backend: `profile-editor.exe`

- **C, Winsock.** A minimal HTTP/1.1 server bound to `127.0.0.1:13790`.
  13790 doesn't collide with any port in use or planned: 13740, 13750-53,
  13760, 13770, 13775.
- **Startup:** start the server, then open the default browser at the
  editor URL.
- **UI files** (HTML/JS/CSS) are embedded at build time as a generated C
  array, so the editor is a single exe.
- **Finding cpmemu.** It runs the `cpmemu.exe` in its own folder, or one
  named with `--cpmemu PATH`. It fails loudly if there is none.
- **Profiles folder:** the `profiles\` folder next to that exe (the
  runtime folder). See Q2 for the dev-tree template folder.

Endpoints:

| Method + path | Purpose |
|---|---|
| `GET /api/schema` | cached `cpmemu --dump-schema` |
| `GET /api/profiles` | list of `.cnf` files, with the `INCLUDE` graph |
| `GET /api/profile?name=X` | line model of X and its includes (§10.4) |
| `POST /api/validate` | write a temp copy, run `--dry-run`, return the JSON |
| `POST /api/save` | write changed files (mtime-checked, §10.5) |
| `POST /api/new` | new profile from `default.cnf` or any existing profile |
| `GET /api/files?kind=rom\|disk\|diskmap` | file pickers: ROMs (with HEX load ranges), disk images (size-detected format), diskmap files |
| `GET /api/host` | COM ports and MIDI devices, from Windows enumeration. On Linux: `/dev/ttyUSB*` and `/dev/ttyACM*`, no MIDI devices yet, and `"platform": "linux"` (the page then says "Serial port") |
| `POST /api/docs` | the top bar's Docs button: the editor opens the HTML manuals' index in the browser (a page from http:// can't link to file:// itself) |
| `GET /api/ping` | "still running?" The page asks every 2 s; when the editor stops (Ctrl-C, console closed) the tab closes itself, or shows a "stopped" notice if the browser refuses or there are unsaved edits |

### 10.2 Profile lifecycle

- **New** creates a profile from `default.cnf` (the established starting
  point) or from any existing profile, then **Save As** a new name. Names
  are validated (no spaces or reserved names).
- **Open**, edit, **Save**. **Revert** discards unsaved edits.
- Every edit triggers a debounced `POST /api/validate`, so the port map and
  warnings are always the real parser's view.

### 10.3 Views

- **Backplane:** one slot per card instance, with an on/off toggle, maker,
  base jumper (offered only from `base_choices`) and its ports. Unverified
  descriptors carry a marker.
- **Card panel:** that card's keys, with a control per type:
  - **enum:** a drop-down, e.g. baud;
  - **path:** a file picker scoped to the right folder;
  - **backend:** a structured form for `cmd`, `tcp-listen:PORT`,
    `tcp:HOST:PORT`, `com:COMn[:baud,DPS]`, `modem:...`, `file:PATH`,
    `midi:[n]` or `off`;
  - **host:port:** two fields.
- **Port map:** a 16 x 16 grid of 00-FF. Each cell shows the decoding and
  implementing cards. Shared-by-design ports are tinted; overlaps are red,
  with the warning text.
- **Memory map:** 0000-FFFF, showing ROM ranges, RAM, the 48KTP window and
  bank effects.
- **Problems:** the dry-run errors and warnings. Clicking one jumps to the
  key.
- **Source:** the raw `.cnf` text, read-only in v1, with the lines changed
  by unsaved edits highlighted.

### 10.4 Comment-preserving save

The backend loads each file into a line model: one entry per line, each of
kind `blank`, `comment`, `section`, `include` or `key`. A `key` entry
records the raw text plus the spans of the key, the value and any inline
comment.

- **Change a value:** replace only the value span. Spacing, alignment and
  the inline comment stay.
- **Add a key:** insert it inside its card's block (after the card's last
  existing key, or under its `[SECTION]`). If the card has no block, append
  one at the end in the generated layout. Values are written in the file's
  existing style (`[SIO2]` + `CHA =` versus flat `SIO2_CHA =`).
- **Remove a key:** delete that one line, leaving the comments around it.
- **Keys from an `INCLUDE`d file** are edited in that file, and the UI shows
  which file they come from.
- **Line endings:** files are written with no BOM and ASCII-only values,
  since the profiles are CMD-visible (no em-dashes). As built, a new line
  takes the file's own line ending (CRLF for a file that has none): the
  profiles in the dev tree are LF, and a CRLF line added to an LF file
  would leave it with mixed endings.
- **As built (Phase 5):** a new key whose card has keys only in an
  `INCLUDE`d file goes into that file (`CFDC_DRIVE_B` lands in
  `CFDC.disks.cnf` beside `CFDC_DRIVE_A`). The API contract is in
  [profile-editor\README.md](profile-editor/README.md).

### 10.5 Concurrency

`MON> CFDC MOUNT`, `MON> DCDD` and `MON> FIF` mount commands rewrite their
`*.disks*.cnf` include files while cpmemu runs. On save the backend checks
each target file's mtime against the time it was loaded. If a file changed
underneath, the backend refuses the save and offers a reload of that file.

## 11. Validation rules

| Situation | Editor | cpmemu |
|---|---|---|
| Physically impossible: base not in `base_choices`; port offset not on the board; baud not in the generator set | Not offered in the UI | Error, exit 2 |
| Malformed value, unknown key, missing ROM, no `FIF =` | Problem, save blocked | Error, exit 2 (as today) |
| Two disk controllers on | Warning, save allowed | Warning, last enabled wins (as today) |
| Port overlap outside a share group | Red port map + warning, save allowed | Startup warning, runs with the wire-AND bus |
| Overlap within a share group | Tinted, no warning | Silent |
| `SOUND_MIDI = on` without `SOUND` | Warning | As today |

Unknown keys are reported but never removed: hand-added keys survive a
round trip.

## 12. Open questions

- **Q1. Hardware facts.** Every **?** cell in §6. Neil will correct and
  fill in the table; descriptor values follow his corrections.
- **Q2. Which profiles folder.** In the dev tree, edit `cpmemu\profiles\`
  (the template, committed) or `build\profiles\` (runtime)? The proposal is
  that the editor edits the folder beside its cpmemu.exe, with
  `--profiles DIR` to point it at the template tree.
- **Q3. `CPMEMU.CNF`.** Should it become a straight copy of the generated
  `default.cnf`, or stay a separate hand-written file that `INCLUDE`s
  nothing?
- **Q4. Memory arbitration on 40h.** With the 48KTP and Cromemco banking
  both answering `OUT 40h`, which board drives 4000-FFFF for each bank
  value? The proposal mirrors Cromemco practice: each board enables only on
  its own bank bit, so 20h/40h select a 48KTP page and other bits select
  bank memory. To confirm against real behaviour.
- **Q5. Instance names.** Is `SIO2C`/`SIO2D` for a third and fourth card
  acceptable, or would you prefer `SIO2.1`-style names? Phase 3 shipped
  `SIO2C`/`SIO2D`; renaming is a data edit in `card_desc.c`.
- **Q6. Retire `SIO_BACKEND`.** Once multi-instance SIO-2 lands, should the
  legacy single-USART placeholder go, given that CPMEMU.CNF and every
  profile already name a real card?
- **Q7. Default profile wording.** The default machine is assumed to be
  quiet.cnf's (FIF internal + SIO-2 console). To confirm.

## 13. Implementation order

Each phase is its own commit (or commits). Every core phase ends with the
§4.5 regression check.

1. **Bus model** (§4) - DONE 2026-11-12: owner lists per port, write
   broadcast, wire-AND reads, `MON> CARDS` showing shared ports, overlap
   warnings, `s100_register_shared()` for port 40h. The
   48KTP/`CROMEMCO_BANK` exclusion is gone and CDOS + SDI + 48KTP is
   proven by `tests\boot\bus_check.py`.
2. **Descriptors** (§5, §6) - DONE 2026-11-13: `card_desc.c` holds 20
   descriptors (19 cards + `SYSTEM`) covering all 84 CNF keys;
   `tests\config\keys.py` runs in `build.bat`; the startup `desc:` check
   runs in every boot test. Neil corrects §6 in parallel; corrections are
   data-only edits to `card_desc.c`.
3. **Multi-instance cards** (§7) - DONE 2026-11-13: up to four SIO-2s and
   four 88-2SIOs, `_BASE` keys for every strappable card, old names kept
   as aliases (117 keys). Every shipped profile boots with an unchanged
   port map.
4. **Tooling flags** (§8) - DONE 2026-11-13: `--dump-schema`, `--dry-run`,
   `--dump-default-cnf`; the generated `default.cnf` plus its staleness
   check; the generated GUIDE Appendix A (§8.5).
5. **Editor backend** (§10.1, §10.4, §10.5) - DONE 2026-11-13:
   `profile-editor\` (C, Winsock, UI embedded at build time): all eight
   endpoints, the line model, mtime-checked save, validation through
   `cpmemu --dry-run` on temp copies, Host/Origin/content-type checks. The
   round-trip test (`--roundtrip`, run by its `build.bat`) gives
   byte-identical files for all 35 shipped profiles;
   `profile-editor\tests\api_check.py` covers every endpoint (37 checks).
   The UI is a placeholder page until Phase 6.
6. **Editor UI** (§10.3) - DONE 2026-11-13: backplane, card panels,
   port map, memory map, problems list, source view, plus the §10.2
   lifecycle (New from default or any profile, Save, Revert, a debounced
   validate per edit). Plain HTML/CSS/JS embedded in the exe, light and
   dark. `profile-editor\tests\ui_check.py` drives it in headless
   Chrome/Edge (26 checks). Bases of block-decoded cards are a drop-down
   of `base_choices`, so an impossible base is never offered (§11).
7. **Packaging** - DONE 2026-11-13: `profile-editor.exe` in
   `packaging\manifest.psd1` (beside cpmemu.exe, so it finds cpmemu and
   `profiles\` with no flags); make-dist warns if the exe is older than its
   sources; stop.bat closes it; README.txt "CHANGING THE MACHINE"; GUIDE
   §4 "Editing profiles with the profile editor"; CHANGELOG 1.2. Checked
   in the built 1.2 package: all 24 profiles round-trip byte-identical and
   all 18 bootable ones validate clean.

## 14. References

- [GUIDE.md](GUIDE.md): user guide; Appendix A is the CNF key reference
  this design generates.
- [ADDING_A_CARD.md](ADDING_A_CARD.md): the `s100_card_t` interface;
  gains a "write the descriptor" step.
- [SDI_CARD.md](SDI_CARD.md#5-48ktp-dual-port-ram-board) §5: 48KTP and port 40h.
- [PLAN.md](PLAN.md): the cross-cutting design principles.
- `cpmemu\src\s100.c`, `config.c`, `io.c`, `sio2.c`, `sio88.c`,
  `cromemco_sdi.c`: code this design changes.
