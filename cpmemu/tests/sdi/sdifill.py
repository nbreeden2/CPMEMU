#!/usr/bin/env python3
"""Bare-metal Z80 auto-fill demo for the SDI S6 bring-up.

Shows Auto-Fill mode (port 83h AF bit): with AF on, a 0 nybble means
"copy the colour of the pixel to the left", so a solid colour region is
drawn from just its left edge (SDI manual 2.8). This program clears the
48K image to zeros, then writes ONE column per bar - 15 thin colour
markers - and lets the hardware fill 15 solid bars from them. Same
picture as sdibars.py, a fraction of the writes.

No CP/M: emits an Intel HEX loaded at ORG 0100h via ROM= + AUTOSTART.
48K nybble layout: base 0x4000, image 0x4300-0xFFFF, column-major
(addr = 0x4000 + (col<<8) + row), image cols 0x43..0xFF.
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

# 16-slot Colour Map. Slot 0 is the auto-fill sentinel (never painted);
# slots 1-15 are a 15-colour hue sweep - one bar each.
PAL = [
    (0,  0,  0),    # 0  (copy-left sentinel)
    (15, 0,  0),    # 1  red
    (15, 7,  0),    # 2  orange
    (15, 15, 0),    # 3  yellow
    (7,  15, 0),    # 4  lime
    (0,  15, 0),    # 5  green
    (0,  15, 7),    # 6  sea green
    (0,  15, 15),   # 7  cyan
    (0,  7,  15),   # 8  sky blue
    (0,  0,  15),   # 9  blue
    (7,  0,  15),   # 10 violet
    (15, 0,  15),   # 11 magenta
    (15, 0,  7),    # 12 rose
    (7,  7,  7),    # 13 grey
    (11, 11, 11),   # 14 light grey
    (15, 15, 15),   # 15 white
]

# ============ program ============
# 1. Clear the 48K window to zeros (every pixel = "copy left").
LXI_H(0x4000)
MVI_A(0x00)
MOV_M_A()
MOV_D_H(); MOV_E_L(); INX_D()
LXI_B(0xBFFF)                       # 0xC000 - 1
LDIR()

# 2. Colour Map.
for i, (r, g, b) in enumerate(PAL):
    MVI_A((r << 4) | i); OUT(0x80)
    MVI_A((b << 4) | g); OUT(0x81)

# 3. 48K nybble mode + screen on, and Auto-Fill on (83h D3).
MVI_A(0xC0); OUT(0x82)
MVI_A(0x08); OUT(0x83)              # AF = 1

# 4. Write one column marker per bar. 15 bars over 189 columns
#    (9 of 13 + 6 of 12). Each marker is a full 256-byte column of the
#    bar's doubled-nybble colour code; auto-fill spreads it rightwards.
WIDTHS = [13] * 9 + [12] * 6        # sums to 189 columns
assert sum(WIDTHS) == 189
col = 0x43
for b in range(15):
    code = ((b + 1) << 4) | (b + 1)
    addr = col << 8                 # 0x43xx .. (col is the high byte)
    LXI_H(addr)
    MVI_A(code)
    MOV_M_A()
    MOV_D_H(); MOV_E_L(); INX_D()
    LXI_B(255)                      # fill the 256-byte column
    LDIR()
    col += WIDTHS[b]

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
