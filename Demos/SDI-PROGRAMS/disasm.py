#!/usr/bin/env python3
"""
General Z80 disassembler for CP/M .COM programs (Cromemco Dazzler / SDI).
Produces M80/L80-compatible assembly source with Zilog mnemonics.

Usage:  python disasm.py FILE.COM   ->  writes FILE.MAC beside it.

Fully automatic, and - unlike the hand-tuned disasm_z80.py (DOGFIGHT) /
disasm_spacewar.py (SPACEWAR) - it detects the common **self-relocation**
these Dazzler programs use: a loader at 0100H copies a block to some run
address with LDIR and jumps to it (e.g. DOODLE copies 0103H->0200H).  The
relocated body is disassembled at its RUNTIME address under .PHASE, kept
at its physical file position, so the listing reassembles to the same
bytes.

  * Recursive descent from 0100H finds the loader.
  * If a `LD HL,src / LD DE,dst / LD BC,len / LDIR ... JP dst` is found,
    the body [src,src+len) is traced in dst-space and emitted under
    `.PHASE dst`.
  * Everything reachable becomes code; the rest is DB data.  Every branch/
    pointer target is labelled (L#### code, M#### data); references above
    the image (RAM / system / hardware) go in an EQU block.

Computed jumps / jump tables aren't traced (they land in the DB dump with
a note).  Hand-curate from here for a specific program, as the DOGFIGHT /
SPACEWAR scripts did.
"""
import sys, os, re

if len(sys.argv) != 2:
    sys.exit("usage: python disasm.py FILE.COM")
path = sys.argv[1]
name = os.path.splitext(os.path.basename(path))[0]
with open(path, "rb") as f:
    raw = f.read()

BASE = 0x100
END = BASE + len(raw)

# Phase context: when disassembling a relocated body, PHASE=(dst,src,len)
# maps a runtime address to its physical file address.
PHASE = None
def to_file(a):
    if PHASE and PHASE[0] <= a < PHASE[0] + PHASE[2]:
        return PHASE[1] + (a - PHASE[0])
    return a
def byte(a):
    fa = to_file(a)
    return raw[fa - BASE] if BASE <= fa < END else 0
def word(a):  return byte(a) | (byte(a + 1) << 8)
def signed8(v): return v - 256 if v >= 128 else v
def fh8(v):   return ('0%02XH' if v >= 0xA0 else '%02XH') % v
def fh16(v):  return ('0%04XH' if v >= 0xA000 else '%04XH') % v

REGS8 = ['B', 'C', 'D', 'E', 'H', 'L', '(HL)', 'A']
CC = ['NZ', 'Z', 'NC', 'C', 'PO', 'PE', 'P', 'M']
ALU = ['ADD A,', 'ADC A,', 'SUB ', 'SBC A,', 'AND ', 'XOR ', 'OR ', 'CP ']
CB_OPS = {0: 'RLC', 1: 'RRC', 2: 'RL', 3: 'RR', 4: 'SLA', 5: 'SRA', 6: 'SLL', 7: 'SRL'}

def PH(v): return '__A%04X__' % v

def decode_cb(a):
    op = byte(a); r = REGS8[op & 7]; hi, mid = (op >> 6) & 3, (op >> 3) & 7
    if hi == 0: return '%s %s' % (CB_OPS[mid], r), 2, None
    return '%s %d,%s' % (['BIT', 'RES', 'SET'][hi - 1], mid, r), 2, None

def ix_mem(rn, a):
    d = signed8(byte(a)); return '(%s+%d)' % (rn, d) if d >= 0 else '(%s-%d)' % (rn, -d)

