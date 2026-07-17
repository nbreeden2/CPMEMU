#!/usr/bin/env python3
"""
Z80 Disassembler for Cromemco Dazzler DOGFIGHT.COM
Produces M80/MAC-compatible assembly source with Zilog mnemonics.

Key design decisions:
- ALL labels placed at actual byte positions (no EQU for code addresses)
- Instructions containing mid-instruction branch targets are split into DB bytes
- Data regions split at interior label positions
- RAM variables use DS after the code
- External addresses (stack etc.) use EQU outside .PHASE
"""
import re

with open("DOGFIGHT.COM", "rb") as f:
    raw = f.read()

code = raw[3:]
code_len = 0x0EEE

# --- Data regions ---
DATA_REGIONS = [
    (0x0BB7, 0x0BF7, 'SINE TABLE (64 entries, sin*127)', 'SINTAB'),
    (0x0BF7, 0x0C2D, 'COLOR/HEADING LOOKUP TABLE', 'CLRTAB'),
    (0x0C2D, 0x0C60, 'PLANE SPRITE FRAMES (set 1)', 'PLNSPR'),
    (0x0C60, 0x0CA0, 'PLANE SPRITE FRAMES (set 2)', 'PLNROT'),
    (0x0CA0, 0x0D1A, 'SCORE DIGIT PATTERNS (0-9)', 'DIGITS'),
    (0x0D1A, 0x0EE4, 'SCORE LABELS / UI GRAPHICS', 'LABELS'),
    (0x0EE4, 0x0EEE, 'DAZZLER CONFIG / GAME DEFAULTS', 'CONFIG'),
]

def is_data(addr):
    for s, e, _, _ in DATA_REGIONS:
        if s <= addr < e: return True
    return False

def byte(addr):
    return code[addr] if 0 <= addr < len(code) else 0

def word(addr):
    return byte(addr) | (byte(addr+1) << 8)

def signed8(v):
    return v - 256 if v >= 128 else v

def fh8(v):
    return ('0%02XH' if v >= 0xA0 else '%02XH') % v

def fh16(v):
    return ('0%04XH' if v >= 0xA000 else '%04XH') % v

REGS8 = ['B','C','D','E','H','L','(HL)','A']
CC = ['NZ','Z','NC','C','PO','PE','P','M']
ALU = ['ADD A,','ADC A,','SUB ','SBC A,','AND ','XOR ','OR ','CP ']
CB_OPS = {0:'RLC',1:'RRC',2:'RL',3:'RR',4:'SLA',5:'SRA',6:'SLL',7:'SRL'}

def PH(v): return '__A%04X__' % v

def decode_cb(a):
    op = byte(a); r = REGS8[op & 7]
    hi, mid = (op>>6)&3, (op>>3)&7
    if hi == 0: return '%s %s'%(CB_OPS[mid], r), 2, None
    return '%s %d,%s'%(['BIT','RES','SET'][hi-1], mid, r), 2, None

def ix_mem(rn, a):
    d = signed8(byte(a))
    return '(%s+%d)'%(rn,d) if d >= 0 else '(%s-%d)'%(rn,-d)

