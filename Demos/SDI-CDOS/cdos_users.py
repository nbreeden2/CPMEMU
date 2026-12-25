"""The Cromemco CDOS SDI software for user areas 2-7 of hd-SDI.

    python cdos_users.py <hd-SDI.unpacked>

writes users 2-7 into that disk folder (clearing them first; users 0, 1
and 8-15 are left alone). Run build.bat first (CDOSX.COM, PIXLOAD.COM).
Demos/SDI-PXS/make_disks.py can import users() to put the same files
on the shipped disks.

The Cromemco programs are read from the CDOS disks in dist/Disks/CFDC:
  user 2  MATH, HIROTL, WEATHER + DEMO.QSB (FORTRAN SDI demos; no CDOSX)
  user 3  CMAPGEN, MCAL          (need CDOSX)
  user 4  SDI BASIC: BASIC, SDIBAS, SDIBASZ.MEM, SDILIB, examples
          (BASIC.COM patched so Backspace deletes: see patch_basic)
  user 5  PIXSAVE + our PIXLOAD stand-in (PIXLOAD.COM, PIXLOAD.MAC)
  user 6  CDOSX.COM + CDOSX.MAC (the CDOS system calls for CP/M)
  user 7  the graphics REL libraries, MAP1.REL, CNVFNT, DOCUMENT.DOC
Users 3-5 get a copy of CDOSX.COM too: CP/M only runs programs from
the user area you are in. DIGISIGN is left off: it reads the keyboard
from a Cromemco TU-ART (ports 00h/01h) and can't be stopped on an IMSAI.
"""
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(REPO, "cpmemu", "tests", "sdi"))
import pxs_check as pc                                       # noqa: E402

CFDC = os.path.join(REPO, "dist", "Disks", "CFDC")
DEMO = "sdi_demo_cdos258_8.dsk"
GRAPHICS = "sdi_graphics_cdos_8.dsk"
TOOLS = "sdi_tools_cdos_8.dsk"
USERS = range(2, 8)

# user: [(CDOS disk, file name), ...]
FROM_CDOS = {
    2: [(DEMO, "MATH.COM"), (DEMO, "HIROTL.COM"), (DEMO, "WEATHER.COM")],
    3: [(GRAPHICS, "CMAPGEN.COM"), (TOOLS, "MCAL.COM")],
    4: [(GRAPHICS, "BASIC.COM"), (GRAPHICS, "SDIBAS.COM"),
        (GRAPHICS, "SDIBASZ.MEM"), (GRAPHICS, "SDILIB"),
        (GRAPHICS, "COLOUR.ASC"), (GRAPHICS, "CT.ASC"),
        (GRAPHICS, "SDIDEMO.ASC")],
    5: [(GRAPHICS, "PIXSAVE.COM")],
    7: [(TOOLS, "CGRAF1.REL"), (TOOLS, "FGRAF1.REL"), (TOOLS, "GRAF2.REL"),
        (GRAPHICS, "MAP1.REL"), (TOOLS, "CNVFNT.COM"),
        (TOOLS, "DOCUMENT.DOC")],
}


def text(s):
    """CP/M text: CRLF lines, Ctrl-Z, whole records."""
    d = s.replace("\r\n", "\n").replace("\n", "\r\n").encode("ascii") + b"\x1a"
    return d + b"\x1a" * (-len(d) % 128)


CDOSX_NOTE = """Run CDOSX once first: it stays in memory (below the CCP) and gives
these Cromemco CDOS programs the CDOS system calls they use. CDOSX alone
says whether it is installed; CDOSX OFF removes it. CDOSX is also in
user 6, with its source.
"""