def decode_ixiy(a, pfx, rn):
    op = byte(a)
    if op == 0x21: return 'LD %s,%s' % (rn, PH(word(a + 1))), 4, ('addr', word(a + 1))
    if op == 0x22: return 'LD (%s),%s' % (PH(word(a + 1)), rn), 4, ('mem', word(a + 1))
    if op == 0x2A: return 'LD %s,(%s)' % (rn, PH(word(a + 1))), 4, ('mem', word(a + 1))
    for opc, mn in [(0x23, 'INC'), (0x2B, 'DEC')]:
        if op == opc: return '%s %s' % (mn, rn), 2, None
    for opc, r2 in [(0x09, 'BC'), (0x19, 'DE'), (0x29, rn), (0x39, 'SP')]:
        if op == opc: return 'ADD %s,%s' % (rn, r2), 2, None
    if op == 0xE1: return 'POP %s' % rn, 2, None
    if op == 0xE5: return 'PUSH %s' % rn, 2, None
    if op == 0xE9: return 'JP (%s)' % rn, 2, None
    if op == 0xF9: return 'LD SP,%s' % rn, 2, None
    if op == 0xE3: return 'EX (SP),%s' % rn, 2, None
    m = ix_mem(rn, a + 1)
    if op == 0x34: return 'INC %s' % m, 3, None
    if op == 0x35: return 'DEC %s' % m, 3, None
    if op == 0x36: return 'LD %s,%s' % (m, fh8(byte(a + 2))), 4, None
    ld_r = {0x46: 'B', 0x4E: 'C', 0x56: 'D', 0x5E: 'E', 0x66: 'H', 0x6E: 'L', 0x7E: 'A'}
    if op in ld_r: return 'LD %s,%s' % (ld_r[op], m), 3, None
    ld_m = {0x70: 'B', 0x71: 'C', 0x72: 'D', 0x73: 'E', 0x74: 'H', 0x75: 'L', 0x77: 'A'}
    if op in ld_m: return 'LD %s,%s' % (m, ld_m[op]), 3, None
    alu = {0x86: 'ADD A,', 0x8E: 'ADC A,', 0x96: 'SUB ', 0x9E: 'SBC A,',
           0xA6: 'AND ', 0xAE: 'XOR ', 0xB6: 'OR ', 0xBE: 'CP '}
    if op in alu: return '%s%s' % (alu[op], m), 3, None
    if op == 0xCB:
        cb = byte(a + 2); hi, mid = (cb >> 6) & 3, (cb >> 3) & 7
        if hi == 0: return '%s %s' % (CB_OPS[mid], m), 4, None
        return '%s %d,%s' % (['BIT', 'RES', 'SET'][hi - 1], mid, m), 4, None
    return 'DB %s,%s' % (fh8(pfx), fh8(op)), 2, None

def decode_ed(a):
    op = byte(a)
    simple = {
        0x44: 'NEG', 0x45: 'RETN', 0x4D: 'RETI', 0x46: 'IM 0', 0x56: 'IM 1', 0x5E: 'IM 2',
        0x47: 'LD I,A', 0x4F: 'LD R,A', 0x57: 'LD A,I', 0x5F: 'LD A,R', 0x67: 'RRD', 0x6F: 'RLD',
        0xA0: 'LDI', 0xA1: 'CPI', 0xA2: 'INI', 0xA3: 'OUTI', 0xA8: 'LDD', 0xA9: 'CPD',
        0xAA: 'IND', 0xAB: 'OUTD', 0xB0: 'LDIR', 0xB1: 'CPIR', 0xB2: 'INIR', 0xB3: 'OTIR',
        0xB8: 'LDDR', 0xB9: 'CPDR', 0xBA: 'INDR', 0xBB: 'OTDR',
    }
    if op in simple: return simple[op], 2, None
    io_in = {0x40: 'B', 0x48: 'C', 0x50: 'D', 0x58: 'E', 0x60: 'H', 0x68: 'L', 0x78: 'A'}
    if op in io_in: return 'IN %s,(C)' % io_in[op], 2, None
    io_out = {0x41: 'B', 0x49: 'C', 0x51: 'D', 0x59: 'E', 0x61: 'H', 0x69: 'L', 0x79: 'A'}
    if op in io_out: return 'OUT (C),%s' % io_out[op], 2, None
    sbc = {0x42: 'BC', 0x52: 'DE', 0x62: 'HL', 0x72: 'SP'}
    if op in sbc: return 'SBC HL,%s' % sbc[op], 2, None
    adc = {0x4A: 'BC', 0x5A: 'DE', 0x6A: 'HL', 0x7A: 'SP'}
    if op in adc: return 'ADC HL,%s' % adc[op], 2, None
    st = {0x43: 'BC', 0x53: 'DE', 0x63: 'HL', 0x73: 'SP'}
    if op in st: return 'LD (%s),%s' % (PH(word(a + 1)), st[op]), 4, ('mem', word(a + 1))
    ld = {0x4B: 'BC', 0x5B: 'DE', 0x6B: 'HL', 0x7B: 'SP'}
    if op in ld: return 'LD %s,(%s)' % (ld[op], PH(word(a + 1))), 4, ('mem', word(a + 1))
    return 'DB 0EDH,%s' % fh8(op), 2, None