def decode_ixiy(a, pfx, rn):
    op = byte(a)
    if op == 0x21: return 'LD %s,%s'%(rn,PH(word(a+1))), 4, ('addr', word(a+1))
    if op == 0x22: return 'LD (%s),%s'%(PH(word(a+1)),rn), 4, ('mem', word(a+1))
    if op == 0x2A: return 'LD %s,(%s)'%(rn,PH(word(a+1))), 4, ('mem', word(a+1))
    for opc, mn in [(0x23,'INC'),(0x2B,'DEC')]:
        if op == opc: return '%s %s'%(mn,rn), 2, None
    for opc, r2 in [(0x09,'BC'),(0x19,'DE'),(0x29,rn),(0x39,'SP')]:
        if op == opc: return 'ADD %s,%s'%(rn,r2), 2, None
    if op == 0xE1: return 'POP %s'%rn, 2, None
    if op == 0xE5: return 'PUSH %s'%rn, 2, None
    if op == 0xE9: return 'JP (%s)'%rn, 2, None
    if op == 0xF9: return 'LD SP,%s'%rn, 2, None
    if op == 0xE3: return 'EX (SP),%s'%rn, 2, None
    m = ix_mem(rn, a+1)
    if op == 0x34: return 'INC %s'%m, 3, None
    if op == 0x35: return 'DEC %s'%m, 3, None
    if op == 0x36: return 'LD %s,%s'%(m,fh8(byte(a+2))), 4, None
    ld_r = {0x46:'B',0x4E:'C',0x56:'D',0x5E:'E',0x66:'H',0x6E:'L',0x7E:'A'}
    if op in ld_r: return 'LD %s,%s'%(ld_r[op],m), 3, None
    ld_m = {0x70:'B',0x71:'C',0x72:'D',0x73:'E',0x74:'H',0x75:'L',0x77:'A'}
    if op in ld_m: return 'LD %s,%s'%(m,ld_m[op]), 3, None
    alu = {0x86:'ADD A,',0x8E:'ADC A,',0x96:'SUB ',0x9E:'SBC A,',
           0xA6:'AND ',0xAE:'XOR ',0xB6:'OR ',0xBE:'CP '}
    if op in alu: return '%s%s'%(alu[op],m), 3, None
    if op == 0xCB:
        cb = byte(a+2); hi, mid = (cb>>6)&3, (cb>>3)&7
        if hi == 0: return '%s %s'%(CB_OPS[mid],m), 4, None
        return '%s %d,%s'%(['BIT','RES','SET'][hi-1],mid,m), 4, None
    return 'DB %s,%s'%(fh8(pfx),fh8(op)), 2, None

def decode_ed(a):
    op = byte(a)
    simple = {
        0x44:'NEG',0x45:'RETN',0x4D:'RETI',0x46:'IM 0',0x56:'IM 1',0x5E:'IM 2',
        0x47:'LD I,A',0x4F:'LD R,A',0x57:'LD A,I',0x5F:'LD A,R',0x67:'RRD',0x6F:'RLD',
        0xA0:'LDI',0xA1:'CPI',0xA2:'INI',0xA3:'OUTI',0xA8:'LDD',0xA9:'CPD',
        0xAA:'IND',0xAB:'OUTD',0xB0:'LDIR',0xB1:'CPIR',0xB2:'INIR',0xB3:'OTIR',
        0xB8:'LDDR',0xB9:'CPDR',0xBA:'INDR',0xBB:'OTDR',
    }
    if op in simple: return simple[op], 2, None
    io_in = {0x40:'B',0x48:'C',0x50:'D',0x58:'E',0x60:'H',0x68:'L',0x78:'A'}
    if op in io_in: return 'IN %s,(C)'%io_in[op], 2, None
    io_out = {0x41:'B',0x49:'C',0x51:'D',0x59:'E',0x61:'H',0x69:'L',0x79:'A'}
    if op in io_out: return 'OUT (C),%s'%io_out[op], 2, None
    sbc = {0x42:'BC',0x52:'DE',0x62:'HL',0x72:'SP'}
    if op in sbc: return 'SBC HL,%s'%sbc[op], 2, None
    adc = {0x4A:'BC',0x5A:'DE',0x6A:'HL',0x7A:'SP'}
    if op in adc: return 'ADC HL,%s'%adc[op], 2, None
    st = {0x43:'BC',0x53:'DE',0x63:'HL',0x73:'SP'}
    if op in st: return 'LD (%s),%s'%(PH(word(a+1)),st[op]), 4, ('mem',word(a+1))
    ld = {0x4B:'BC',0x5B:'DE',0x6B:'HL',0x7B:'SP'}
    if op in ld: return 'LD %s,(%s)'%(ld[op],PH(word(a+1))), 4, ('mem',word(a+1))
    return 'DB 0EDH,%s'%fh8(op), 2, None

