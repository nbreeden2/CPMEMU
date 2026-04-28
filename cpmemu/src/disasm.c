#include "disasm.h"
#include "memory.h"
#include "cpu.h"

#include <stdio.h>
#include <string.h>

/* Z80 disassembler using the classic x/y/z/p/q structural decoding pattern.
 * Not performance-critical — used only by the monitor's DISASS command and STEP
 * single-step output. One public entry point:
 *
 *   int disasm_one(uint16_t addr, char *buf, size_t bufsz);
 *
 * Returns 1..4 (the instruction length) and writes the mnemonic. */

static const char * const REG8 [8] = {"B","C","D","E","H","L","(HL)","A"};
static const char * const REGP [4] = {"BC","DE","HL","SP"};
static const char * const REGP2[4] = {"BC","DE","HL","AF"};
static const char * const CCN  [8] = {"NZ","Z","NC","C","PO","PE","P","M"};
static const char * const ALU  [8] = {"ADD A,","ADC A,","SUB ","SBC A,","AND ","XOR ","OR ","CP "};
static const char * const ROT  [8] = {"RLC ","RRC ","RL ","RR ","SLA ","SRA ","SLL ","SRL "};

/* Format an (IX+d) / (IY+d) operand into out. d is signed. */
static void fmt_disp(char idx, int8_t d, char *out) {
    if (d >= 0) sprintf(out, "(I%c+%02X)", idx, (uint8_t)d);
    else        sprintf(out, "(I%c-%02X)", idx, (uint8_t)(-d));
}

/* Format an 8-bit register slot (0..7). When idx != 0, H and L become
 * IXH/IXL or IYH/IYL; (HL) becomes (IX+d)/(IY+d) and consumes one extra
 * byte from memory at disp_addr. Returns 0 or 1 (bytes of displacement). */
static int fmt_r8(int reg, char idx, uint16_t disp_addr, char *out) {
    if (idx != 0 && reg == 4) { sprintf(out, "I%cH", idx); return 0; }
    if (idx != 0 && reg == 5) { sprintf(out, "I%cL", idx); return 0; }
    if (idx != 0 && reg == 6) {
        fmt_disp(idx, (int8_t)mem_read(disp_addr), out);
        return 1;
    }
    strcpy(out, REG8[reg]);
    return 0;
}

static int disasm_base_idx(uint16_t addr, char idx, char *buf, size_t bufsz);
static int disasm_cb      (uint16_t addr, char *buf, size_t bufsz);
static int disasm_ed      (uint16_t addr, char *buf, size_t bufsz);
static int disasm_idx     (uint16_t addr, char idx, char *buf, size_t bufsz);
static int disasm_idx_cb  (uint16_t addr, char idx, char *buf, size_t bufsz);

int disasm_one(uint16_t addr, char *buf, size_t bufsz) {
    uint8_t op = mem_read(addr);
    if (op == 0xCB) return disasm_cb (addr + 1, buf, bufsz) + 1;
    if (op == 0xED) return disasm_ed (addr + 1, buf, bufsz) + 1;
    if (op == 0xDD) return disasm_idx(addr + 1, 'X', buf, bufsz) + 1;
    if (op == 0xFD) return disasm_idx(addr + 1, 'Y', buf, bufsz) + 1;
    return disasm_base_idx(addr, 0, buf, bufsz);
}

static int disasm_idx(uint16_t addr, char idx, char *buf, size_t bufsz) {
    uint8_t op = mem_read(addr);
    if (op == 0xCB) return disasm_idx_cb(addr + 1, idx, buf, bufsz) + 1;
    if (op == 0xED) return disasm_ed(addr + 1, buf, bufsz) + 1;           /* prefix ignored */
    if (op == 0xDD || op == 0xFD) {
        return disasm_idx(addr + 1, (op == 0xDD) ? 'X' : 'Y', buf, bufsz) + 1;
    }
    return disasm_base_idx(addr, idx, buf, bufsz);
}