def decode(addr):
    op = byte(addr)
    if op == 0xDD: return decode_ixiy(addr + 1, 0xDD, 'IX')
    if op == 0xFD: return decode_ixiy(addr + 1, 0xFD, 'IY')
    if op == 0xED: return decode_ed(addr + 1)
    if op == 0xCB: return decode_cb(addr + 1)
    simple1 = {
        0x00: 'NOP', 0x76: 'HALT', 0xF3: 'DI', 0xFB: 'EI', 0x27: 'DAA', 0x2F: 'CPL',
        0x37: 'SCF', 0x3F: 'CCF', 0x07: 'RLCA', 0x0F: 'RRCA', 0x17: 'RLA', 0x1F: 'RRA',
        0xD9: 'EXX', 0x08: "EX AF,AF'", 0xEB: 'EX DE,HL', 0xE3: 'EX (SP),HL',
        0xE9: 'JP (HL)', 0xF9: 'LD SP,HL', 0xC9: 'RET',
    }
    if op in simple1: return simple1[op], 1, None
    cret = {0xC0: 'NZ', 0xC8: 'Z', 0xD0: 'NC', 0xD8: 'C', 0xE0: 'PO', 0xE8: 'PE', 0xF0: 'P', 0xF8: 'M'}
    if op in cret: return 'RET %s' % cret[op], 1, None
    if 0x40 <= op <= 0x7F and op != 0x76:
        return 'LD %s,%s' % (REGS8[(op >> 3) & 7], REGS8[op & 7]), 1, None
    if 0x80 <= op <= 0xBF:
        return '%s%s' % (ALU[(op >> 3) & 7], REGS8[op & 7]), 1, None
    if op & 0xC7 == 0x06:
        return 'LD %s,%s' % (REGS8[(op >> 3) & 7], fh8(byte(addr + 1))), 2, None
    alu_imm = {0xC6: 'ADD A,', 0xCE: 'ADC A,', 0xD6: 'SUB ', 0xDE: 'SBC A,',
               0xE6: 'AND ', 0xEE: 'XOR ', 0xF6: 'OR ', 0xFE: 'CP '}
    if op in alu_imm:
        return '%s%s' % (alu_imm[op], fh8(byte(addr + 1))), 2, None
    if op == 0x01: return 'LD BC,%s' % fh16(word(addr + 1)), 3, ('imm16', word(addr + 1))
    if op == 0x11: return 'LD DE,%s' % fh16(word(addr + 1)), 3, ('imm16', word(addr + 1))
    if op == 0x21: return 'LD HL,%s' % PH(word(addr + 1)), 3, ('addr', word(addr + 1))
    if op == 0x31: return 'LD SP,%s' % PH(word(addr + 1)), 3, ('addr', word(addr + 1))
    incdec16 = {0x03: ('INC', 'BC'), 0x13: ('INC', 'DE'), 0x23: ('INC', 'HL'), 0x33: ('INC', 'SP'),
                0x0B: ('DEC', 'BC'), 0x1B: ('DEC', 'DE'), 0x2B: ('DEC', 'HL'), 0x3B: ('DEC', 'SP')}
    if op in incdec16: return '%s %s' % incdec16[op], 1, None
    if op & 0xC7 == 0x04: return 'INC %s' % REGS8[(op >> 3) & 7], 1, None
    if op & 0xC7 == 0x05: return 'DEC %s' % REGS8[(op >> 3) & 7], 1, None
    addhl = {0x09: 'BC', 0x19: 'DE', 0x29: 'HL', 0x39: 'SP'}
    if op in addhl: return 'ADD HL,%s' % addhl[op], 1, None
    if op == 0xC3: return 'JP %s' % PH(word(addr + 1)), 3, ('branch', word(addr + 1))
    if op == 0xCD: return 'CALL %s' % PH(word(addr + 1)), 3, ('branch', word(addr + 1))
    if op & 0xC7 == 0xC2:
        return 'JP %s,%s' % (CC[(op >> 3) & 7], PH(word(addr + 1))), 3, ('branch', word(addr + 1))
    if op & 0xC7 == 0xC4:
        return 'CALL %s,%s' % (CC[(op >> 3) & 7], PH(word(addr + 1))), 3, ('branch', word(addr + 1))
    jr_ops = {0x18: 'JR', 0x20: 'JR NZ,', 0x28: 'JR Z,', 0x30: 'JR NC,', 0x38: 'JR C,', 0x10: 'DJNZ'}
    if op in jr_ops:
        t = addr + 2 + signed8(byte(addr + 1)); pfx = jr_ops[op]
        if pfx in ('JR', 'DJNZ'): return '%s %s' % (pfx, PH(t)), 2, ('branch', t)
        return '%s%s' % (pfx, PH(t)), 2, ('branch', t)
    push = {0xC5: 'BC', 0xD5: 'DE', 0xE5: 'HL', 0xF5: 'AF'}
    pop = {0xC1: 'BC', 0xD1: 'DE', 0xE1: 'HL', 0xF1: 'AF'}
    if op in push: return 'PUSH %s' % push[op], 1, None
    if op in pop: return 'POP %s' % pop[op], 1, None
    if op & 0xC7 == 0xC7: return 'RST %02XH' % (op & 0x38), 1, None
    if op == 0xDB: return 'IN A,(%s)' % fh8(byte(addr + 1)), 2, None
    if op == 0xD3: return 'OUT (%s),A' % fh8(byte(addr + 1)), 2, None
    if op == 0x3A: return 'LD A,(%s)' % PH(word(addr + 1)), 3, ('mem', word(addr + 1))
    if op == 0x32: return 'LD (%s),A' % PH(word(addr + 1)), 3, ('mem', word(addr + 1))
    if op == 0x2A: return 'LD HL,(%s)' % PH(word(addr + 1)), 3, ('mem', word(addr + 1))
    if op == 0x22: return 'LD (%s),HL' % PH(word(addr + 1)), 3, ('mem', word(addr + 1))
    if op == 0x0A: return 'LD A,(BC)', 1, None
    if op == 0x1A: return 'LD A,(DE)', 1, None
    if op == 0x02: return 'LD (BC),A', 1, None
    if op == 0x12: return 'LD (DE),A', 1, None
    return 'DB %s' % fh8(op), 1, None

