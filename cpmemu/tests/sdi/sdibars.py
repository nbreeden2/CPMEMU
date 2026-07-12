#!/usr/bin/env python3
"""Bare-metal Z80 colour-bar generator for the SDI S3 bring-up.

No CP/M: loads the 16-slot Colour Map, selects 48K nybble mode (OUT
82h=C0h), fills the image area with 16 vertical colour bars (one per
Colour Map slot), then spins so the CPU keeps running and the SDI card
keeps DMAing the buffer to sdi-display. Emits an Intel HEX loaded at
ORG 0100h; cpmemu runs it via ROM= + AUTOSTART=0100 (same pattern as
tests/wdi-selftest).

Frame-buffer layout (48K nybble, from the SDI manual): base 0x4000,
768-byte control area, image area 0x4300-0xFFFF laid out column-major
(addr = 0x4000 + (col<<8) + row). 189 image columns x 256 rows; each
byte = two horizontal pixels (a doubled nybble here so both share the
bar colour). The 16 bars are 13 of 12 columns + 3 of 11 columns (=189
columns) x 256 rows = 48384 bytes = the whole image area exactly.
"""

ORG = 0x0100
out = bytearray()
labels = {}
fixups = []   # (pos_in_out, label, kind) kind in {'jnz','jmp'}

def emit(*bs):
    for b in bs:
        out.append(b & 0xFF)

def lo(v): return v & 0xFF
def hi(v): return (v >> 8) & 0xFF

def label(name): labels[name] = ORG + len(out)

# opcode helpers (8080 + Z80 LDIR)
def MVI_A(v): emit(0x3E, v)
def OUT(p):   emit(0xD3, p)
def LXI_H(v): emit(0x21, lo(v), hi(v))
def LXI_B(v): emit(0x01, lo(v), hi(v))
def MOV_D_H(): emit(0x54)
def MOV_E_L(): emit(0x5D)
def INX_D():   emit(0x13)
def XCHG():    emit(0xEB)
def ADI(v):    emit(0xC6, v)
def CPI(v):    emit(0xFE, v)
def LDIR():    emit(0xED, 0xB0)
def JNZ(name): emit(0xC2); fixups.append((len(out), name)); emit(0, 0)
def JMP(name): emit(0xC3); fixups.append((len(out), name)); emit(0, 0)

# ---- 16-slot Colour Map (r,g,b nybbles, 0-15). One bar per slot: a
#      hue sweep for 0-12, then grey/white so all 16 are visible. ----
PAL = [
    (0,  0,  0),    # 0  black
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
# Load the Colour Map: 80h = RRRR CCCC (red + slot code), 81h = BBBB GGGG.
for i, (r, g, b) in enumerate(PAL):
    MVI_A((r << 4) | i); OUT(0x80)
    MVI_A((b << 4) | g); OUT(0x81)

# Select 48K nybble mode + screen on (E=1 S=1 F=0). ctrl2=0 (main-mem DMA).
MVI_A(0xC0); OUT(0x82)
MVI_A(0x00); OUT(0x83)

# 16 vertical bars, one per Colour Map slot, filling the 189-column
# image area (13 bars of 12 columns + 3 of 11 = 189). Each byte is a
# doubled nybble so both of its pixels share the bar colour.
WIDTHS = [12] * 13 + [11] * 3       # sums to 189 columns
assert sum(WIDTHS) == 189
LXI_H(0x4300)                       # start of image area
for i, w in enumerate(WIDTHS):
    MVI_A((i << 4) | i)             # doubled-nybble colour code for slot i
    emit(0x77)                      # MOV M,A  (store first byte)
    MOV_D_H(); MOV_E_L(); INX_D()   # de = hl + 1
    LXI_B(w * 256 - 1)
    LDIR()                          # fill w*256 bytes; de = next bar start
    XCHG()                          # hl = next bar start

label("spin")
JMP("spin")                 # keep the CPU running so frames keep flowing

# resolve fixups
for pos, name in fixups:
    tgt = labels[name]
    out[pos] = lo(tgt)
    out[pos + 1] = hi(tgt)

# ---- Intel HEX ----
def ihex(data, org):
    lines = []
    for i in range(0, len(data), 16):
        chunk = data[i:i+16]
        addr = org + i
        rec = [len(chunk), hi(addr), lo(addr), 0x00] + list(chunk)
        chk = (-sum(rec)) & 0xFF
        lines.append(":" + "".join(f"{x:02X}" for x in rec) + f"{chk:02X}")
    lines.append(":00000001FF")
    return "\n".join(lines) + "\n"

import sys
hexpath = sys.argv[1] if len(sys.argv) > 1 else "sdibars.hex"
with open(hexpath, "w") as f:
    f.write(ihex(out, ORG))
print(f"emitted {len(out)} bytes -> {hexpath} (ORG {ORG:04X}, ends {ORG+len(out):04X})")