static int disasm_base_idx(uint16_t addr, char idx, char *buf, size_t bufsz) {
    uint8_t op = mem_read(addr);
    int x = op >> 6;
    int y = (op >> 3) & 7;
    int z = op & 7;
    int p = y >> 1;
    int q = y & 1;

    /* HL / IX / IY name used wherever the base decoding reaches for HL. */
    char hl[4];
    if (idx != 0) { hl[0] = 'I'; hl[1] = idx; hl[2] = 0; }
    else          strcpy(hl, "HL");
    #define RP_NAME(pp)  ((pp) == 2 ? hl : REGP [pp])
    #define RP2_NAME(pp) ((pp) == 2 ? hl : REGP2[pp])

    char r8a[12], r8b[12];

    switch (x) {
    case 0:
        switch (z) {
        case 0:
            switch (y) {
            case 0: snprintf(buf, bufsz, "NOP"); return 1;
            case 1: snprintf(buf, bufsz, "EX AF,AF'"); return 1;
            case 2: {
                int8_t d = (int8_t)mem_read(addr + 1);
                snprintf(buf, bufsz, "DJNZ %04X", (uint16_t)(addr + 2 + d));
                return 2;
            }
            case 3: {
                int8_t d = (int8_t)mem_read(addr + 1);
                snprintf(buf, bufsz, "JR %04X", (uint16_t)(addr + 2 + d));
                return 2;
            }
            default: {
                int8_t d = (int8_t)mem_read(addr + 1);
                snprintf(buf, bufsz, "JR %s,%04X", CCN[y - 4], (uint16_t)(addr + 2 + d));
                return 2;
            }
            }
        case 1:
            if (q == 0) {
                uint16_t nn = mem_read(addr+1) | ((uint16_t)mem_read(addr+2) << 8);
                snprintf(buf, bufsz, "LD %s,%04X", RP_NAME(p), nn);
                return 3;
            } else {
                snprintf(buf, bufsz, "ADD %s,%s", hl, RP_NAME(p));
                return 1;
            }
        case 2:
            if (q == 0) {
                switch (p) {
                case 0: snprintf(buf, bufsz, "LD (BC),A"); return 1;
                case 1: snprintf(buf, bufsz, "LD (DE),A"); return 1;
                case 2: {
                    uint16_t nn = mem_read(addr+1) | ((uint16_t)mem_read(addr+2) << 8);
                    snprintf(buf, bufsz, "LD (%04X),%s", nn, hl);
                    return 3;
                }
                case 3: {
                    uint16_t nn = mem_read(addr+1) | ((uint16_t)mem_read(addr+2) << 8);
                    snprintf(buf, bufsz, "LD (%04X),A", nn);
                    return 3;
                }
                }
            } else {
                switch (p) {
                case 0: snprintf(buf, bufsz, "LD A,(BC)"); return 1;
                case 1: snprintf(buf, bufsz, "LD A,(DE)"); return 1;
                case 2: {
                    uint16_t nn = mem_read(addr+1) | ((uint16_t)mem_read(addr+2) << 8);
                    snprintf(buf, bufsz, "LD %s,(%04X)", hl, nn);
                    return 3;
                }
                case 3: {
                    uint16_t nn = mem_read(addr+1) | ((uint16_t)mem_read(addr+2) << 8);
                    snprintf(buf, bufsz, "LD A,(%04X)", nn);
                    return 3;
                }
                }
            }
            break;
        case 3:
            snprintf(buf, bufsz, "%s %s", q == 0 ? "INC" : "DEC", RP_NAME(p));
            return 1;
        case 4: {
            int db = fmt_r8(y, idx, addr + 1, r8a);
            snprintf(buf, bufsz, "INC %s", r8a);
            return 1 + db;
        }
        case 5: {
            int db = fmt_r8(y, idx, addr + 1, r8a);
            snprintf(buf, bufsz, "DEC %s", r8a);
            return 1 + db;
        }
        case 6: {
            int db = fmt_r8(y, idx, addr + 1, r8a);
            uint8_t n = mem_read(addr + 1 + db);
            snprintf(buf, bufsz, "LD %s,%02X", r8a, n);
            return 2 + db;
        }
        case 7: {
            static const char * const MISC7[8] = {
                "RLCA","RRCA","RLA","RRA","DAA","CPL","SCF","CCF"
            };
            snprintf(buf, bufsz, "%s", MISC7[y]);
            return 1;
        }
        }
        break;

    case 1:
        if (y == 6 && z == 6) { snprintf(buf, bufsz, "HALT"); return 1; }
        {
            /* LD r[y],r[z]. With DD/FD: if one slot is (HL) it becomes
             * (IX+d)/(IY+d) and H/L in the OTHER slot remain literal;
             * if neither slot is (HL), H/L become IXH/IXL or IYH/IYL. */
            int db = 0;
            if (idx != 0 && (y == 6 || z == 6)) {
                int8_t d = (int8_t)mem_read(addr + 1);
                char disp[12];
                fmt_disp(idx, d, disp);
                db = 1;
                if (y == 6) snprintf(buf, bufsz, "LD %s,%s", disp, REG8[z]);
                else        snprintf(buf, bufsz, "LD %s,%s", REG8[y], disp);
            } else {
                fmt_r8(y, idx, 0, r8a);
                fmt_r8(z, idx, 0, r8b);
                snprintf(buf, bufsz, "LD %s,%s", r8a, r8b);
            }
            return 1 + db;
        }

    case 2: {
        int db = fmt_r8(z, idx, addr + 1, r8a);
        snprintf(buf, bufsz, "%s%s", ALU[y], r8a);
        return 1 + db;
    }

    case 3:
        switch (z) {
        case 0:
            snprintf(buf, bufsz, "RET %s", CCN[y]);
            return 1;
        case 1:
            if (q == 0) {
                snprintf(buf, bufsz, "POP %s", RP2_NAME(p));
                return 1;
            }
            switch (p) {
            case 0: snprintf(buf, bufsz, "RET"); return 1;
            case 1: snprintf(buf, bufsz, "EXX"); return 1;
            case 2: snprintf(buf, bufsz, "JP (%s)", hl); return 1;
            case 3: snprintf(buf, bufsz, "LD SP,%s", hl); return 1;
            }
            break;
        case 2: {
            uint16_t nn = mem_read(addr+1) | ((uint16_t)mem_read(addr+2) << 8);
            snprintf(buf, bufsz, "JP %s,%04X", CCN[y], nn);
            return 3;
        }
        case 3:
            switch (y) {
            case 0: {
                uint16_t nn = mem_read(addr+1) | ((uint16_t)mem_read(addr+2) << 8);
                snprintf(buf, bufsz, "JP %04X", nn);
                return 3;
            }
            /* y=1 is the CB prefix — handled before we get here. */
            case 2: {
                uint8_t n = mem_read(addr+1);
                snprintf(buf, bufsz, "OUT (%02X),A", n);
                return 2;
            }
            case 3: {
                uint8_t n = mem_read(addr+1);
                snprintf(buf, bufsz, "IN A,(%02X)", n);
                return 2;
            }
            case 4: snprintf(buf, bufsz, "EX (SP),%s", hl); return 1;
            case 5: snprintf(buf, bufsz, "EX DE,HL"); return 1;
            case 6: snprintf(buf, bufsz, "DI"); return 1;
            case 7: snprintf(buf, bufsz, "EI"); return 1;
            }
            break;
        case 4: {
            uint16_t nn = mem_read(addr+1) | ((uint16_t)mem_read(addr+2) << 8);
            snprintf(buf, bufsz, "CALL %s,%04X", CCN[y], nn);
            return 3;
        }
        case 5:
            if (q == 0) {
                snprintf(buf, bufsz, "PUSH %s", RP2_NAME(p));
                return 1;
            }
            if (p == 0) {
                uint16_t nn = mem_read(addr+1) | ((uint16_t)mem_read(addr+2) << 8);
                snprintf(buf, bufsz, "CALL %04X", nn);
                return 3;
            }
            /* p=1,2,3 are DD/ED/FD prefixes — handled before we get here. */
            break;
        case 6: {
            uint8_t n = mem_read(addr+1);
            snprintf(buf, bufsz, "%s%02X", ALU[y], n);
            return 2;
        }
        case 7:
            snprintf(buf, bufsz, "RST %02X", y * 8);
            return 1;
        }
        break;
    }

    snprintf(buf, bufsz, "??");
    return 1;

    #undef RP_NAME
    #undef RP2_NAME
}

