#!/usr/bin/env python3
"""Bare-metal Z80 high-resolution demo for the SDI S5 bring-up.

Bit-mapped 48K mode (OUT 82h=C4h): 754x482, 1 bit per pixel, 2 colours
(Colour Map slot 0 = background, slot 15 = foreground). Each byte is a
4-wide x 2-tall block of sub-pixels (manual "Byte/Pixel Correspondence":
top row bits 0,1,4,5; bottom row bits 2,3,6,7).

Filling every image byte with 0x99 (= 1001 1001) lights sub-pixels in a
perfect checkerboard:  bit0,bit4 -> top W B W B ; bit3,bit7 -> bottom
B W B W . So the screen is a fine white/blue checkerboard at full bit
resolution - and if the bit ordering were wrong it would show stripes
instead, so the picture is self-checking.

No CP/M: emits an Intel HEX loaded at ORG 0100h via ROM= + AUTOSTART.
48K layout: base 0x4000, 768-byte control area, image 0x4300-0xFFFF.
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

# Two-colour palette for bit mode: slot 0 = background, slot 15 = fg.
# (The other slots are irrelevant in bit mode.)
PAL = [(0, 0, 7)] + [(0, 0, 0)] * 14 + [(15, 15, 15)]   # 0=blue, 15=white

def fill(dst, n, val):
    LXI_H(dst); MVI_A(val); MOV_M_A()
    MOV_D_H(); MOV_E_L(); INX_D()
    LXI_B(n - 1); LDIR()

# ============ program ============
# Control area (0x4000-0x42FF) = all 1s so every segment is high-res
# (period-correct; our display treats F=1 as whole-screen bit-mapped
# and ignores the control area until dual-resolution, S7).
fill(0x4000, 0x300, 0xFF)

# Image area (0x4300-0xFFFF) = 0x99 -> sub-pixel checkerboard.
fill(0x4300, 0xBD00, 0x99)

# Colour Map.
for i, (r, g, b) in enumerate(PAL):
    MVI_A((r << 4) | i); OUT(0x80)
    MVI_A((b << 4) | g); OUT(0x81)

# 48K bit-mapped mode + screen on (E S F). ctrl2 = 0.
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
hexpath = sys.argv[1] if len(sys.argv) > 1 else "sdihires.hex"
with open(hexpath, "w") as f:
    f.write(ihex(out, ORG))
print(f"emitted {len(out)} bytes -> {hexpath} (ORG {ORG:04X}, ends {ORG+len(out):04X})")
