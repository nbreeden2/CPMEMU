#!/usr/bin/env python3
"""Bare-metal Z80 dual-resolution demo for the SDI S7 bring-up.

Dual resolution (manual 2.6): with the bit option on (F=1), the Control
Area picks per-segment whether each 8-column segment is high-res
(bit-mapped) or normal (nybble-mapped), so both coexist on one screen.

This splits the screen left/right: the left two-thirds is nybble-mapped
(four chunky 16-colour bars) and the right third is bit-mapped (a fine
white/blue checkerboard). The control area selects it: control columns
0-1 (segments 0-15 = image cols 3..127) are 0x00 = nybble; control
column 2 (segments 16-23 = cols 128..191) is 0xFF = hi-res. Segment k
is the byte columns with col/8 == k, so segment 0 is only the 5 picture
columns 3-7 (manual p. 33: 8 bytes each "except 1st").

Bit-48K mode (OUT 82h=C4h), 754x482 raster. No CP/M: Intel HEX at
ORG 0100h via ROM= + AUTOSTART. 48K layout: base 0x4000, image
0x4300-0xFFFF, column-major (addr = 0x4000 + col*0x100 + row).
"""

ORG = 0x0100
out = bytearray()
labels = {}
fixups = []

def emit(*bs):
    for b in bs: out.append(b & 0xFF)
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

PAL = [
    (0,0,7),(15,0,0),(15,15,0),(0,15,0),(0,15,15),(0,0,0),(0,0,0),(0,0,0),
    (0,0,0),(0,0,0),(0,0,0),(0,0,0),(0,0,0),(0,0,0),(0,0,0),(15,15,15),
]   # 0=blue(bit bg), 1=red 2=yellow 3=green 4=cyan (nybble bars), 15=white(bit fg)

def fill(dst, n, val):
    LXI_H(dst); MVI_A(val); MOV_M_A()
    MOV_D_H(); MOV_E_L(); INX_D()
    LXI_B(n - 1); LDIR()

# ============ program ============
# Control area: cols 0,1 (0x4000-0x41FF) = 0x00 -> nybble; col 2
# (0x4200-0x42FF) = 0xFF -> hi-res.
fill(0x4000, 0x200, 0x00)
fill(0x4200, 0x100, 0xFF)

# Left region = 4 nybble colour bars (cols 3..127, doubled nybble codes).
fill(0x4300, 0x1F00, 0x11)      # cols 3..33   red
fill(0x6200, 0x1F00, 0x22)      # cols 34..64  yellow
fill(0x8100, 0x1F00, 0x33)      # cols 65..95  green
fill(0xA000, 0x2000, 0x44)      # cols 96..127 cyan

# Right region = bit-mapped checkerboard (cols 128..191 = 0xC000-0xFFFF).
fill(0xC000, 0x4000, 0x99)

# Colour Map.
for i, (r, g, b) in enumerate(PAL):
    MVI_A((r << 4) | i); OUT(0x80)
    MVI_A((b << 4) | g); OUT(0x81)

# 48K bit-mapped mode + screen on. ctrl2 = 0.
MVI_A(0xC4); OUT(0x82)
MVI_A(0x00); OUT(0x83)

label("spin")
JMP("spin")

for pos, name in fixups:
    tgt = labels[name]; out[pos] = lo(tgt); out[pos + 1] = hi(tgt)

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
hexpath = sys.argv[1] if len(sys.argv) > 1 else "sdidual.hex"
with open(hexpath, "w") as f:
    f.write(ihex(out, ORG))
print(f"emitted {len(out)} bytes -> {hexpath} (ORG {ORG:04X}, ends {ORG+len(out):04X})")
