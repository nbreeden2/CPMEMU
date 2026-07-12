#!/usr/bin/env python3
"""Bare-metal Z80 auto-fill demo for the SDI S6 bring-up.

Shows Auto-Fill mode (port 83h AF bit): with AF on, a 0 nybble means
"copy the colour of the pixel to the left", so a solid region is drawn
from just its left edge (SDI manual 2.8).

This draws five NESTED FILLED RECTANGLES (a bullseye) using only their
vertical edges. Each box is drawn as two vertical lines - a left edge
in the box's colour and a right edge in the PARENT's colour (so the
fill returns to the surrounding colour past the box). Auto-fill spreads
each colour rightward to the next edge, and rows above/below a box
never see its edges so they keep the parent colour - giving the top and
bottom sides for free. If auto-fill were off you'd see only the thin
vertical edge lines, not filled boxes.

The 48K nybble buffer is column-major (addr = 0x4000 + (col<<8) + row),
so a vertical edge over a range of rows is a contiguous byte run - one
LDIR each. Image cols 0x43..0xFF, 189 columns, rows 0..240.

No CP/M: emits an Intel HEX loaded at ORG 0100h via ROM= + AUTOSTART.
"""

ORG = 0x0100
out = bytearray()
labels = {}
fixups = []

def emit(*bs):
    for b in bs:
        out.append(b & 0xFF)

def lo(v): return v & 0xFF
def hi(v): return (v >> 8) & 0xFF
def label(name): labels[name] = ORG + len(out)

def MVI_A(v): emit(0x3E, v)
def OUT(p):   emit(0xD3, p)
def LXI_H(v): emit(0x21, lo(v), hi(v))
def LXI_B(v): emit(0x01, lo(v), hi(v))
def MOV_M_A(): emit(0x77)
def MOV_D_H(): emit(0x54)
def MOV_E_L(): emit(0x5D)
def INX_D():   emit(0x13)
def LDIR():    emit(0xED, 0xB0)
def JMP(name): emit(0xC3); fixups.append((len(out), name)); emit(0, 0)

# 16-slot Colour Map. Code 1 = background (used to "close" a box back to
# the surround); codes 2-6 are the five box colours. Code 0 is the
# auto-fill sentinel (never a colour).
PAL = [
    (0,  0,  5),    # 0  (seed = background)
    (0,  0,  5),    # 1  background - dark blue
    (15, 0,  0),    # 2  box 0 - red
    (15, 15, 0),    # 3  box 1 - yellow
    (0,  15, 0),    # 4  box 2 - green
    (0,  15, 15),   # 5  box 3 - cyan
    (15, 15, 15),   # 6  box 4 - white (centre)
    (0,  0,  0), (0, 0, 0), (0, 0, 0), (0, 0, 0),   # 7-10 unused
    (0,  0,  0), (0, 0, 0), (0, 0, 0), (0, 0, 0), (0, 0, 0),  # 11-15
]

# Nested boxes in column/row units (each column = 2 horizontal pixels).
# (col_left, col_right, row_top, row_bottom, colour_code). Outer -> inner.
BOXES = [
    (10, 178, 20, 220, 2),   # red
    (25, 163, 42, 198, 3),   # yellow
    (40, 148, 64, 176, 4),   # green
    (55, 133, 86, 154, 5),   # cyan
    (70, 118, 100, 140, 6),  # white centre
]

def dbl(code): return (code << 4) | code

def fill_col_seg(col, top, bottom, code):
    """Fill the vertical run of column `col`, rows top..bottom, with the
    doubled colour code - one contiguous LDIR."""
    addr = ((0x43 + col) << 8) + top
    n = bottom - top + 1
    LXI_H(addr)
    MVI_A(dbl(code))
    MOV_M_A()
    if n > 1:
        MOV_D_H(); MOV_E_L(); INX_D()
        LXI_B(n - 1)
        LDIR()

# ============ program ============
# 1. Clear the 48K window to zeros.
LXI_H(0x4000)
MVI_A(0x00)
MOV_M_A()
MOV_D_H(); MOV_E_L(); INX_D()
LXI_B(0xBFFF)
LDIR()

# 2. Colour Map.
for i, (r, g, b) in enumerate(PAL):
    MVI_A((r << 4) | i); OUT(0x80)
    MVI_A((b << 4) | g); OUT(0x81)

# 3. 48K nybble mode + screen on, Auto-Fill on (83h D3).
MVI_A(0xC0); OUT(0x82)
MVI_A(0x08); OUT(0x83)

# 4. Background: seed the far-left column (x=0) with the background
#    colour for every row; zeros to its right copy it across.
fill_col_seg(0, 0, 240, 1)

# 5. Each box: left edge in its own colour, right edge (one column past)
#    in the parent's colour, over the box's rows only.
for i, (cl, cr, rt, rb, code) in enumerate(BOXES):
    parent = BOXES[i-1][4] if i > 0 else 1     # surround = background
    fill_col_seg(cl, rt, rb, code)             # left edge -> this colour
    fill_col_seg(cr + 1, rt, rb, parent)       # right edge -> parent colour

label("spin")
JMP("spin")

# resolve fixups
for pos, name in fixups:
    tgt = labels[name]
    out[pos] = lo(tgt); out[pos + 1] = hi(tgt)

def ihex(data, org):
    lines = []
    for i in range(0, len(data), 16):
        chunk = data[i:i+16]; addr = org + i
        rec = [len(chunk), hi(addr), lo(addr), 0x00] + list(chunk)
        chk = (-sum(rec)) & 0xFF
        lines.append(":" + "".join(f"{x:02X}" for x in rec) + f"{chk:02X}")
    lines.append(":00000001FF")
    return "\n".join(lines) + "\n"

import sys
hexpath = sys.argv[1] if len(sys.argv) > 1 else "sdifill.hex"
with open(hexpath, "w") as f:
    f.write(ihex(out, ORG))
print(f"emitted {len(out)} bytes -> {hexpath} (ORG {ORG:04X}, ends {ORG+len(out):04X})")
