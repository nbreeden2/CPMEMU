"""make_dist_linux.py - build the Linux runtime package (LINUX_PORT.md
section 7). Run through packaging/make-dist.sh.

Stages the allow-list in packaging/manifest.psd1 (the same one
make-dist.ps1 uses for Windows) into dist/cpmemu-<version>-linux-x64/,
writes the launchers, README.txt, VERSION and the HTML docs, and packs
dist/cpmemu-<version>-linux-x64.tar.gz.

Linux differences from the Windows package:
  - programs have no .exe; libSDL3.so.0 replaces SDL3.dll (the display
    programs look beside themselves for it: RUNPATH $ORIGIN);
  - no VC++ runtime DLLs;
  - sound-player is left out until its Linux version exists
    (LINUX_PORT.md 6.7, phase 5);
  - start.sh, stop.sh and GameNight.sh replace the .bat launchers.

Like make-dist.ps1 it only stages: build first (cmake --build build-linux).
The version comes from CPMEMU_VERSION in cpmemu/src/config.h, and
packaging/CHANGELOG.md must have a "## <version>" section.

    python3 packaging/make_dist_linux.py [--no-tar] [--build-dir build-linux]
"""
import argparse
import os
import pathlib
import re
import shutil
import stat
import subprocess
import sys
import tarfile

PKG = pathlib.Path(__file__).resolve().parent
REPO = PKG.parent
ARCH = "linux-x64"

# Windows-only entries of manifest Files, and what replaces them here.
SKIP = {"sound-player/dist/sound-player.exe"}      # phase 5
SDL_DLL = "dazzler-display/SDL3-3.4.4/lib/x64/SDL3.dll"


# ---- manifest.psd1 --------------------------------------------------------

def psd1_block(text: str, key: str) -> str:
    """The text inside `key = @{ ... }` or `key = @( ... )`."""
    m = re.search(r"^\s*" + re.escape(key) + r"\s*=\s*@([({])", text, re.M)
    if not m:
        raise SystemExit(f"manifest.psd1: no {key} section")
    open_c = m.group(1)
    close_c = ")" if open_c == "(" else "}"
    depth, i = 1, m.end()
    while depth:
        c = text[i]
        if c == "'":
            i = text.index("'", i + 1)
        elif c == "#":
            i = text.index("\n", i)
            continue
        elif c in "({":
            depth += 1
        elif c in ")}":
            depth -= 1
        i += 1
    return text[m.end():i - 1]


def strings(block: str) -> list:
    block = re.sub(r"#[^\n]*", "", block)
    return re.findall(r"'([^']*)'", block)


def pairs(block: str) -> list:
    block = re.sub(r"#[^\n]*", "", block)
    return re.findall(r"Src\s*=\s*'([^']*)'\s*;\s*Dst\s*=\s*'([^']*)'", block)


def value(block: str, key: str) -> str:
    m = re.search(re.escape(key) + r"\s*=\s*'([^']*)'", re.sub(r"#[^\n]*", "", block))
    if not m:
        raise SystemExit(f"manifest.psd1: no {key}")
    return m.group(1)


def names(text: str, key: str):
    b = psd1_block(text, key)
    return value(b, "From"), strings(psd1_block(b, "Names"))


# ---- launchers and README -------------------------------------------------

START_SH = """#!/bin/sh
# CPMEMU launcher. The default FIF backend (internal) serves the disks in
# cpmemu itself, so nothing else needs to run. See docs/GUIDE.md.
cd "$(dirname "$0")" || exit 1

# fdcServer is not part of this package; only the developer "fdcserver"
# backend uses it. Say so if CPMEMU.CNF picks it, but keep going.
mode=$(sed -n 's/^[Ff][Ii][Ff][ \\t]*=[ \\t]*\\([A-Za-z]*\\).*/\\1/p' CPMEMU.CNF 2>/dev/null | head -1)
case "$mode" in
    ""|internal|INTERNAL|off|OFF) ;;
    *) echo "NOTE: CPMEMU.CNF selects FIF=$mode, which needs fdcServer installed"
       echo "      separately. The default \\"internal\\" backend needs no server." ;;
esac

echo "Starting cpmemu..."
exec ./cpmemu "$@"
"""