def decode(addr):
    op = byte(addr)
    if op == 0xDD: return decode_ixiy(addr+1, 0xDD, 'IX')
    if op == 0xFD: return decode_ixiy(addr+1, 0xFD, 'IY')
    if op == 0xED: return decode_ed(addr+1)
    if op == 0xCB: return decode_cb(addr+1)
    simple1 = {
        0x00:'NOP',0x76:'HALT',0xF3:'DI',0xFB:'EI',0x27:'DAA',0x2F:'CPL',
        0x37:'SCF',0x3F:'CCF',0x07:'RLCA',0x0F:'RRCA',0x17:'RLA',0x1F:'RRA',
        0xD9:'EXX',0x08:"EX AF,AF'",0xEB:'EX DE,HL',0xE3:'EX (SP),HL',
        0xE9:'JP (HL)',0xF9:'LD SP,HL',0xC9:'RET',
    }
    if op in simple1: return simple1[op], 1, None
    cret = {0xC0:'NZ',0xC8:'Z',0xD0:'NC',0xD8:'C',0xE0:'PO',0xE8:'PE',0xF0:'P',0xF8:'M'}
    if op in cret: return 'RET %s'%cret[op], 1, None
    if 0x40 <= op <= 0x7F and op != 0x76:
        return 'LD %s,%s'%(REGS8[(op>>3)&7],REGS8[op&7]), 1, None
    if 0x80 <= op <= 0xBF:
        return '%s%s'%(ALU[(op>>3)&7],REGS8[op&7]), 1, None
    if op & 0xC7 == 0x06:
        return 'LD %s,%s'%(REGS8[(op>>3)&7],fh8(byte(addr+1))), 2, None
    alu_imm = {0xC6:'ADD A,',0xCE:'ADC A,',0xD6:'SUB ',0xDE:'SBC A,',
               0xE6:'AND ',0xEE:'XOR ',0xF6:'OR ',0xFE:'CP '}
    if op in alu_imm:
        return '%s%s'%(alu_imm[op],fh8(byte(addr+1))), 2, None
    if op == 0x01: return 'LD BC,%s'%PH(word(addr+1)), 3, ('imm16', word(addr+1))
    if op == 0x11: return 'LD DE,%s'%PH(word(addr+1)), 3, ('imm16', word(addr+1))
    if op == 0x21: return 'LD HL,%s'%PH(word(addr+1)), 3, ('addr', word(addr+1))
    if op == 0x31: return 'LD SP,%s'%PH(word(addr+1)), 3, ('addr', word(addr+1))
    incdec16 = {0x03:('INC','BC'),0x13:('INC','DE'),0x23:('INC','HL'),0x33:('INC','SP'),
                0x0B:('DEC','BC'),0x1B:('DEC','DE'),0x2B:('DEC','HL'),0x3B:('DEC','SP')}
    if op in incdec16: return '%s %s'%incdec16[op], 1, None
    if op & 0xC7 == 0x04: return 'INC %s'%REGS8[(op>>3)&7], 1, None
    if op & 0xC7 == 0x05: return 'DEC %s'%REGS8[(op>>3)&7], 1, None
    addhl = {0x09:'BC',0x19:'DE',0x29:'HL',0x39:'SP'}
    if op in addhl: return 'ADD HL,%s'%addhl[op], 1, None
    if op == 0xC3: return 'JP %s'%PH(word(addr+1)), 3, ('branch', word(addr+1))
    if op == 0xCD: return 'CALL %s'%PH(word(addr+1)), 3, ('branch', word(addr+1))
    if op & 0xC7 == 0xC2:
        return 'JP %s,%s'%(CC[(op>>3)&7],PH(word(addr+1))), 3, ('branch', word(addr+1))
    if op & 0xC7 == 0xC4:
        return 'CALL %s,%s'%(CC[(op>>3)&7],PH(word(addr+1))), 3, ('branch', word(addr+1))
    jr_ops = {0x18:'JR',0x20:'JR NZ,',0x28:'JR Z,',0x30:'JR NC,',0x38:'JR C,',0x10:'DJNZ'}
    if op in jr_ops:
        t = addr + 2 + signed8(byte(addr+1)); pfx = jr_ops[op]
        if pfx in ('JR','DJNZ'): return '%s %s'%(pfx,PH(t)), 2, ('branch',t)
        return '%s%s'%(pfx,PH(t)), 2, ('branch',t)
    push = {0xC5:'BC',0xD5:'DE',0xE5:'HL',0xF5:'AF'}
    pop = {0xC1:'BC',0xD1:'DE',0xE1:'HL',0xF1:'AF'}
    if op in push: return 'PUSH %s'%push[op], 1, None
    if op in pop: return 'POP %s'%pop[op], 1, None
    if op & 0xC7 == 0xC7: return 'RST %02XH'%(op&0x38), 1, None
    if op == 0xDB: return 'IN A,(%s)'%fh8(byte(addr+1)), 2, None
    if op == 0xD3: return 'OUT (%s),A'%fh8(byte(addr+1)), 2, None
    if op == 0x3A: return 'LD A,(%s)'%PH(word(addr+1)), 3, ('mem', word(addr+1))
    if op == 0x32: return 'LD (%s),A'%PH(word(addr+1)), 3, ('mem', word(addr+1))
    if op == 0x2A: return 'LD HL,(%s)'%PH(word(addr+1)), 3, ('mem', word(addr+1))
    if op == 0x22: return 'LD (%s),HL'%PH(word(addr+1)), 3, ('mem', word(addr+1))
    if op == 0x0A: return 'LD A,(BC)', 1, None
    if op == 0x1A: return 'LD A,(DE)', 1, None
    if op == 0x02: return 'LD (BC),A', 1, None
    if op == 0x12: return 'LD (DE),A', 1, None
    return 'DB %s'%fh8(op), 1, None


