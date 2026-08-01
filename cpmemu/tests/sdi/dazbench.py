#!/usr/bin/env python3
"""Bare-metal DAZZLER socket-traffic benchmark guest (_bench_work).

The counterpart to sdibench.py. The DAZZLER card pushes a fixed 2054-byte
state+frame packet every ~33 ms unconditionally, so the expected result is a
flat line across every workload -- which is itself the finding: it never
dedups, and a completely static screen costs exactly as much as a fully
animated one.

Phases, each ~5 s, marked on the wire by framebuffer byte 0 (relay.py
records it as the phase marker). Byte 0 is the top-left pixel pair in
64x64 colour mode, so parking a phase number there is visible but harmless.

  1 STATIC      draw one frame, then idle.
  2 SPARSE      8 bytes changed per frame.
  3 FULL-CHURN  rewrite all 2048 bytes per frame.

    python dazbench.py dazbench.hex

Run via ROM= + AUTOSTART=0100 (see _bench_work/profiles/dazbench.cnf).
Timing assumes CPU_SPEED = 4 (MHz).
"""

import argparse

ORG = 0x0100

out = bytearray()
labels, fixups = {}, []


def emit(*bs):
    for b in bs:
        out.append(b & 0xFF)


def lo(v):
    return v & 0xFF


def hi(v):
    return (v >> 8) & 0xFF


def label(n):
    if n in labels:
        raise SystemExit(f"duplicate label {n!r}")
    labels[n] = ORG + len(out)


def ref(n):
    fixups.append((len(out), n))
    emit(0, 0)


def MVI_A(v): emit(0x3E, v)
def MVI_B(v): emit(0x06, v)
def MVI_C(v): emit(0x0E, v)
def LXI_H(v): emit(0x21, lo(v), hi(v))
def LXI_B(v): emit(0x01, lo(v), hi(v))
def LXI_SP(v): emit(0x31, lo(v), hi(v))
def OUT(p): emit(0xD3, p)
def STA(v): emit(0x32, lo(v), hi(v))
def LDA(v): emit(0x3A, lo(v), hi(v))
def MOV_M_A(): emit(0x77)
def MOV_A_H(): emit(0x7C)
def MOV_D_H(): emit(0x54)
def MOV_E_L(): emit(0x5D)
def INX_D(): emit(0x13)
def INX_H(): emit(0x23)
def DCX_H(): emit(0x2B)
def ORA_L(): emit(0xB5)
def DCR_A(): emit(0x3D)
def DCR_B(): emit(0x05)
def DCR_C(): emit(0x0D)
def ADI(v): emit(0xC6, v)
def LDIR(): emit(0xED, 0xB0)
def RET(): emit(0xC9)
def JMP(n): emit(0xC3); ref(n)
def JNZ(n): emit(0xC2); ref(n)
def CALL(n): emit(0xCD); ref(n)


FB = 0x2000                 # framebuffer base; OUT 0Eh takes base >> 9
FB_N = 2048
STACK = 0x1F00
MODE = 0x30                 # 64x64 colour: the full 2K layout

CNT = 0x1010
VAL = 0x1011

ITER_33MS = 5280            # ~33 ms at 4 MHz (~25 T-states per iteration)
FRAMES_5S = 152


def mark(phase):
    """Phase marker: framebuffer byte 0."""
    MVI_A(phase)
    emit(0x32, lo(FB), hi(FB))          # STA FB


def build():
    LXI_SP(STACK)
    MVI_A(MODE)
    OUT(0x0F)
    MVI_A(0x80 | (FB >> 9))             # enable + framebuffer base
    OUT(0x0E)
    MVI_A(0x00)
    STA(VAL)

    # ---- phase 1: STATIC -------------------------------------------------
    MVI_A(0x12)
    CALL("fill_a")
    mark(1)
    MVI_B(FRAMES_5S)
    CALL("frame_delay")

    # ---- phase 2: SPARSE -------------------------------------------------
    mark(2)
    MVI_A(150)
    STA(CNT)
    label("p2")
    LDA(VAL); ADI(1); STA(VAL)
    CALL("sparse")
    MVI_B(1); CALL("frame_delay")
    LDA(CNT); DCR_A(); STA(CNT); JNZ("p2")

    # ---- phase 3: FULL-CHURN ---------------------------------------------
    mark(3)
    MVI_A(150)
    STA(CNT)
    label("p3")
    LDA(VAL); ADI(1); STA(VAL)
    CALL("fill_a")
    MVI_B(1); CALL("frame_delay")
    LDA(CNT); DCR_A(); STA(CNT); JNZ("p3")

    label("done")
    JMP("done")

    # ------------------------------------------------------- subroutines --
    # Fill bytes 1..2047 -- byte 0 is the phase marker and must survive.
    #
    # The card samples the framebuffer asynchronously at ~30 Hz, so a fill
    # that clobbered byte 0 and restored it afterwards would race: any tick
    # landing in between captures the rolling churn value as the marker and
    # shatters the log into hundreds of bogus phases. Leaving one byte of
    # 2048 untouched costs nothing and makes the marker unraceable.
    label("fill_a")
    LXI_H(FB + 1); MOV_M_A()
    MOV_D_H(); MOV_E_L(); INX_D()
    LXI_B(FB_N - 2); LDIR()
    RET()

    # 8 bytes at each of two spots, value in A.
    label("sparse")
    LXI_H(FB + 0x40); CALL("store8")
    LXI_H(FB + 0x300); CALL("store8")
    RET()

    label("store8")
    MVI_C(8)
    label("s8")
    MOV_M_A(); INX_H(); DCR_C(); JNZ("s8")
    RET()

    label("delay_hl")
    label("dly")
    DCX_H(); MOV_A_H(); ORA_L(); JNZ("dly")
    RET()

    label("frame_delay")
    label("fd")
    LXI_H(ITER_33MS); CALL("delay_hl")
    DCR_B(); JNZ("fd")
    RET()


def ihex(data, org):
    lines = []
    for i in range(0, len(data), 16):
        c = data[i:i + 16]
        a = org + i
        rec = [len(c), hi(a), lo(a), 0] + list(c)
        lines.append(":" + "".join(f"{x:02X}" for x in rec) +
                     f"{(-sum(rec)) & 0xFF:02X}")
    lines.append(":00000001FF")
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("hexpath", nargs="?", default="dazbench.hex")
    args = ap.parse_args()

    build()
    for pos, tag in fixups:
        if tag not in labels:
            raise SystemExit(f"unresolved label {tag!r}")
        t = labels[tag]
        out[pos] = lo(t)
        out[pos + 1] = hi(t)

    if ORG + len(out) > STACK:
        raise SystemExit(f"program overruns the stack at {STACK:04X}")

    with open(args.hexpath, "w") as f:
        f.write(ihex(out, ORG))
    print(f"emitted {len(out)} bytes -> {args.hexpath} "
          f"(ORG {ORG:04X}, ends {ORG + len(out):04X})")


if __name__ == "__main__":
    main()