static int disasm_cb(uint16_t addr, char *buf, size_t bufsz) {
    uint8_t op = mem_read(addr);
    int x = op >> 6;
    int y = (op >> 3) & 7;
    int z = op & 7;
    switch (x) {
    case 0: snprintf(buf, bufsz, "%s%s", ROT[y], REG8[z]); break;
    case 1: snprintf(buf, bufsz, "BIT %d,%s", y, REG8[z]); break;
    case 2: snprintf(buf, bufsz, "RES %d,%s", y, REG8[z]); break;
    case 3: snprintf(buf, bufsz, "SET %d,%s", y, REG8[z]); break;
    }
    return 1;
}

static int disasm_ed(uint16_t addr, char *buf, size_t bufsz) {
    uint8_t op = mem_read(addr);
    int x = op >> 6;
    int y = (op >> 3) & 7;
    int z = op & 7;
    int p = y >> 1;
    int q = y & 1;

    if (x == 1) {
        switch (z) {
        case 0:
            if (y == 6) { snprintf(buf, bufsz, "IN (C)"); return 1; }
            snprintf(buf, bufsz, "IN %s,(C)", REG8[y]);
            return 1;
        case 1:
            if (y == 6) { snprintf(buf, bufsz, "OUT (C),0"); return 1; }
            snprintf(buf, bufsz, "OUT (C),%s", REG8[y]);
            return 1;
        case 2:
            snprintf(buf, bufsz, "%s HL,%s", q == 0 ? "SBC" : "ADC", REGP[p]);
            return 1;
        case 3: {
            uint16_t nn = mem_read(addr+1) | ((uint16_t)mem_read(addr+2) << 8);
            if (q == 0) snprintf(buf, bufsz, "LD (%04X),%s", nn, REGP[p]);
            else        snprintf(buf, bufsz, "LD %s,(%04X)", REGP[p], nn);
            return 3;
        }
        case 4: snprintf(buf, bufsz, "NEG"); return 1;
        case 5: snprintf(buf, bufsz, "%s", y == 1 ? "RETI" : "RETN"); return 1;
        case 6: {
            static const char * const IMN[8] = {"0","0","1","2","0","0","1","2"};
            snprintf(buf, bufsz, "IM %s", IMN[y]);
            return 1;
        }
        case 7: {
            static const char * const M7[8] = {
                "LD I,A","LD R,A","LD A,I","LD A,R","RRD","RLD","NOP","NOP"
            };
            snprintf(buf, bufsz, "%s", M7[y]);
            return 1;
        }
        }
    }
    if (x == 2 && y >= 4 && z <= 3) {
        static const char * const BLK[4][4] = {
            {"LDI", "CPI", "INI", "OUTI"},
            {"LDD", "CPD", "IND", "OUTD"},
            {"LDIR","CPIR","INIR","OTIR"},
            {"LDDR","CPDR","INDR","OTDR"},
        };
        snprintf(buf, bufsz, "%s", BLK[y - 4][z]);
        return 1;
    }
    snprintf(buf, bufsz, "NOP*");
    return 1;
}