README = {
    2: """User 2: Cromemco's SDI demos (FORTRAN, the SDI Graphics Package).
  MATH  HIROTL  WEATHER       run them one by one, or all three with
  A:QSUB DEMO                 (DEMO.QSB, QP/M's SUBMIT)
They need no CDOSX. QSUB won't run while CDOSX is in memory (both
take over the warm boot): CDOSX OFF first if you installed it.
""",
    3: """User 3: Cromemco SDI tools (FORTRAN, the SDI Graphics Package).
  MCAL       the Colour Map calibration menu (Ctrl-C to leave)
  CMAPGEN    makes Colour Map files: CMAPGEN needs a file name
""" + CDOSX_NOTE,
    4: """User 4: Cromemco 16K Extended BASIC with the SDI graphics package.
  SDIBAS      loads the package, then BASIC.COM: the package is
              called with USR(316,...) (the BASIC/SDI manual)
  SDILIB      Structured BASIC procedures for the package
  COLOUR.ASC  CT.ASC  SDIDEMO.ASC  examples, in text: ENTER "name"
              in BASIC, then LIST or RUN
  BYE         back to CP/M
Editing a line: Backspace or DEL deletes a character, Ctrl-U deletes
the line. Cromemco's BASIC.COM used underscore (_) where Backspace is
now; this copy has one byte changed (0419h: 5Fh to 08h), so _ types
an underscore.
""" + CDOSX_NOTE,
    5: """User 5: saving and loading SDI pictures (.PXS).
  PIXSAVE NAME.PXS   saves 48KTP page 0 (Cromemco's PIXSAVE 1.02); it
                     then runs PIXLOAD /0RV to check the file and name it
  PIXLOAD NAME       loads a picture. This PIXLOAD is our CP/M stand-in
                     for Cromemco's (theirs needs a TU-ART timer); the
                     source is PIXLOAD.MAC. PIXLOAD /H for its options.
PXSHOW (user 0) shows pictures and slide shows.
""" + CDOSX_NOTE,
    6: """User 6: CDOSX, the Cromemco CDOS system calls for CP/M.
  CDOSX       install it (once; it stays until a cold boot), or say
              where it is
  CDOSX /T    trace the CDOS calls programs make as {nn}
  CDOSX /A    trace every system call
  CDOSX /D    trace disk and CDOS calls (0Dh up)
  CDOSX /N    tracing off
  CDOSX OFF   remove it
CDOSX.MAC is the source (Z80, M80). It is built on the PC by
Demos\\SDI-CDOS\\build.bat (two M80 builds and a relocation map).
""",
    7: """User 7: Cromemco's SDI graphics libraries and font converter.
  CGRAF1.REL  FGRAF1.REL  GRAF2.REL  MAP1.REL   the SDI Graphics
              Package for linking with Cromemco C / FORTRAN programs
  CNVFNT      converts a font file: CNVFNT needs a file name
  DOCUMENT.DOC  Cromemco's notes on these tools
""" + CDOSX_NOTE,
}


def patch_basic(data):
    """BASIC 5.70 edits its own input lines; its delete keys are DEL (7Fh)
    and the patch byte at 0419h (5Fh, underscore). Make that byte 08h so
    Backspace deletes too. 041Bh is line-kill (15h, Ctrl-U), 041Dh the
    erase string (08 20 08). File offset = address - 100h."""
    at = 0x0419 - 0x100
    if data[at:at + 7] != bytes.fromhex("5f041500082008"):
        raise SystemExit("BASIC.COM: edit-key bytes at 0419h not as expected")
    return data[:at] + b"\x08" + data[at + 1:]


def need(path):
    if not os.path.isfile(path):
        raise SystemExit(f"missing {path} (run build.bat first?)")
    return open(path, "rb").read()


def users():
    """{user: {name: bytes}} for users 2-7."""
    disks = {d: need(os.path.join(CFDC, d)) for d in (DEMO, GRAPHICS, TOOLS)}
    cdosx = need(os.path.join(HERE, "CDOSX.COM"))
    out = {u: {} for u in USERS}
    for u, files in FROM_CDOS.items():
        for d, n in files:
            out[u][n] = pc.read_file(disks[d], n)
    out[4]["BASIC.COM"] = patch_basic(out[4]["BASIC.COM"])
    out[2]["DEMO.QSB"] = text("MATH\nHIROTL\nWEATHER\n")   # QP/M's QSUB
    out[5]["PIXLOAD.COM"] = need(os.path.join(HERE, "PIXLOAD.COM"))
    out[5]["PIXLOAD.MAC"] = need(os.path.join(HERE, "PIXLOAD.MAC"))
    out[6]["CDOSX.COM"] = cdosx
    out[6]["CDOSX.MAC"] = need(os.path.join(HERE, "CDOSX.MAC"))
    for u in (3, 4, 5, 7):
        out[u]["CDOSX.COM"] = cdosx
    for u, s in README.items():
        out[u]["READ.ME"] = text(s)
    return out


def write(hd, files):
    for u in USERS:
        d = os.path.join(hd, str(u))
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(d)
        for n, data in files[u].items():
            open(os.path.join(d, n), "wb").write(data)


def main():
    if len(sys.argv) != 2 or not os.path.isdir(sys.argv[1]):
        raise SystemExit(__doc__)
    files = users()
    write(sys.argv[1], files)
    for u in USERS:
        k = sum((len(d) + 1023) // 1024 for d in files[u].values())
        print(f"user {u}: {len(files[u])} files, {k}K: {' '.join(sorted(files[u]))}")


if __name__ == "__main__":
    main()