STOP_SH = """#!/bin/sh
# Stop CPMEMU and its display windows (your own processes only).
for p in cpmemu dazzler-display sdi-display vio-display vdm-display tek-display \\
         d7a-player profile-editor frontpanel-display disk-display; do
    pkill -u "$(id -u)" -x "$p" 2>/dev/null
done
echo "Stopped."
"""

GAMENIGHT_SH = """#!/bin/sh
# Game Night: Dazzler, SDI, Tek 4010 and D+7A. cpmemu starts the display
# windows itself (the profile's _AUTOSTART keys).
cd "$(dirname "$0")" || exit 1
exec ./cpmemu --profile GameNight "$@"
"""

CHRISTMAS_SH = """#!/bin/sh
# Christmas: the Christmas cards on the SDI. cpmemu starts the display
# windows itself (the profile's _AUTOSTART keys).
cd "$(dirname "$0")" || exit 1
exec ./cpmemu --profile Christmas "$@"
"""

README = """CPMEMU {ver} ({arch}) - LINUX PREVIEW
==========================================

An IMSAI 8080 / S-100 / CP/M emulator. Unpack and run - nothing to install.

THIS IS A PREVIEW
  This first Linux version has only been tested under WSL (Ubuntu 24.04
  on Windows 11), not yet on a real Linux PC. Please report what works
  and what doesn't. Known so far:
    - Under WSL the display windows can't be resized (corners can't be
      grabbed, or dragging freezes them), and the front panel's switch
      clicks come late. Both may be WSL only.
    - No sound-player or MIDI output yet (see below).

QUICK START
  1. In a terminal, in this folder:   ./start.sh
  2. At the MON> prompt, boot CP/M:
         MON> GO F800
         >BO
     You land at the CP/M A> prompt.
  3. Try: DIR, then run a program (e.g. SEDIT, MBASIC on other drives).
  4. To leave: press Ctrl-\\ for the MON> prompt, then type QUIT.
     ./stop.sh closes everything from another terminal.

WHAT IT NEEDS
  A 64-bit x86 Linux with glibc 2.39 or later (Ubuntu 24.04 or newer).
  cpmemu itself needs nothing else. The display windows need a desktop
  (X11 or Wayland); the front panel also needs OpenGL (libopengl0, part of
  any desktop install). SDL3 comes in this folder (libSDL3.so.0).
  A USB serial adapter needs you in the "dialout" group:
         sudo usermod -aG dialout $USER     (then log in again)

CHANGING THE MACHINE
  Run ./profile-editor. It opens in your web browser (on this PC only)
  and edits the profiles in profiles/: fit or remove cards, set their ports
  and connections, and check that cpmemu will start before you save.
  Then run  ./cpmemu --profile NAME. See docs/GUIDE.md section 4.

FRONT PANEL
  frontpanel-display draws a working IMSAI 8080, Altair 8800 or Cromemco
  Z-1 front panel: lights that follow the bus, and switches that run the
  machine (RUN/STOP, EXAMINE, DEPOSIT, SINGLE STEP, RESET, POWER). Every
  profile turns it on, and cpmemu opens the panel window itself:
         ./cpmemu --profile altair
  See docs/GUIDE.md section 7.

DEMOS
  ./GameNight.sh - the graphics showcase: cpmemu --profile GameNight.
                   cpmemu opens the Dazzler, SDI, Tek 4010 and D+7A windows
                   itself and closes them when it exits.
  ./Christmas.sh - 52 vintage Christmas cards on the SDI: cpmemu --profile
                   Christmas. The welcome text at MON> says what to type.

NOT IN THE LINUX VERSION YET
  The sound card's player (sound-player) and MIDI output (midi: in a
  profile). A profile that uses them still runs, without that sound.

COMPANION WINDOWS
  A profile can have cpmemu start its display windows (its _AUTOSTART
  settings; the profile editor's "Start <program> with cpmemu" switch).
  Their messages go to logs/ (MON> LOG shows them).
  ./cpmemu --profile NAME --show-companions lists them with the commands
  that start them by hand. See docs/GUIDE.md section 4.

WHAT'S HERE
  cpmemu .................. the emulator
  profile-editor .......... visual editor for the profiles (opens in a browser)
  dazzler-display ......... Cromemco Dazzler graphics window
  sdi-display ............. Cromemco SDI colour graphics window
  vio-display ............. IMSAI VIO text screen
  vdm-display ............. ProcTech VDM-1 text screen
  tek-display ............. Tektronix 4010 vector display
  d7a-player .............. Cromemco D+7A analog/audio
  frontpanel-display ...... graphical IMSAI / Altair / Z-1 front panel
  disk-display ............ disk activity: drives, heads, sectors read/written
  pxsconv ................. pictures to Cromemco SDI .PXS files (./pxsconv -h)
  libSDL3.so.0 ............ graphics/sound library the windows use
  CPMEMU.CNF .............. main configuration (see docs/GUIDE.md section 5)
  profiles/ ............... alternate configs: run  ./cpmemu --profile NAME
  disks/ .................. CP/M disk images + diskmap.json (drive letters)
  rom/ .................... boot ROM / monitor images
  panels/ ................. front panel artwork, layouts and sounds
  docs/ ................... full manual (start with GUIDE.md) + card references;
                            every .md also comes as .html - open docs/index.html
                            in a web browser for the lot
  LICENSES/ ............... licenses and credits for bundled components

DISKS
  Drives are served by the built-in disk core (FIF=internal in CPMEMU.CNF) -
  no separate disk server needed. See docs/GUIDE.md section 6.

CPMEMU is free of charge for non-commercial use. See LICENSES/.
"""


