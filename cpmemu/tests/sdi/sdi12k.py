#!/usr/bin/env python3
"""Bare-metal Z80 12K-mode demo for the SDI S5 bring-up.

Nybble-mapped 12K mode (OUT 82h=81h: E, 12K, nybble, base bit A=1 ->
0x4000). 184x121, 16 colours. The 12K buffer differs from 48K: columns
are 128 bytes (stride 0x80, not 0x100), 384-byte control area (3
columns, as 48K), image columns 3..94 (manual pp. 16-17). Draws 8 vertical colour bars to prove the geometry.

No CP/M: emits an Intel HEX loaded at ORG 0100h via ROM= + AUTOSTART.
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
    (0,0,0),(15,0,0),(15,7,0),(15,15,0),(7,15,0),(0,15,0),(0,15,7),
    (0,15,15),(0,7,15),(0,0,15),(7,0,15),(15,0,15),(15,0,7),(7,7,7),
    (11,11,11),(15,15,15),
]

BASE   = 0x4000
STRIDE = 0x80
COL0   = 3                      # first image column (384-byte ctrl area)
NROWS  = 128                    # bytes per column

def fill_col(col, code):
    addr = BASE + col * STRIDE
    LXI_H(addr); MVI_A(code); MOV_M_A()
    MOV_D_H(); MOV_E_L(); INX_D()
    LXI_B(NROWS - 1); LDIR()

# ============ program ============
# Colour Map.
for i, (r, g, b) in enumerate(PAL):
    MVI_A((r << 4) | i); OUT(0x80)
    MVI_A((b << 4) | g); OUT(0x81)

# 12K nybble mode, base 0x4000 (A=1), screen on.
MVI_A(0x81); OUT(0x82)
MVI_A(0x00); OUT(0x83)

# 8 vertical bars over 92 image columns (4 of 12 + 4 of 11 = 92).
WIDTHS = [12] * 4 + [11] * 4
assert sum(WIDTHS) == 92
col = COL0
for b in range(8):
    code = ((b + 1) << 4) | (b + 1)     # colours 1..8, doubled nybble
    for _ in range(WIDTHS[b]):
        fill_col(col, code)
        col += 1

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
hexpath = sys.argv[1] if len(sys.argv) > 1 else "sdi12k.hex"
with open(hexpath, "w") as f:
    f.write(ihex(out, ORG))
print(f"emitted {len(out)} bytes -> {hexpath} (ORG {ORG:04X}, ends {ORG+len(out):04X})")
