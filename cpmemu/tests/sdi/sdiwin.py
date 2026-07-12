#!/usr/bin/env python3
"""Bare-metal Z80 window-mode demo for the SDI S8 bring-up.

Window mode / page interleaving (manual 2.7): two 48K pages, and page
0's Control Area picks per-segment which page shows. Emulated as the SDI
owning two Two-Port pages: OUT 83h TP bit (D0) captures CPU writes to
0x4000-0xFFFF into the page selected by PI (D1); IN (D2) composites.

This writes page 0 = solid red, page 1 = solid green, and sets page 0's
control area so a horizontal middle band (rows 80..159) windows through
to page 1. Result: a green band across a red screen - page 1 showing
through page 0. No Cromemco banking needed (the program lives in low
memory; the SDI owns the pages).

No CP/M: Intel HEX at ORG 0100h via ROM= + AUTOSTART. 48K nybble
layout: base 0x4000, control area 0x4000-0x42FF, image 0x4300-0xFFFF.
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

PAL = [(0,0,0)]*16
PAL[2] = (15, 0, 0)     # red   - page 0
PAL[4] = (0, 15, 0)     # green - page 1

def fill(dst, n, val):
    LXI_H(dst); MVI_A(val); MOV_M_A()
    MOV_D_H(); MOV_E_L(); INX_D()
    LXI_B(n - 1); LDIR()

# ============ program ============
# --- page 0: TP capture on, PI = 0 ---
MVI_A(0x01); OUT(0x83)
fill(0x4000, 0x300, 0x00)       # control area default -> page 0
# Middle band rows 80..159 of each control column -> 0xFF (window to pg1)
fill(0x4050, 80, 0xFF)          # control col 0
fill(0x4150, 80, 0xFF)          # control col 1
fill(0x4250, 80, 0xFF)          # control col 2
fill(0x4300, 0xBD00, 0x22)      # page 0 image = red

# --- page 1: TP capture on, PI = 1 ---
MVI_A(0x03); OUT(0x83)
fill(0x4300, 0xBD00, 0x44)      # page 1 image = green

# Colour Map.
for i, (r, g, b) in enumerate(PAL):
    MVI_A((r << 4) | i); OUT(0x80)
    MVI_A((b << 4) | g); OUT(0x81)

# 48K nybble mode + screen on.
MVI_A(0xC0); OUT(0x82)
# Window mode: TP still on + IN set.
MVI_A(0x05); OUT(0x83)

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
hexpath = sys.argv[1] if len(sys.argv) > 1 else "sdiwin.hex"
with open(hexpath, "w") as f:
    f.write(ihex(out, ORG))
print(f"emitted {len(out)} bytes -> {hexpath} (ORG {ORG:04X}, ends {ORG+len(out):04X})")