# ---- staging --------------------------------------------------------------

def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--no-tar", action="store_true", help="stage only")
    ap.add_argument("--build-dir", default="build-linux",
                    help="the CMake build folder (for libSDL3.so.0)")
    a = ap.parse_args()

    cfg = (REPO / "cpmemu/src/config.h").read_text(encoding="utf-8", errors="replace")
    m = re.search(r'^\s*#define\s+CPMEMU_VERSION\s+"([^"]+)"', cfg, re.M)
    if not m:
        raise SystemExit("CPMEMU_VERSION not found in cpmemu/src/config.h")
    ver = m.group(1)
    changelog = REPO / "packaging/CHANGELOG.md"
    if not re.search(r"^##\s+" + re.escape(ver) + r"\b",
                     changelog.read_text(encoding="utf-8"), re.M):
        raise SystemExit(f"packaging/CHANGELOG.md has no '## {ver}' section - add one first")

    man = (PKG / "manifest.psd1").read_text(encoding="utf-8")
    product = value(man, "Product")
    name = f"{product}-{ver}-{ARCH}"
    dist = REPO / "dist"
    stage = dist / name
    print(f"CPMEMU packager (Linux)\n  repo    : {REPO}\n  package : {name}\n")

    # Files: drop .exe, swap SDL3.dll for libSDL3.so.0, skip Windows-only.
    sdl_dir = (REPO / a.build_dir / "_deps/sdl3-build").resolve()
    files = []
    for src, dst in pairs(psd1_block(man, "Files")):
        if src in SKIP:
            continue
        if src == SDL_DLL:
            files.append((sdl_dir / "libSDL3.so.0", "libSDL3.so.0"))
            continue
        if src.endswith(".exe"):
            src, dst = src[:-4], dst[:-4]
        files.append((REPO / src, dst))
    dirs = [(REPO / s, d) for s, d in pairs(psd1_block(man, "Dirs"))]
    rom_from, roms = names(man, "Roms")
    prof_from, profs = names(man, "Profiles")
    cart_from, carts = names(man, "Carts")
    tape_from, tapes = names(man, "Tapes")
    doc_from, docs = names(man, "Docs")
    pm_from, pms = names(man, "ProgramManuals")
    disks_from = REPO / value(psd1_block(man, "Disks"), "From")
    extra_docs = REPO / value(man, "ExtraDocsFrom")
    lic_from = REPO / value(man, "LicensesFrom")

    want = [s for s, _ in files] + [s for s, _ in dirs]
    want += [REPO / rom_from / n for n in roms] + [REPO / prof_from / n for n in profs]
    want += [REPO / cart_from / n for n in carts] + [REPO / doc_from / n for n in docs]
    want += [REPO / tape_from / n for n in tapes]
    want += [REPO / pm_from / n for n in pms]
    want += [disks_from / "FIF/diskmap.json", REPO / "packaging/md2html.py"]
    missing = [str(p.relative_to(REPO)) if p.is_relative_to(REPO) else str(p)
               for p in want if not p.exists()]
    try:
        import markdown_it, mdit_py_plugins  # noqa: F401
    except ImportError:
        missing.append("python3 markdown-it-py + mdit-py-plugins "
                       "(sudo apt install python3-markdown-it python3-mdit-py-plugins)")
    if missing:
        print("ABORT - missing sources (build them first: cmake --build build-linux):")
        for p in missing:
            print(f"  - {p}")
        return 1

    # Clean the stage (emptied, not removed, as make-dist.ps1 does).
    stage.mkdir(parents=True, exist_ok=True)
    for e in stage.iterdir():
        shutil.rmtree(e) if e.is_dir() and not e.is_symlink() else e.unlink()

    def put(src: pathlib.Path, dst: str):
        d = stage / dst
        d.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, d)          # follows symlinks (libSDL3.so.0)

    print("Staging files...")
    for s, d in files:
        put(s, d)
    for s, d in dirs:
        shutil.copytree(s, stage / d)
    for n in roms:
        put(REPO / rom_from / n, f"rom/{n}")
    print("Staging profiles...")
    for n in profs:
        put(REPO / prof_from / n, f"profiles/{n}")
    print(f"Staging disks from {disks_from.relative_to(REPO)} ...")
    shutil.copytree(disks_from, stage / "disks", symlinks=False)
    for n in carts:
        shutil.copytree(REPO / cart_from / n, stage / "carts" / n)
    for n in tapes:
        put(REPO / tape_from / n, f"tapes/{n}")
    print("Staging docs...")
    for n in docs:
        put(REPO / doc_from / n, f"docs/{n}")
    for n in pms:
        put(REPO / pm_from / n, f"docs/{n}")
    if extra_docs.is_dir():
        for f in extra_docs.rglob("*"):
            if f.is_file():
                put(f, f"docs/{f.relative_to(extra_docs)}")
    for f in sorted(lic_from.iterdir()):
        if f.is_file():
            put(f, f"LICENSES/{f.name}")

    print("Generating launchers + metadata...")
    for fn, body in (("start.sh", START_SH), ("stop.sh", STOP_SH),
                     ("GameNight.sh", GAMENIGHT_SH), ("Christmas.sh", CHRISTMAS_SH)):
        (stage / fn).write_text(body, encoding="ascii", newline="\n")
    (stage / "README.txt").write_text(README.format(ver=ver, arch=ARCH),
                                      encoding="ascii", newline="\n")
    (stage / "VERSION").write_text(ver + "\n", encoding="ascii", newline="\n")
    shutil.copy2(changelog, stage / "CHANGELOG.md")

    print("Generating HTML docs...")
    md = [stage / "docs" / n for n in docs + pms if n.endswith(".md")]
    md.append(stage / "CHANGELOG.md")
    r = subprocess.run([sys.executable, str(PKG / "md2html.py"), "--beside", "--index"]
                       + [str(p) for p in md])
    if r.returncode != 0:
        raise SystemExit(f"md2html.py failed (exit {r.returncode})")

    # Programs and launchers executable; everything else plain files.
    progs = {d for _, d in files if "." not in d} | {"start.sh", "stop.sh", "GameNight.sh", "Christmas.sh"}
    for p in progs:
        f = stage / p
        f.chmod(f.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

    count = sum(1 for f in stage.rglob("*") if f.is_file())
    size = sum(f.stat().st_size for f in stage.rglob("*") if f.is_file())
    print(f"\nStaged {count} files, {size / 2**20:.1f} MB -> {stage}")

    if not a.no_tar:
        out = dist / f"{name}.tar.gz"
        print(f"Packing -> {out} ...")
        with tarfile.open(out, "w:gz") as t:
            t.add(stage, arcname=name)
        print(f"Wrote {out} ({out.stat().st_size / 2**20:.1f} MB)")
    print("\nDone.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
