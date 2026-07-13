#!/usr/bin/env python3
"""Bare-metal 48KTP coexistence proof for the SDI T4 bring-up.

The whole point of the 48KTP dual-port RAM board is that the SDI's 48K
frame buffer lives on the board, NOT in the CPU's own RAM - so under
CP/M the 0x4000-0xFFFF region stays available to CP/M + a user program
even while a full 48K picture is on screen.

This program proves that coexistence at the memory-routing level, no
CP/M image needed:

  1. bank in page 0 (OUT 40h,20h), fill 0x4000-0xFFFF (48K) with 0x11
  2. bank in page 1 (OUT 40h,40h), fill the same window with 0x33
  3. bank out (OUT 40h,01), fill 0x4000-0xFFFF with 0x99  <- "CP/M RAM"
  4. verify main memory 0x4000-0xFFFF is all 0x99 (vram writes never
     leaked into the CPU's RAM)
  5. bank in page 0, verify vram is still all 0x11 (the "CP/M RAM" fill
     never leaked into page 0's vram)
  6. bank in page 1, verify vram is still all 0x33

A result byte is written to 0x2000 (low 16K, always main memory, never
banked): 0xA5 = all checks passed, 0x5A = a check failed. The program
then loads a palette, enables 48K nybble display showing page 0, and
spins so the SDI keeps streaming the frame - a wire capture (or the
sdi-display window) sees the 0x11 page while main memory holds 0x99.

Intel HEX at ORG 0100h, run via ROM= + AUTOSTART=0100 (the sdi48ktp
profile). Verify the result with:  MON> EXAMINE 2000   -> 0xA5.
"""

ORG = 0x0100
out = bytearray()
labels, fixups = {}, []

def emit(*bs):
    for b in bs: out.append(b & 0xFF)
def lo(v): return v & 0xFF
def hi(v): return (v >> 8) & 0xFF
def label(n): labels[n] = ORG + len(out)

def MVI_A(v): emit(0x3E, v)
def MVI_C(v): emit(0x0E, v)
def OUT(p):   emit(0xD3, p)
def LXI_H(v): emit(0x21, lo(v), hi(v))
def LXI_B(v): emit(0x01, lo(v), hi(v))
def LDIR():   emit(0xED, 0xB0)
def STA(v):   emit(0x32, lo(v), hi(v))
def JMP(n):   emit(0xC3); fixups.append((len(out), n)); emit(0, 0)
def JNZ(n):   emit(0xC2); fixups.append((len(out), n)); emit(0, 0)

WIN = 0x4000
WIN_N = 0x10000 - WIN            # 0xC000 = 48K
RESULT = 0x2000                  # low 16K: always main memory

def fill_window(val):
    """Fill 0x4000-0xFFFF with val via LDIR (48K)."""
    LXI_H(WIN); MVI_A(val); emit(0x77)      # MOV M,A
    emit(0x54, 0x5D, 0x13)                   # MOV D,H / MOV E,L / INX D
    LXI_B(WIN_N - 1); LDIR()

def verify_window(expected, fail_lbl):
    """Compare 0x4000-0xFFFF against C; jump to fail_lbl on mismatch.
    Loops until HL wraps past 0xFFFF to 0x0000."""
    MVI_C(expected)
    LXI_H(WIN)
    label("v_" + fail_lbl + "_" + str(len(out)))  # unique loop head
    top = ORG + len(out)
    emit(0x7E)                # MOV A,M
    emit(0xB9)                # CMP C
    JNZ(fail_lbl)
    emit(0x23)                # INX H
    emit(0x7C)                # MOV A,H
    emit(0xB5)                # ORA L      -> Z when HL == 0x0000
    emit(0xC2); fixups.append((len(out), ("@abs", top))); emit(0, 0)  # JNZ top

# ============ program ============
# 1. page 0 <- 0x11
MVI_A(0x20); OUT(0x40); fill_window(0x11)
# 2. page 1 <- 0x33
MVI_A(0x40); OUT(0x40); fill_window(0x33)
# 3. bank out; main memory <- 0x99  ("CP/M RAM")
MVI_A(0x01); OUT(0x40); fill_window(0x99)
# 4. main memory must still be 0x99 (vram writes didn't leak)
verify_window(0x99, "fail")
# 5. page 0 must still be 0x11 (the main fill didn't leak into vram)
MVI_A(0x20); OUT(0x40); verify_window(0x11, "fail")
# 6. page 1 must still be 0x33
MVI_A(0x40); OUT(0x40); verify_window(0x33, "fail")
# all passed
MVI_A(0xA5); STA(RESULT)
JMP("show")
label("fail")
MVI_A(0x5A); STA(RESULT)
# show a frame either way: palette, 48K nybble on, page 0 displayed
label("show")
MVI_A(0x20); OUT(0x40)          # display something coherent: bank page 0 in
MVI_A(0x11); OUT(0x80); MVI_A(0x00); OUT(0x81)   # slot 1 = red
MVI_A(0xC0); OUT(0x82)          # E=1 S=1 F=0  (48K nybble on)
MVI_A(0x01); OUT(0x83)          # TP=1 PI=0 -> SDI scans 48KTP page 0
label("spin"); JMP("spin")

# resolve fixups
for pos, tag in fixups:
    if isinstance(tag, tuple) and tag[0] == "@abs":
        tgt = tag[1]
    else:
        tgt = labels[tag]
    out[pos] = lo(tgt); out[pos + 1] = hi(tgt)

def ihex(data, org):
    L = []
    for i in range(0, len(data), 16):
        c = data[i:i+16]; a = org + i
        rec = [len(c), hi(a), lo(a), 0] + list(c)
        L.append(":" + "".join(f"{x:02X}" for x in rec) + f"{(-sum(rec))&0xFF:02X}")
    L.append(":00000001FF")
    return "\n".join(L) + "\n"

import sys
hexpath = sys.argv[1] if len(sys.argv) > 1 else "sdi48ktp.hex"
with open(hexpath, "w") as f:
    f.write(ihex(out, ORG))
print(f"emitted {len(out)} bytes -> {hexpath} (ORG {ORG:04X}, ends {ORG+len(out):04X})")
