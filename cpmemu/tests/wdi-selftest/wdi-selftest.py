#!/usr/bin/env python3
"""Tiny 8080 assembler for the WDI-II bring-up self-test (C8.3).

Bare-metal (no CP/M): writes a known pattern to hd0.hdd sector 0 via the
WDI's Z80-DMA + PIO write path, then a mem-to-mem DMA copy feeds sector 1
(so the disk file proves BOTH dma_read and dma_write host hooks). Emits an
Intel HEX loaded at ORG 0100h; cpmemu runs it via ROM= + AUTOSTART=0100.

Port map (E0-EF): E0 pio0a-data, E4 pio1a-data(bus/strobe), E5 pio1b-data
(dma_rdy trigger), E8 dma0 (Z80-DMA WR programming).
"""

ORG = 0x0100
out = bytearray()
labels = {}
fixups = []  # (pos_in_out, label)

def emit(*bs):
    for b in bs:
        out.append(b & 0xFF)

def lo(v): return v & 0xFF
def hi(v): return (v >> 8) & 0xFF

def label(name):
    labels[name] = ORG + len(out)

def jnz(name):
    emit(0xC2); fixups.append((len(out), name)); emit(0x00, 0x00)

# opcode helpers
def LXI_H(v): emit(0x21, lo(v), hi(v))
def LXI_D(v): emit(0x11, lo(v), hi(v))
def MVI_A(v): emit(0x3E, v)
def MVI_B(v): emit(0x06, v)
def MOV_M_A(): emit(0x77)
def MOV_A_B(): emit(0x78)
def MOV_A_D(): emit(0x7A)
def ORA_E(): emit(0xB3)
def XRA_A(): emit(0xAF)
def INX_H(): emit(0x23)
def INR_B(): emit(0x04)
def DCX_D(): emit(0x1B)
def OUT(p): emit(0xD3, p)
def STA(a): emit(0x32, lo(a), hi(a))
def HLT(): emit(0x76)

# ---- memory layout ----
BUF0 = 0x8000   # disk-write buffer for sector 0 (header + 512 data)
SRC  = 0x9000   # mem-to-mem source (header for sec1 + 512 data)
BUF1 = 0xA000   # mem-to-mem dest, then disk-written to sector 1
DONE = 0x7F00   # completion flag

def fill_buffer(base, sector, first):
    """header[sync,head,cyllo,cylhi,sector] + 512 data bytes = first,first+1,..."""
    # header: sync=0, head=0, cyllo=0, cylhi=0, sector=sector
    LXI_H(base)
    XRA_A()
    MOV_M_A(); INX_H()          # sync=0
    MOV_M_A(); INX_H()          # head=0
    MOV_M_A(); INX_H()          # cyllo=0
    MOV_M_A(); INX_H()          # cylhi=0
    MVI_A(sector); MOV_M_A(); INX_H()   # sector
    # 512 data bytes = first, first+1, ... (B=data, DE=count)
    LXI_D(512)
    MVI_B(first)
    fl = f"fill_{base:04x}"
    label(fl)
    MOV_A_B(); MOV_M_A(); INX_H()
    INR_B()
    DCX_D()
    MOV_A_D(); ORA_E()
    jnz(fl)

def dma_program_diskwrite(bufaddr):
    """Program Z80-DMA for a 517-byte (len=516) transfer from bufaddr."""
    MVI_A(0x62); OUT(0xE8)      # WR0: mode2(SEARCH) + len lo/hi follow
    MVI_A(0x04); OUT(0xE8)      # len lo  (516 = 0x0204)
    MVI_A(0x02); OUT(0xE8)      # len hi
    MVI_A(0x8D); OUT(0xE8)      # WR4: b_start lo/hi follow
    MVI_A(lo(bufaddr)); OUT(0xE8)
    MVI_A(hi(bufaddr)); OUT(0xE8)
    MVI_A(0xCF); OUT(0xE8)      # LOAD: b_addr_counter = b_start

def disk_write():
    """Set write_gate (bus2 + E0) then trigger (E5 dma_rdy)."""
    MVI_A(0x04); OUT(0xE4)      # bus_addr=2, no strobe
    MVI_A(0x01); OUT(0xE0)      # write_gate=1 (bus==2)
    MVI_A(0x04); OUT(0xE5)      # dma_rdy -> start_bus_request(wdi_dma_write)

def dma_mem_to_mem(src, dst, count_minus1):
    """WR0 mode3(TRANSFER) dest=A, port A=src, len; WR2 dev; WR4 port B=dst;
       FORCE READY; LOAD; ENABLE -> wdi_dma_mem_to_mem copies len+1 bytes."""
    # WR0: base 0x7F = mode3(0x03)|dest A(0x04)|a_start lo(0x08)|hi(0x10)|len lo(0x20)|len hi(0x40)
    MVI_A(0x7F); OUT(0xE8)
    MVI_A(lo(src)); OUT(0xE8)   # a_start lo
    MVI_A(hi(src)); OUT(0xE8)   # a_start hi
    MVI_A(lo(count_minus1)); OUT(0xE8)   # len lo
    MVI_A(hi(count_minus1)); OUT(0xE8)   # len hi
    # WR1: port A = MREQ (memory), no timing follow -> 0x04
    MVI_A(0x04); OUT(0xE8)
    # WR2: port B = MREQ (memory) -> base (data&0x07)==0, dev bit3=0 -> 0x00
    MVI_A(0x00); OUT(0xE8)
    # WR4: b_start lo/hi -> 0x8D
    MVI_A(0x8D); OUT(0xE8)
    MVI_A(lo(dst)); OUT(0xE8)
    MVI_A(hi(dst)); OUT(0xE8)
    # WR6 LOAD, then FORCE READY, then ENABLE. LOAD must precede FORCE READY
    # because LOAD (0xCF) resets force_ready=0; the mem-to-mem trigger in
    # ENABLE checks force_ready, so it has to be set last.
    MVI_A(0xCF); OUT(0xE8)      # LOAD (a/b_addr_counter = starts)
    MVI_A(0xB3); OUT(0xE8)      # force_ready=1
    MVI_A(0x87); OUT(0xE8)      # ENABLE -> triggers mem-to-mem

# ============ program ============
# Test 1: disk-write pattern (0,1,2,..) to sector 0
fill_buffer(BUF0, sector=0, first=0x00)
dma_program_diskwrite(BUF0)
disk_write()

# Test 2: build SRC (sector1 header + pattern 0x80,0x81,..), mem-to-mem to BUF1,
#         then disk-write BUF1 to sector 1. Proves dma_write via the file.
fill_buffer(SRC, sector=1, first=0x80)
dma_mem_to_mem(SRC, BUF1, 517 - 1)     # copy 517 bytes
dma_program_diskwrite(BUF1)
disk_write()

# done
MVI_A(0x21); STA(DONE)         # '!' completion marker
HLT()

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
        lines.append(":" + "".join(f"{b:02X}" for b in rec) + f"{chk:02X}")
    lines.append(":00000001FF")
    return "\n".join(lines) + "\n"

import sys
hexpath = sys.argv[1] if len(sys.argv) > 1 else "wditest.hex"
with open(hexpath, "w") as f:
    f.write(ihex(out, ORG))
print(f"emitted {len(out)} bytes -> {hexpath} (ORG {ORG:04X}, ends {ORG+len(out):04X})")
