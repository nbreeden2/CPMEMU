#!/usr/bin/env python3
"""Bare-metal SDI socket-traffic benchmark guest (_bench_work).

Emits an Intel HEX ROM that runs a fixed sequence of timed phases against
the SDI card, so the relay log can be segmented into comparable workloads.
Bare metal on purpose: no CP/M, no disk, no console, nothing else touching
the wire or stealing cycles.

Phases, each ~5 s, announced on the wire by a PALETTE write that sets
colour 15 to (r,g,b) = (n,n,n) -- relay.py records those three bytes as the
phase marker and analyze.py cuts the log there. Colour 15 is never used for
drawing, and the palette-animation phase deliberately leaves it alone.

  1 STATIC        one full frame, then idle. The dirty-gated floor.
  2 SPARSE        64 bytes over 4 pages per frame. Tetris-like churn.
  3 FULL-CHURN    rewrite all 48K per iteration. Dirty-path ceiling.
  4 FLIP-SIMILAR  (48KTP only) flip PI every frame; the two pages share a
                  background and differ by one small block -- i.e. what a
                  real double-buffered game actually puts on screen.
  6 FLIP-DIFFER   (48KTP only) same, but the pages are entirely different.
                  Bounds the flip path when no delta could ever help.
  5 PALETTE-ONLY  animate colours 0-14, framebuffer untouched. Cheap path.

Two builds from one source:
    python sdibench.py sdibench.hex            # SDI DMAs main memory
    python sdibench.py sdibench48.hex --48ktp  # card-owned pages + flip

Run via ROM= + AUTOSTART=0100 (see _bench_work/profiles/). Phase 4/6 are
emitted only in the --48ktp build; the main-memory build has no second page
to flip to.

Timing assumes CPU_SPEED = 4 (MHz); the delay loops are calibrated for it.
Exact phase length does not matter -- analyze.py derives every rate from the
relay's own timestamps -- but the phases must be long enough to average out,
hence ~5 s.
"""

import argparse

ORG = 0x0100

# ---------------------------------------------------------------- assembler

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


# 8080 subset (plus Z80 LDIR) -- same style as the sibling SDI test ROMs.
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
def XRI(v): emit(0xEE, v)
def LDIR(): emit(0xED, 0xB0)
def RET(): emit(0xC9)
def JMP(n): emit(0xC3); ref(n)
def JNZ(n): emit(0xC2); ref(n)
def CALL(n): emit(0xCD); ref(n)


# ------------------------------------------------------------------ layout

WIN = 0x4000
WIN_N = 0x10000 - WIN                 # 0xC000 = 48K
STACK = 0x3F00                        # below the window, above the program

# Scratch, all in the low 16K (never banked away under a 48KTP).
CNT = 0x2010                          # phase loop counter
VAL = 0x2011                          # rolling churn value
C2 = 0x2012                           # shadow of port 83h

# ~33 ms of inner delay-loop iterations at 4 MHz (~25 T-states each).
ITER_33MS = 5280
FRAMES_5S = 152                       # 152 * 33 ms ~= 5 s
CHURN_ITERS = 20                      # 48K LDIR ~ 0.26 s at 4 MHz -> ~5 s


def set_marker(phase):
    """Announce a phase boundary: colour 15 = (phase, phase, phase)."""
    MVI_A((phase << 4) | 0x0F)        # RRRR CCCC -> r=phase, slot=15
    OUT(0x80)
    MVI_A((phase << 4) | phase)       # BBBB GGGG -> b=phase, g=phase
    OUT(0x81)


def load_palette():
    """Colours 0-14 = a spread; 15 is reserved for the phase marker."""
    for s in range(15):
        MVI_A(((s & 0x0F) << 4) | s)
        OUT(0x80)
        MVI_A(((15 - s) << 4) | (s & 0x0F))
        OUT(0x81)


def bank(page):
    """48KTP bank select: page 0, page 1, or main memory."""
    MVI_A({0: 0x20, 1: 0x40}.get(page, 0x01))
    OUT(0x40)


