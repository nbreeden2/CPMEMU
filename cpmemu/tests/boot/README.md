# Profile boot + bus regression tests

Dev-only Python scripts that drive `build\cpmemu.exe` through its
JSON-RPC control port (13760). Run them after any change to the core
emulator (bus, cards, config), together with `tests\cpu\run-zex.bat`.

```
build.bat
python tests\boot\boot_smoke.py            every profile family (~4 min)
python tests\boot\boot_smoke.py quiet cdos just these
python tests\boot\bus_check.py             shared-port bus model (~1 min)
python tests\boot\instance_check.py        extra cards + _BASE keys (~1 min)
python tests\config\keys.py               descriptor keys vs config.c (build.bat runs it)
python tests\config\default_cnf.py        profiles\default.cnf up to date (build.bat runs it)
python tests\config\dryrun_check.py       --dry-run vs the live CARDS (after boot_smoke)
```

`dryrun_check.py` compares what `cpmemu --dry-run` predicts for every
shipped profile with the `MON> CARDS` that `boot_smoke.py` captured, so run
it after `boot_smoke.py` (and `instance_check.py`, whose profiles it also
dry-runs).

`instance_check.py` covers PROFILE_EDITOR.md §7: a third SIO-2 and
88-2SIO at jumpered bases (and a byte through one), moved Dazzler/D+7A,
the settings that must stop cpmemu with exit 2, and a snapshot round trip.

The boot scripts also fail on any startup `desc:` line: a card claimed
ports its descriptor in `src\card_desc.c` doesn't list, or the reverse.
`boot_smoke.py` gets them from a short extra start of each profile with
its output piped (the boot run itself must keep its own console), saved to
`out\<name>.startup.txt`.

## boot_smoke.py

Boots each case to its prompt (MEMON `>`/`BO`, ALTMON `*`/`BOOT`, RDOS
`GO C000`, CDOS `A.`, Cromix login + clean `shutdown`), runs `DIR`, then
breaks into MON> and captures `CARDS`. One transcript per profile goes to
`out\`. `baseline\` holds the transcripts from the HEAD build before
Phase 1 of [PROFILE_EDITOR.md](../../../PROFILE_EDITOR.md); diff the
`[cards]` sections to catch port-map changes.

- **Runtime folder `rt\`.** The shipped profiles use the packaged disk
  layout (`disks\FIF`, `disks\DCDD`, `disks\CFDC`), which dev `build\`
  doesn't have. So the script stages `rt\` like the distribution: a fresh
  `cpmemu.exe`, `profiles\` and `rom\` on every run, plus disks copied
  once from `dist\Disks`. Delete `rt\disks` to refresh them.
- **AUTOSTART profiles** boot before the script can subscribe to console
  output, so it launches a copy without the `AUTOSTART` line (`_t_*.cnf`)
  and types `GO <addr>` itself.
- **Windows open minimized and without focus**, so typing elsewhere can't
  land in the emulator mid-test.
- **Companion programs are not started.** Their cards go quiet.
- **Known failures** go in `KNOWN_FAIL` and are reported as XFAIL (the
  list is empty now; z1 was on it until its profile moved from the binary
  MMU to `CROMEMCO_BANK`).
- **GameNight:** `GameNight` crawls with no companions running (a few console
    characters per second), so its case boots to `A>` only and its
    `CARDS` capture is clipped at the top.

## bus_check.py

Writes throw-away `_bus_*.cnf` profiles into `rt\profiles` and checks the
bus model:

| Case | Proves |
|---|---|
| `cdos48` | CDOS + SDI + two 48KTP boards: port 40h `[by design]`, no warning; one `OUT 40h` selects bank 5 *and* banks in the 48KTP page; `IN 40h` = the bank card's value (wire-AND with the SDI's FF) |
| `overlap` | SIO-2 card 2 + TU-ART 1A: `bus: ports 22-24 decoded by ...` warning naming both cards; the machine still runs |
| `mmu48` | Z80pack MMU + 48KTP: port-40 overlap warning; still runs |