# ====== PASS 1: Decode and collect ======
decoded_instrs = []
instr_starts = set()

addr = 0
while addr < code_len:
    if is_data(addr):
        addr += 1
        continue
    mnem, length, ref = decode(addr)
    decoded_instrs.append((addr, mnem, length, ref))
    instr_starts.add(addr)
    addr += length

# Collect all referenced addresses
branches = set()
memrefs = set()
addrrefs = set()

for _, _, _, ref in decoded_instrs:
    if ref is None: continue
    kind, val = ref
    if kind == 'branch': branches.add(val)
    elif kind == 'mem': memrefs.add(val)
    elif kind == 'addr': addrrefs.add(val)

# All addresses needing labels
all_needed = branches | memrefs | addrrefs

# ====== Build label map ======
labels = {}

KNOWN = {
    0x0000: 'START',
    0x0001: 'INIT',
    0x0049: 'GMLOOP',
}
for s, e, desc, lbl in DATA_REGIONS:
    KNOWN[s] = lbl

for a in sorted(all_needed):
    if a in KNOWN:
        labels[a] = KNOWN[a]
    elif a in branches:
        labels[a] = 'L%04X' % a
    else:
        labels[a] = 'M%04X' % a

for a, lbl in KNOWN.items():
    labels[a] = lbl

# ====== Classify each label ======
# 'extern' - outside program memory (stack etc), use EQU before .PHASE
# 'instr'  - at instruction boundary, emit as label
# 'data'   - in data region, split DB
# 'overlap'- mid-instruction (overlapping code), split instruction into DB
# 'ram'    - past code end, use DS

label_class = {}
for a in labels:
    if a >= code_len:
        if a >= 0x1000 and a not in range(code_len, code_len + 0x200):
            label_class[a] = 'extern'
        else:
            label_class[a] = 'ram'
    elif is_data(a):
        # Check if it's the start of a data region (handled specially)
        is_region_start = any(s == a for s, e, _, _ in DATA_REGIONS)
        label_class[a] = 'data'
    elif a in instr_starts:
        label_class[a] = 'instr'
    else:
        label_class[a] = 'overlap'

# Build set of instructions that need to be split (contain overlap labels)
split_instrs = {}  # instr_addr -> set of label addrs within
for a in labels:
    if label_class.get(a) != 'overlap':
        continue
    # Find enclosing instruction
    for ia, mnem, length, ref in decoded_instrs:
        if ia < a < ia + length:
            if ia not in split_instrs:
                split_instrs[ia] = set()
            split_instrs[ia].add(a)
            break