def is_terminator(a):
    op = byte(a)
    if op in (0xC3, 0x18, 0xC9, 0x76, 0xE9): return True
    if op == 0xED and byte(a + 1) in (0x45, 0x4D): return True
    if op in (0xDD, 0xFD) and byte(a + 1) == 0xE9: return True
    return False

def trace(entry, lo, hi):
    """Recursive-descent trace within [lo,hi). Returns (instrs, refs) in the
    current PHASE address space."""
    instrs = {}
    refs = {'branch': set(), 'mem': set(), 'addr': set()}
    queue = [entry]
    while queue:
        a = queue.pop()
        while lo <= a < hi and a not in instrs:
            mnem, length, ref = decode(a)
            instrs[a] = (mnem, length, ref)
            if ref:
                kind, val = ref
                if kind in refs:
                    refs[kind].add(val)
                    if kind == 'branch' and lo <= val < hi:
                        queue.append(val)
            if is_terminator(a):
                break
            a += length
    return instrs, refs

# ---------------- PASS 1: trace loader at 0100H ----------------
PHASE = None
loader, lrefs = trace(BASE, BASE, END)

# ---------------- detect self-relocation ----------------
# Look for LDIR whose destination (LD DE,dst) is jumped to by some JP.
reloc = None
jp_targets = {word(a + 1) for a in loader if byte(a) == 0xC3}
for a in sorted(loader):
    if byte(a) == 0xED and byte(a + 1) == 0xB0:      # LDIR
        src = dst = length = None
        for b in sorted(loader):
            if b >= a: break
            o = byte(b)
            if o == 0x21: src = word(b + 1)          # LD HL,src
            elif o == 0x11: dst = word(b + 1)        # LD DE,dst
            elif o == 0x01: length = word(b + 1)     # LD BC,len
        if (src is not None and dst is not None and length and dst != src
                and BASE <= src < END and dst in jp_targets):
            reloc = (src, dst, length)
            break