/* DDCB / FDCB: caller has consumed the DD/FD and the CB. addr points at
 * the displacement byte; op byte follows. Instruction length reported
 * here is 2 (disp + op). */
static int disasm_idx_cb(uint16_t addr, char idx, char *buf, size_t bufsz) {
    int8_t  d  = (int8_t)mem_read(addr);
    uint8_t op = mem_read(addr + 1);
    int x = op >> 6;
    int y = (op >> 3) & 7;
    int z = op & 7;
    char target[12];
    fmt_disp(idx, d, target);

    switch (x) {
    case 0:
        if (z == 6) snprintf(buf, bufsz, "%s%s", ROT[y], target);
        else        snprintf(buf, bufsz, "%s%s,%s", ROT[y], target, REG8[z]);
        break;
    case 1:
        snprintf(buf, bufsz, "BIT %d,%s", y, target);
        break;
    case 2:
        if (z == 6) snprintf(buf, bufsz, "RES %d,%s", y, target);
        else        snprintf(buf, bufsz, "RES %d,%s,%s", y, target, REG8[z]);
        break;
    case 3:
        if (z == 6) snprintf(buf, bufsz, "SET %d,%s", y, target);
        else        snprintf(buf, bufsz, "SET %d,%s,%s", y, target, REG8[z]);
        break;
    }
    return 2;
}