# Collect labels in data regions (not at region starts)
data_interior_labels = set()
for a in labels:
    if label_class.get(a) == 'data':
        if not any(s == a for s, e, _, _ in DATA_REGIONS):
            data_interior_labels.add(a)

def get_label(a):
    return labels.get(a)

def resolve_ph(mnem):
    def repl(m):
        a = int(m.group(1), 16)
        lbl = get_label(a)
        if lbl: return lbl
        return fh16(a)
    return re.sub(r'__A([0-9A-F]{4})__', repl, mnem)


# ====== PASS 2: Emit ======
out = []
def emit(s=''):
    out.append(s)

emit('; DOGFIGHT.COM - Two-player dogfight game for Cromemco Dazzler')
emit('; Disassembled for Microsoft M80 Macro Assembler (Zilog mnemonics)')
emit(';')
emit('; Hardware:')
emit(';   Cromemco Dazzler color graphics board (I/O ports 0EH/0FH)')
emit(';   Cromemco JS-1 Joystick interface (I/O ports 18H-1DH)')
emit(';')
emit('; Build:')
emit(';   M80 =DOGFIGHT')
emit(';   L80 DOGFIGHT,DOGFIGHT/N/E')
emit(';')
emit('')
emit('; --- Hardware port definitions ---')
emit('DAZCTL\tEQU\t0EH\t\t; Dazzler control port')
emit('DAZPIC\tEQU\t0FH\t\t; Dazzler picture address (high byte)')
emit('JOY1D\tEQU\t18H\t\t; Joystick 1 digital')
emit('JOY2D\tEQU\t19H\t\t; Joystick 2 digital')
emit('JOY1X\tEQU\t1AH\t\t; Joystick 1 analog X')
emit('JOY1Y\tEQU\t1BH\t\t; Joystick 1 analog Y')
emit('JOY2X\tEQU\t1CH\t\t; Joystick 2 analog X')
emit('JOY2Y\tEQU\t1DH\t\t; Joystick 2 analog Y')
emit('')

# External EQUs (outside program, like stack)
externs = {a: l for a, l in labels.items() if label_class.get(a) == 'extern'}
if externs:
    emit('; --- External addresses ---')
    for a in sorted(externs):
        emit('%s\tEQU\t%s' % (externs[a], fh16(a)))
    emit('')

emit('\t.Z80')
emit('')
emit('\tORG\t0100H')
emit('')
emit('; --- CP/M entry point ---')
emit('\tJP\tBOOTSTRAP')
emit('')
emit('; ================================================================')
emit('; Main program body (runs at 0000H after relocation)')
emit('; ================================================================')
emit('\t.PHASE\t0000H')
emit('')


def emit_data_region(start, end, desc, region_lbl):
    """Emit a data region with DB directives, splitting at interior labels."""
    emit('')
    emit('; --- %s ---' % desc)
    addr = start
    while addr < end:
        # Check for label at this address
        lbl = get_label(addr)
        if lbl:
            emit('%s:' % lbl)

        # Find next label position (to know where to break the DB line)
        next_lbl = end
        for la in sorted(data_interior_labels | {s for s, e, _, _ in DATA_REGIONS}):
            if la > addr and la < next_lbl:
                next_lbl = la
                break

        # Emit DB lines up to next_lbl or end
        while addr < min(next_lbl, end):
            chunk_end = min(addr + 16, next_lbl, end)
            bts = [code[i] for i in range(addr, chunk_end)]
            emit('\tDB\t%s' % ','.join(fh8(b) for b in bts))
            addr = chunk_end


def emit_split_instruction(ia, mnem, length, ref):
    """Emit an instruction that contains overlapping-code labels as DB bytes."""
    label_addrs = split_instrs.get(ia, set())
    resolved = resolve_ph(mnem)
    hx_full = ' '.join('%02X' % byte(ia+i) for i in range(length))

    # Emit as commented-out mnemonic, then raw bytes with labels
    emit('; %04X  %s  (overlapping code)' % (ia, resolved))

    lbl_at_start = get_label(ia)
    if lbl_at_start and label_class.get(ia) == 'instr':
        emit('%s:' % lbl_at_start)

    for offset in range(length):
        a = ia + offset
        lbl = get_label(a) if a in label_addrs else None
        if lbl:
            emit('%s:\t\t\t\t; Alternate entry point' % lbl)
        emit('\tDB\t%s\t\t\t; %04X' % (fh8(byte(a)), a))