body, brefs = {}, {'branch': set(), 'mem': set(), 'addr': set()}
if reloc:
    src, dst, length = reloc
    PHASE = (dst, src, length)
    body, brefs = trace(dst, dst, dst + length)
    PHASE = None

# ---------------- labels ----------------
BODY_LO = reloc[1] if reloc else None
BODY_HI = (reloc[1] + reloc[2]) if reloc else None
BSRC_LO = reloc[0] if reloc else None
BSRC_HI = (reloc[0] + reloc[2]) if reloc else None
in_img = lambda v: BASE <= v < END
in_body = lambda v: reloc and BODY_LO <= v < BODY_HI
in_bodyfile = lambda v: reloc and BSRC_LO <= v < BSRC_HI   # physical body region

# Loader (0100H physical) and body (dst runtime) are SEPARATE label spaces -
# vital when a program relocates to low memory (dst=0000), where the two
# address ranges overlap in value.  Each reference is resolved in the space
# of the instruction that makes it.
labels = {}     # loader space
blabels = {}    # body space
externs = {}    # references outside the owning space (RAM / system / hardware)

for v in sorted(lrefs['branch']):
    if in_img(v) and not in_bodyfile(v): labels[v] = 'L%04X' % v
for v in sorted(lrefs['mem'] | lrefs['addr']):
    if in_img(v) and not in_bodyfile(v) and v not in labels: labels[v] = 'M%04X' % v
labels[BASE] = 'LOADER' if reloc else 'START'
for v in sorted(lrefs['branch'] | lrefs['mem'] | lrefs['addr']):
    if not in_img(v) and v != BASE:
        externs.setdefault(v, 'X%04X' % v)          # loader ref outside the file

if reloc:
    blabels[BODY_LO] = 'MAIN'                        # relocated entry point
    for v in sorted(brefs['branch']):
        if in_body(v) and v not in blabels: blabels[v] = 'L%04X' % v
    for v in sorted(brefs['mem'] | brefs['addr']):
        if in_body(v) and v not in blabels: blabels[v] = 'M%04X' % v
    for v in sorted(brefs['branch'] | brefs['mem'] | brefs['addr']):
        if not in_body(v):
            externs.setdefault(v, 'X%04X' % v)       # body ref outside the body

def resolve(mnem, space):
    def repl(m):
        a = int(m.group(1), 16)
        if space == 'body':
            if a in blabels: return blabels[a]
        else:
            if a in labels: return labels[a]
            if reloc and a == BODY_LO: return blabels[BODY_LO]   # loader -> body entry
        if a in externs: return externs[a]
        return fh16(a)
    return re.sub(r'__A([0-9A-F]{4})__', repl, mnem)

# ---------------- PASS 2: emit (file-position ordered) ----------------
out = []
def emit(s=''): out.append(s)