/* ---------- 8080 (Intel) disassembler -----------------------------------
 *
 * Period-correct Intel mnemonic style: MOV, MVI, LXI, INX, INR, DCR, DAD,
 * ADI, SUI, ANI, ORI, XRI, CPI, ADD/ADC/SUB/SBB/ANA/XRA/ORA/CMP r,
 * JMP, JNZ/JZ/JNC/JC/JPO/JPE/JP/JM nn, CALL/CNZ/CZ/...,
 * RET/RNZ/RZ/..., LDAX B|D, STAX B|D, LDA/STA/LHLD/SHLD nn,
 * RLC/RRC/RAL/RAR, DAA, CMA, STC, CMC, NOP, HLT, EI, DI, IN, OUT,
 * PCHL, SPHL, XCHG, XTHL, PUSH/POP B|D|H|PSW, RST.
 *
 * The 12 opcodes the 8080 left undocumented but the Z80 redefined are
 * emitted as "DB nn" — matches what real 8080 assemblers/disassemblers
 * do for those bytes. */

static const char * const REG8_8080[8]  = {"B","C","D","E","H","L","M","A"};
static const char * const RP_8080[4]    = {"B","D","H","SP"};
static const char * const RP2_8080[4]   = {"B","D","H","PSW"};
static const char * const CC_8080[8]    = {"NZ","Z","NC","C","PO","PE","P","M"};
static const char * const ALU_R_8080[8] = {"ADD ","ADC ","SUB ","SBB ","ANA ","XRA ","ORA ","CMP "};
static const char * const ALU_I_8080[8] = {"ADI","ACI","SUI","SBI","ANI","XRI","ORI","CPI"};
static const char * const ROT_8080[8]   = {"RLC","RRC","RAL","RAR","DAA","CMA","STC","CMC"};

