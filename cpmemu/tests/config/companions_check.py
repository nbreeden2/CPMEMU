"""companions_check.py - cpmemu --show-companions for every shipped profile.

Runs "cpmemu --show-companions <profile>" on each profiles\\*.cnf (the
*.disks*.cnf include fragments are skipped) and compares the output with
the stored baseline, companions_expected.txt (COMPANIONS.md section 12).
A change to which companions a profile has, or to their command lines,
shows up as a diff here.

    python tests\\config\\companions_check.py           check (build.bat runs this)
    python tests\\config\\companions_check.py --write   regenerate the baseline

Exit 0 = matches (or written); 1 = differs. Dev-only tool, not shipped.
"""
import difflib
import glob
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))        # cpmemu\
EXE = os.path.join(ROOT, "build", "cpmemu.exe")
PROFILES = os.path.join(ROOT, "profiles")
BASELINE = os.path.join(HERE, "companions_expected.txt")


def current():
    out = []
    for path in sorted(glob.glob(os.path.join(PROFILES, "*.cnf")),
                       key=lambda p: os.path.basename(p).lower()):
        name = os.path.basename(path)
        if ".disks" in name.lower():
            continue
        p = subprocess.run([EXE, "--show-companions", path], capture_output=True)
        text = p.stdout.decode("latin-1").replace("\r\n", "\n")
        # Absolute paths (a SOUND_CART outside the exe folder) vary by machine.
        text = text.replace(ROOT + os.sep, "<cpmemu>" + os.sep)
        out.append(f"== {name} (exit {p.returncode})\n{text}")
    return "".join(out)


def main():
    have = current()
    if "--write" in sys.argv[1:]:
        with open(BASELINE, "w", encoding="ascii", newline="\n") as f:
            f.write(have)
        print(f"companions: wrote {BASELINE}")
        return 0
    try:
        with open(BASELINE, encoding="ascii") as f:
            want = f.read()
    except FileNotFoundError:
        print("companions: no baseline; run with --write")
        return 1
    if have == want:
        print("companions: every profile matches the baseline")
        return 0
    print("companions: --show-companions output changed:")
    sys.stdout.writelines(difflib.unified_diff(
        want.splitlines(True), have.splitlines(True),
        "companions_expected.txt", "now"))
    print("If the change is intended: python tests\\config\\companions_check.py --write")
    return 1


if __name__ == "__main__":
    sys.exit(main())