cb = sum(loader[a][1] for a in loader) + sum(body[a][1] for a in body)
emit('; %s.COM  -  disassembled by disasm.py (Zilog / M80)' % name)
emit('; %d bytes, %d code / %d data.  Recursive-descent from 0100H.' %
     (len(raw), cb, len(raw) - cb))
if reloc:
    emit('; Self-relocating: loader copies %04XH bytes from %04XH to %04XH (LDIR)'
         % (reloc[2], reloc[0], reloc[1]))
    emit(';   and runs there.  The body is disassembled at its run address %04XH' % reloc[1])
    emit(';   under .PHASE (kept at its physical file position for reassembly).')
emit(';')
emit('; Cromemco Dazzler: control 0EH, picture-addr 0FH.  JS-1 joystick 18H-1DH.')
emit('; Cromemco SDI:     colour-map 80H/81H, control 82H, secondary 83H.')
emit('; CP/M BDOS at 0005H; warm boot 0000H.')
emit(';')
emit('; NOTE: auto-disassembly - computed jumps / jump tables are not traced,')
emit(';       so some code may still appear in the DB data dump.')
emit('')
if externs:
    emit('; --- References outside the image (RAM / system / hardware) ---')
    for v in sorted(externs):
        emit('%s\tEQU\t%s' % (externs[v], fh16(v)))
    emit('')
emit('\t.Z80')
emit('\tASEG')
emit('\tORG\t0100H')
emit('')

data_run = []
def flush():
    global data_run
    i = 0
    while i < len(data_run):
        emit('\tDB\t%s' % ','.join(fh8(b) for b in data_run[i:i + 16]))
        i += 16
    data_run = []

fp = BASE
in_phase = False
while fp < END:
    # enter / leave the relocated body region (by physical file position)
    if reloc and fp == BSRC_LO:
        flush()
        emit('')
        emit('; ===== relocated body: runs at %04XH (physical %04XH) =====' % (BODY_LO, BSRC_LO))
        emit('\t.PHASE\t%s' % fh16(BODY_LO))
        in_phase = True
    if reloc and fp == BSRC_HI:
        flush()
        emit('\t.DEPHASE')
        emit('')
        in_phase = False

    if in_phase:
        cur = BODY_LO + (fp - BSRC_LO)          # runtime address
        imap, lmap, space = body, blabels, 'body'
    else:
        cur = fp
        imap, lmap, space = loader, labels, 'loader'

    if cur in imap:
        flush()
        mnem, length, ref = imap[cur]
        interior = [cur + o for o in range(1, length) if (cur + o) in lmap]
        if interior:
            # a label lands inside this instruction (overlapping code / data
            # pointer): emit the raw bytes as DB so the label can be placed.
            if lmap.get(cur): emit('%s:' % lmap[cur])
            emit('; %04X  %s  (split - interior label)' % (cur, resolve(mnem, space)))
            for o in range(length):
                a = cur + o
                if o > 0 and a in lmap: emit('%s:' % lmap[a])
                emit('\tDB\t%-6s ; %04X' % (fh8(raw[fp - BASE + o]), a))
        else:
            if lmap.get(cur): emit('%s:' % lmap[cur])
            hx = ' '.join('%02X' % raw[fp - BASE + i] for i in range(length))
            emit('\t%-22s ; %04X  %s' % (resolve(mnem, space), cur, hx))
        fp += length
    else:
        if lmap.get(cur):
            flush(); emit('%s:' % lmap[cur])
        data_run.append(raw[fp - BASE])
        fp += 1
flush()
if in_phase:
    emit('\t.DEPHASE')
emit('')
emit('\tEND')

with open(os.path.join(os.path.dirname(path) or '.', name + '.MAC'), 'w') as f:
    f.write('\n'.join(out) + '\n')

print('%s.MAC: loader %d instr, body %d instr%s, %d labels' %
      (name, len(loader), len(body),
       (' (reloc %04X->%04X len %04X)' % reloc) if reloc else '',
       len(labels) + len(blabels)))