int disasm_one_8080(uint16_t addr, char *buf, size_t bufsz) {
    uint8_t op = mem_read(addr);

    /* The 12 Z80-only opcodes — render as a data byte. */
    switch (op) {
    case 0x08: case 0x10: case 0x18: case 0x20:
    case 0x28: case 0x30: case 0x38:
    case 0xCB: case 0xD9: case 0xDD: case 0xED: case 0xFD:
        snprintf(buf, bufsz, "DB %02X", op);
        return 1;
    }

    int x = op >> 6;
    int y = (op >> 3) & 7;
    int z = op & 7;
    int p = y >> 1;
    int q = y & 1;

    switch (x) {
    case 0:
        switch (z) {
        case 0:
            /* y=0 = NOP; y=1..7 here are the 0x08/10/18/20/28/30/38
             * Z80-only set, already handled above. */
            strcpy(buf, "NOP");
            return 1;
        case 1:
            if (q == 0) {
                uint16_t nn = (uint16_t)(mem_read((uint16_t)(addr+1)) |
                                         (mem_read((uint16_t)(addr+2)) << 8));
                snprintf(buf, bufsz, "LXI %s,%04X", RP_8080[p], nn);
                return 3;
            }
            snprintf(buf, bufsz, "DAD %s", RP_8080[p]);
            return 1;
        case 2:
            if (q == 0) {
                if (p == 0) { strcpy(buf, "STAX B"); return 1; }
                if (p == 1) { strcpy(buf, "STAX D"); return 1; }
                uint16_t nn = (uint16_t)(mem_read((uint16_t)(addr+1)) |
                                         (mem_read((uint16_t)(addr+2)) << 8));
                if (p == 2) { snprintf(buf, bufsz, "SHLD %04X", nn); return 3; }
                snprintf(buf, bufsz, "STA %04X", nn); return 3;
            }
            if (p == 0) { strcpy(buf, "LDAX B"); return 1; }
            if (p == 1) { strcpy(buf, "LDAX D"); return 1; }
            {
                uint16_t nn = (uint16_t)(mem_read((uint16_t)(addr+1)) |
                                         (mem_read((uint16_t)(addr+2)) << 8));
                if (p == 2) { snprintf(buf, bufsz, "LHLD %04X", nn); return 3; }
                snprintf(buf, bufsz, "LDA %04X", nn); return 3;
            }
        case 3:
            snprintf(buf, bufsz, q ? "DCX %s" : "INX %s", RP_8080[p]);
            return 1;
        case 4:
            snprintf(buf, bufsz, "INR %s", REG8_8080[y]);
            return 1;
        case 5:
            snprintf(buf, bufsz, "DCR %s", REG8_8080[y]);
            return 1;
        case 6:
            snprintf(buf, bufsz, "MVI %s,%02X", REG8_8080[y],
                     mem_read((uint16_t)(addr+1)));
            return 2;
        case 7:
            strcpy(buf, ROT_8080[y]);
            return 1;
        }
        break;

    case 1:
        if (op == 0x76) { strcpy(buf, "HLT"); return 1; }
        snprintf(buf, bufsz, "MOV %s,%s", REG8_8080[y], REG8_8080[z]);
        return 1;

    case 2:
        snprintf(buf, bufsz, "%s%s", ALU_R_8080[y], REG8_8080[z]);
        return 1;

    case 3:
        switch (z) {
        case 0:
            snprintf(buf, bufsz, "R%s", CC_8080[y]);
            return 1;
        case 1:
            if (q == 0) {
                snprintf(buf, bufsz, "POP %s", RP2_8080[p]);
                return 1;
            }
            /* p=1 (0xD9 EXX) was caught by the Z80-only check above. */
            if (p == 0) { strcpy(buf, "RET");  return 1; }
            if (p == 2) { strcpy(buf, "PCHL"); return 1; }
            if (p == 3) { strcpy(buf, "SPHL"); return 1; }
            break;
        case 2: {
            uint16_t nn = (uint16_t)(mem_read((uint16_t)(addr+1)) |
                                     (mem_read((uint16_t)(addr+2)) << 8));
            snprintf(buf, bufsz, "J%s %04X", CC_8080[y], nn);
            return 3;
        }
        case 3:
            switch (y) {
            case 0: {
                uint16_t nn = (uint16_t)(mem_read((uint16_t)(addr+1)) |
                                         (mem_read((uint16_t)(addr+2)) << 8));
                snprintf(buf, bufsz, "JMP %04X", nn);
                return 3;
            }
            /* y=1 (0xCB) Z80-only — caught above. */
            case 2:
                snprintf(buf, bufsz, "OUT %02X", mem_read((uint16_t)(addr+1)));
                return 2;
            case 3:
                snprintf(buf, bufsz, "IN %02X", mem_read((uint16_t)(addr+1)));
                return 2;
            case 4: strcpy(buf, "XTHL"); return 1;
            case 5: strcpy(buf, "XCHG"); return 1;
            case 6: strcpy(buf, "DI");   return 1;
            case 7: strcpy(buf, "EI");   return 1;
            }
            break;
        case 4: {
            uint16_t nn = (uint16_t)(mem_read((uint16_t)(addr+1)) |
                                     (mem_read((uint16_t)(addr+2)) << 8));
            snprintf(buf, bufsz, "C%s %04X", CC_8080[y], nn);
            return 3;
        }
        case 5:
            if (q == 0) {
                snprintf(buf, bufsz, "PUSH %s", RP2_8080[p]);
                return 1;
            }
            /* p=1,2,3 are 0xDD/0xED/0xFD Z80-only — caught above. */
            if (p == 0) {
                uint16_t nn = (uint16_t)(mem_read((uint16_t)(addr+1)) |
                                         (mem_read((uint16_t)(addr+2)) << 8));
                snprintf(buf, bufsz, "CALL %04X", nn);
                return 3;
            }
            break;
        case 6:
            snprintf(buf, bufsz, "%s %02X", ALU_I_8080[y],
                     mem_read((uint16_t)(addr+1)));
            return 2;
        case 7:
            snprintf(buf, bufsz, "RST %02X", y * 8);
            return 1;
        }
        break;
    }

    /* Unreachable — every documented 8080 opcode is covered. */
    snprintf(buf, bufsz, "DB %02X", op);
    return 1;
}

int disasm_one_personality(uint16_t addr, char *buf, size_t bufsz) {
    if (cpu_personality == PERS_8080) {
        return disasm_one_8080(addr, buf, bufsz);
    }
    return disasm_one(addr, buf, bufsz);
}
