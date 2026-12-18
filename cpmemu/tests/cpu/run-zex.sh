#!/bin/sh
# run-zex.sh - the Z80 CPU regression test (ZEXDOC + ZEXALL) on Linux.
# Same as run-zex.bat: copies the built cpmemutk next to this folder's
# CPMEMU.CNF and runs zexall.tks (or zexdoc.tks with "doc").
#
#   sh cpmemu/tests/cpu/run-zex.sh [doc]

HERE=$(cd "$(dirname "$0")" && pwd)
TK="$HERE/../../build-tk/cpmemutk"
SCRIPT=zexall.tks
[ "$1" = "doc" ] && SCRIPT=zexdoc.tks

if [ ! -x "$TK" ]; then
    echo "[zex] ERROR: $TK not found - build it first (cmake --build)"
    exit 2
fi
cp -f "$TK" "$HERE/cpmemutk" || exit 2

echo "[zex] running $SCRIPT ..."
"$HERE/cpmemutk" --script "$HERE/$SCRIPT" --log "$HERE/zex.log" --report "$HERE/zex.xml" < /dev/null
RC=$?
if [ "$RC" = 0 ]; then
    echo "[zex] PASS"
else
    echo "[zex] FAIL (exit $RC) - see zex.log"
fi
exit $RC