def build(ktp):
    LXI_SP(STACK)
    if ktp:
        bank(0)                        # draw into page 0 to begin with
    load_palette()
    MVI_A(0x00)
    STA(VAL)

    MVI_A(0xC0)                        # E=1, S=1 (48K), F=0 (nybble)
    OUT(0x82)
    ctrl2 = 0x01 if ktp else 0x00      # TP=1 scans the 48KTP; TP=0 DMAs RAM
    MVI_A(ctrl2)
    STA(C2)
    OUT(0x83)

    # ---- phase 1: STATIC -------------------------------------------------
    set_marker(1)
    MVI_A(0x11)
    CALL("fill_a")
    MVI_B(FRAMES_5S)
    CALL("frame_delay")

    # ---- phase 2: SPARSE -------------------------------------------------
    set_marker(2)
    MVI_A(150)
    STA(CNT)
    label("p2")
    LDA(VAL); ADI(1); STA(VAL)
    CALL("sparse")
    MVI_B(1); CALL("frame_delay")
    LDA(CNT); DCR_A(); STA(CNT); JNZ("p2")

    # ---- phase 3: FULL-CHURN ---------------------------------------------
    set_marker(3)
    MVI_A(CHURN_ITERS)
    STA(CNT)
    label("p3")
    LDA(VAL); ADI(1); STA(VAL)
    CALL("fill_a")                     # no delay: churn as fast as the CPU can
    LDA(CNT); DCR_A(); STA(CNT); JNZ("p3")

    if ktp:
        # ---- phase 4: FLIP, realistic content ---------------------------
        # Shared background, one small differing block: what a real
        # double-buffered game flips between.
        bank(0); MVI_A(0x11); CALL("fill_a")
        LXI_H(0x5000); MVI_A(0x22); CALL("block1k")
        bank(1); MVI_A(0x11); CALL("fill_a")
        LXI_H(0x8000); MVI_A(0x22); CALL("block1k")
        set_marker(4)
        MVI_A(150); STA(CNT)
        label("p4")
        CALL("flip")
        MVI_B(1); CALL("frame_delay")
        LDA(CNT); DCR_A(); STA(CNT); JNZ("p4")

        # ---- phase 6: FLIP, wholly different pages -----------------------
        bank(0); MVI_A(0x11); CALL("fill_a")
        bank(1); MVI_A(0x77); CALL("fill_a")
        set_marker(6)
        MVI_A(150); STA(CNT)
        label("p6")
        CALL("flip")
        MVI_B(1); CALL("frame_delay")
        LDA(CNT); DCR_A(); STA(CNT); JNZ("p6")

    # ---- phase 5: PALETTE-ONLY -------------------------------------------
    set_marker(5)
    MVI_A(75)
    STA(CNT)
    label("p5")
    CALL("pal_a"); MVI_B(1); CALL("frame_delay")
    CALL("pal_b"); MVI_B(1); CALL("frame_delay")
    LDA(CNT); DCR_A(); STA(CNT); JNZ("p5")

    label("done")
    JMP("done")

    # ------------------------------------------------------- subroutines --
    # Fill the 48K window with A (classic MOV M,A + overlapping LDIR).
    label("fill_a")
    LXI_H(WIN); MOV_M_A()
    MOV_D_H(); MOV_E_L(); INX_D()
    LXI_B(WIN_N - 1); LDIR()
    RET()

    # Store A into 1K starting at HL (4 pages' worth of dirty). The value
    # is parked in D so the BC==0 test is free to clobber A.
    label("block1k")
    emit(0x57)                         # MOV D,A
    LXI_B(1024)
    label("b1k")
    emit(0x72)                         # MOV M,D
    INX_H()
    emit(0x0B)                         # DCX B
    emit(0x78)                         # MOV A,B
    emit(0xB1)                         # ORA C
    JNZ("b1k")
    RET()

    # Sparse churn: 16 bytes at each of 4 scattered pages, value in A.
    label("sparse")
    LXI_H(WIN + 0x0100); CALL("store16")
    LXI_H(WIN + 0x2500); CALL("store16")
    LXI_H(WIN + 0x6400); CALL("store16")
    LXI_H(WIN + 0x9A00); CALL("store16")
    RET()

    label("store16")
    MVI_C(16)
    label("s16")
    MOV_M_A(); INX_H(); DCR_C(); JNZ("s16")
    RET()

    # Toggle the PI bit -> the SDI displays the other page.
    label("flip")
    LDA(C2); XRI(0x02); STA(C2); OUT(0x83)
    RET()

    # Two palettes, alternated to animate colours 0-14 (never 15).
    for name, shift in (("pal_a", 0), ("pal_b", 7)):
        label(name)
        for s in range(15):
            v = (s + shift) & 0x0F
            MVI_A((v << 4) | s)
            OUT(0x80)
            MVI_A(((15 - v) << 4) | v)
            OUT(0x81)
        RET()

    # HL iterations of a ~25 T-state loop.
    label("delay_hl")
    label("dly")
    DCX_H(); MOV_A_H(); ORA_L(); JNZ("dly")
    RET()

    # B frames of ~33 ms. delay_hl only touches HL/A, so B survives.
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
    ap.add_argument("hexpath", nargs="?", default="sdibench.hex")
    ap.add_argument("--48ktp", dest="ktp", action="store_true",
                    help="card-owned dual-port pages; adds the flip phases")
    args = ap.parse_args()

    build(args.ktp)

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
          f"(ORG {ORG:04X}, ends {ORG + len(out):04X}, "
          f"{'48KTP' if args.ktp else 'main-memory'} build)")


if __name__ == "__main__":
    main()