# --- Main emission loop ---
instr_idx = 0
addr = 0

while addr < code_len:
    # Check for data region start
    data_region = None
    for s, e, desc, lbl in DATA_REGIONS:
        if addr == s:
            data_region = (s, e, desc, lbl)
            break

    if data_region:
        s, e, desc, lbl = data_region
        emit_data_region(s, e, desc, lbl)
        addr = e
        while instr_idx < len(decoded_instrs) and decoded_instrs[instr_idx][0] < addr:
            instr_idx += 1
        continue

    if is_data(addr):
        addr += 1
        continue

    # Get current instruction
    if instr_idx < len(decoded_instrs) and decoded_instrs[instr_idx][0] == addr:
        ia, mnem, length, ref = decoded_instrs[instr_idx]
        instr_idx += 1

        # Check if this instruction needs splitting
        if ia in split_instrs:
            emit_split_instruction(ia, mnem, length, ref)
            addr += length
            continue

        # Normal instruction
        lbl = get_label(addr)
        resolved = resolve_ph(mnem)

        if lbl and label_class.get(addr) in ('instr', None):
            emit('%s:' % lbl)

        hx = ' '.join('%02X' % byte(addr+i) for i in range(length))
        emit('\t%-24s; %04X  %s' % (resolved, addr, hx))
        addr += length
    else:
        # Orphan byte
        lbl = get_label(addr)
        if lbl:
            emit('%s:' % lbl)
        emit('\tDB\t%s\t\t\t; %04X' % (fh8(byte(addr)), addr))
        addr += 1
        while instr_idx < len(decoded_instrs) and decoded_instrs[instr_idx][0] <= addr:
            instr_idx += 1


# --- RAM variables ---
ram_labels = {a: l for a, l in labels.items() if label_class.get(a) == 'ram'}
if ram_labels:
    emit('')
    emit('; ================================================================')
    emit('; RAM variables (uninitialized, used at runtime)')
    emit('; ================================================================')
    sorted_ram = sorted(ram_labels.keys())
    prev = code_len
    for a in sorted_ram:
        gap = a - prev
        if gap > 0:
            emit('\tDS\t%d' % gap)
        emit('%s:' % ram_labels[a])
        # Size: gap to next or 1
        next_a = [x for x in sorted_ram if x > a]
        sz = min(next_a[0] - a, 16) if next_a else 1
        emit('\tDS\t%d' % sz)
        prev = a + sz

emit('')
emit('\t.DEPHASE')
emit('')
emit('; ================================================================')
emit('; Bootstrap: relocate program to 0000H and execute')
emit('; ================================================================')
emit('BOOTSTRAP:')
emit('\tLD\tHL,0103H\t; Source (after JP)')
emit('\tLD\tDE,0000H\t; Destination')
emit('\tLD\tBC,0%04XH\t; Length' % code_len)
emit('\tLDIR')
emit('\tJP\t0000H')
emit('')
emit('\tEND')

result = '\n'.join(out) + '\n'
with open("DOGFIGHT.MAC", "w") as f:
    f.write(result)

# Report
n_overlap = len([a for a in labels if label_class.get(a) == 'overlap'])
n_instr = len([a for a in labels if label_class.get(a) == 'instr'])
n_data = len([a for a in labels if label_class.get(a) == 'data'])
n_ram = len(ram_labels)
n_extern = len(externs)
print("DOGFIGHT.MAC written: %d lines" % len(out))
print("Labels: %d (code:%d data:%d overlap:%d ram:%d extern:%d)" %
      (len(labels), n_instr, n_data, n_overlap, n_ram, n_extern))
print("Split instructions: %d" % len(split_instrs))
