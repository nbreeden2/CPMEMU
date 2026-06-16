#!/bin/sh
# f2_run.sh - build + run the F2 differential harness (C core vs Python ref).
#
# Creates a deterministic .unpacked tree, dumps the Python reference golden,
# then builds and runs the C diff. Re-run after a new fifDirSrv drop (change
# WHEEL) to detect drift. LOCAL USE ONLY (see README.md).
set -e

WHEEL="${WHEEL:-D:/FIF/_wheel}"
TREE="f2_tree.unpacked"
GOLD="f2_golden.bin"

CORE="fif_geom.c fif_disk.c fif_image.c fif_directory.c fif_dirfs.c fif_diskmap.c"
gcc -std=c11 -Wall -Wextra -O2 -o f2_diff.exe $CORE f2_diff.c

run_one() {   # $1 = dsk|hdd
    kind="$1"
    echo "== [$kind] build deterministic test tree =="
    rm -rf "$TREE" "$GOLD"
    mkdir -p "$TREE/0" "$TREE/3"
    python - "$TREE" "$kind" <<'PY'
import sys, os
root, kind = sys.argv[1], sys.argv[2]
def wf(p, n):
    with open(p, "wb") as f:
        f.write(bytes(i & 0xFF for i in range(n)))
if kind == "dsk":
    wf(os.path.join(root, "$BOOT"),       2*26*128)   # 2 full boot tracks
wf(os.path.join(root, "0", "ALPHA.TXT"),  300)        # short last rec
wf(os.path.join(root, "0", "BIG.DAT"),  20480)        # multi-extent
wf(os.path.join(root, "0", "GAMMA.COM"), 1500)        # several blocks
wf(os.path.join(root, "3", "NOTES.TXT"),   50)        # user 3
print(f"tree built ({kind})")
PY
    echo "== [$kind] python golden (reference: $WHEEL) =="
    python f2_golden.py "$WHEEL" "$TREE" "$GOLD" "$kind"
    echo "== [$kind] C diff =="
    ./f2_diff.exe "$TREE" "$GOLD" "$kind"
    rc=$?
    rm -rf "$TREE" "$GOLD"
    return $rc
}

run_one dsk
run_one hdd
