#include "cpu.h"
#include "memory.h"
#include "io.h"
#include "trace.h"
#include <stdio.h>
#include <string.h>

/* ========================================================================
 * Zilog Z80 interpreter — full documented instruction set plus SLL and the
 * IXH/IXL/IYH/IYL halves. Not cycle-accurate, but T-state counts are
 * correct for documented opcodes so block ops and timing code behave.
 * ====================================================================== */

z80_t cpu;

/* ---- Flag bit layout (matches the F register) -------------------------- */
#define FS 0x80
#define FZ 0x40
#define FY 0x20
#define FH 0x10
#define FX 0x08
#define FP 0x04
#define FV 0x04   /* same bit, different meaning by instruction */
#define FN 0x02
#define FC 0x01

static uint8_t parity_tbl[256];
static int     parity_initialized = 0;

/* Warn-once bitmaps for unknown opcodes. */
static uint8_t seen_unk_main[32];
static uint8_t seen_unk_ed  [32];
static int mark_seen(uint8_t *bits, uint8_t op) {
    uint8_t m = (uint8_t)(1 << (op & 7));
    uint8_t *b = &bits[op >> 3];
    if (*b & m) return 0;
    *b |= m;
    return 1;
}
static void warn_unk(const char *group, uint8_t op, uint16_t pc) {
    fprintf(stderr, "[cpu] unknown %s opcode %02X at PC=%04X\n", group, op, pc);
    trace_printf("CPU unknown %s opcode %02X at PC=%04X", group, op, pc);
}

static void parity_init(void) {
    for (int i = 0; i < 256; i++) {
        int p = 1;
        for (int b = 0; b < 8; b++) if (i & (1 << b)) p ^= 1;
        parity_tbl[i] = p ? FP : 0;
    }
    parity_initialized = 1;
}

/* ---- Register-pair accessors ------------------------------------------ */
#define BC()  ((uint16_t)((cpu.b << 8) | cpu.c))
#define DE()  ((uint16_t)((cpu.d << 8) | cpu.e))
#define HL()  ((uint16_t)((cpu.h << 8) | cpu.l))
#define AF()  ((uint16_t)((cpu.a << 8) | cpu.f))

#define SET_BC(v) do { uint16_t _tv = (v); cpu.b = (uint8_t)(_tv >> 8); cpu.c = (uint8_t)_tv; } while (0)
#define SET_DE(v) do { uint16_t _tv = (v); cpu.d = (uint8_t)(_tv >> 8); cpu.e = (uint8_t)_tv; } while (0)
#define SET_HL(v) do { uint16_t _tv = (v); cpu.h = (uint8_t)(_tv >> 8); cpu.l = (uint8_t)_tv; } while (0)
#define SET_AF(v) do { uint16_t _tv = (v); cpu.a = (uint8_t)(_tv >> 8); cpu.f = (uint8_t)_tv; } while (0)

/* ---- Fetch + R-register refresh --------------------------------------- */
static inline void inc_r(void) { cpu.r = (cpu.r & 0x80) | ((cpu.r + 1) & 0x7F); }
static inline uint8_t  fetch8 (void) { return mem_read(cpu.pc++); }
static inline uint16_t fetch16(void) {
    uint16_t lo = fetch8();
    uint16_t hi = fetch8();
    return (uint16_t)(lo | (hi << 8));
}

/* ---- Stack helpers ---------------------------------------------------- */
static inline void push16(uint16_t v) { cpu.sp -= 2; mem_write16(cpu.sp, v); }
static inline uint16_t pop16 (void)   { uint16_t v = mem_read16(cpu.sp); cpu.sp += 2; return v; }

/* ---- Personality state ------------------------------------------------- *
 *
 * cpu_personality / cpu_trap_mode are updated by config_load on startup
 * and by the monitor's MODE command at runtime. cpu_trap_reason is set by
 * the trap path below when an 8080-mode TRAP fires; monitor consumes
 * and clears it. */
personality_t cpu_personality   = PERS_Z80;
trap_mode_t   cpu_trap_mode     = TRAP_NOP;
char          cpu_trap_reason[80] = {0};

/* The 12 opcodes the 8080 left undocumented but the Z80 redefined.
 * In 8080 mode we either NOP-and-advance or halt+trap depending on
 * cpu_trap_mode. */
static int z80_only_opcode(uint8_t op) {
    switch (op) {
    case 0x08: case 0x10: case 0x18: case 0x20:
    case 0x28: case 0x30: case 0x38:
    case 0xCB: case 0xD9: case 0xDD: case 0xED: case 0xFD:
        return 1;
    }
    return 0;
}

/* ---- Interrupt request state ------------------------------------------- *
 *
 * Pending flags + data byte set by cpu_irq()/cpu_nmi(); sampled at the
 * top of cpu_step(). See cpu.h for semantics.
 *
 * NB: the EI-delay nuance of real Z80 hardware (interrupts deferred
 * one instruction after EI to make `EI; RET` atomic) is NOT modeled.
 * The pattern that matters most — `EI; HALT` waking on next IRQ —
 * works anyway because IFF1 is set immediately by EI, and HALT is
 * the next instruction we execute, and the IRQ check at the start of
 * the cpu_step *after* HALT correctly fires. Add EI delay if anything
 * is observed to depend on it. */
static int     g_irq_pending = 0;
static uint8_t g_irq_data    = 0xFF;   /* default RST 38h on IM 0 */
static int     g_nmi_pending = 0;

void cpu_irq(uint8_t data) {
    g_irq_pending = 1;
    g_irq_data    = data;
}

/* 1 while an IRQ is raised but not yet taken by the CPU. Devices that
 * multiplex several interrupt sources onto the single line (the Cromemco
 * TU-ART) use this to hold off a new request until the last is serviced,
 * mirroring z80pack's int_int gate. */
int cpu_irq_pending(void) {
    return g_irq_pending;
}

void cpu_nmi(void) {
    g_nmi_pending = 1;
}

/* ---- 8-bit register access by 3-bit field (index 6 = (HL), caller-handled) */
static uint8_t* reg8(int idx) {
    switch (idx) {
    case 0: return &cpu.b;
    case 1: return &cpu.c;
    case 2: return &cpu.d;
    case 3: return &cpu.e;
    case 4: return &cpu.h;
    case 5: return &cpu.l;
    case 7: return &cpu.a;
    }
    return NULL;
}

/* 16-bit register pair by 2-bit field — rp=0:BC 1:DE 2:HL 3:SP */
static uint16_t get_rp(int rp) {
    switch (rp) {
    case 0: return BC();
    case 1: return DE();
    case 2: return HL();
    case 3: return cpu.sp;
    }
    return 0;
}
static void set_rp(int rp, uint16_t v) {
    switch (rp) {
    case 0: SET_BC(v); break;
    case 1: SET_DE(v); break;
    case 2: SET_HL(v); break;
    case 3: cpu.sp = v; break;
    }
}
/* rp2: 3 is AF instead of SP (for PUSH/POP) */
static uint16_t get_rp2(int rp) { return (rp == 3) ? AF() : get_rp(rp); }
static void     set_rp2(int rp, uint16_t v) { if (rp == 3) SET_AF(v); else set_rp(rp, v); }

/* ---- Condition codes by 3-bit field ----------------------------------- */
static int cc_true(int c) {
    switch (c) {
    case 0: return !(cpu.f & FZ);   /* NZ */
    case 1: return  (cpu.f & FZ) != 0;
    case 2: return !(cpu.f & FC);   /* NC */
    case 3: return  (cpu.f & FC) != 0;
    case 4: return !(cpu.f & FP);   /* PO */
    case 5: return  (cpu.f & FP) != 0;
    case 6: return !(cpu.f & FS);   /* P  */
    case 7: return  (cpu.f & FS) != 0;
    }
    return 0;
}

/* ====================================================================== */
/* Arithmetic / logical helpers — all set flags per the Z80 spec.         */
/* ====================================================================== */

static uint8_t add8(uint8_t a, uint8_t b, uint8_t cy) {
    uint16_t sum = (uint16_t)a + b + cy;
    uint8_t r = (uint8_t)sum;
    uint8_t f = r & (FS | FY | FX);
    if (r == 0) f |= FZ;
    if (((a & 0x0F) + (b & 0x0F) + cy) & 0x10) f |= FH;
    if ((~(a ^ b) & (a ^ r) & 0x80) != 0) f |= FV;
    if (sum & 0x100) f |= FC;
    cpu.f = f;
    return r;
}

static uint8_t sub8(uint8_t a, uint8_t b, uint8_t cy) {
    uint16_t diff = (uint16_t)a - b - cy;
    uint8_t r = (uint8_t)diff;
    uint8_t f = (r & (FS | FY | FX)) | FN;
    if (r == 0) f |= FZ;
    if (((a & 0x0F) - (b & 0x0F) - cy) & 0x10) f |= FH;
    if (((a ^ b) & (a ^ r) & 0x80) != 0) f |= FV;
    if (diff & 0x100) f |= FC;
    cpu.f = f;
    return r;
}

static uint8_t and8(uint8_t a, uint8_t b) {
    uint8_t r = a & b;
    uint8_t f = (r & (FS | FY | FX)) | FH | parity_tbl[r];
    if (r == 0) f |= FZ;
    cpu.f = f;
    return r;
}

static uint8_t or8(uint8_t a, uint8_t b) {
    uint8_t r = a | b;
    uint8_t f = (r & (FS | FY | FX)) | parity_tbl[r];
    if (r == 0) f |= FZ;
    cpu.f = f;
    return r;
}

static uint8_t xor8(uint8_t a, uint8_t b) {
    uint8_t r = a ^ b;
    uint8_t f = (r & (FS | FY | FX)) | parity_tbl[r];
    if (r == 0) f |= FZ;
    cpu.f = f;
    return r;
}

static void cp8(uint8_t a, uint8_t b) {
    uint16_t diff = (uint16_t)a - b;
    uint8_t r = (uint8_t)diff;
    uint8_t f = (r & FS) | FN | (b & (FY | FX));
    if (r == 0) f |= FZ;
    if (((a & 0x0F) - (b & 0x0F)) & 0x10) f |= FH;
    if (((a ^ b) & (a ^ r) & 0x80) != 0) f |= FV;
    if (diff & 0x100) f |= FC;
    cpu.f = f;
}

static uint8_t inc8(uint8_t v) {
    uint8_t r = (uint8_t)(v + 1);
    uint8_t f = (cpu.f & FC) | (r & (FS | FY | FX));
    if (r == 0) f |= FZ;
    if ((v & 0x0F) == 0x0F) f |= FH;
    if (r == 0x80) f |= FV;
    cpu.f = f;
    return r;
}

static uint8_t dec8(uint8_t v) {
    uint8_t r = (uint8_t)(v - 1);
    uint8_t f = (cpu.f & FC) | (r & (FS | FY | FX)) | FN;
    if (r == 0) f |= FZ;
    if ((v & 0x0F) == 0x00) f |= FH;
    if (r == 0x7F) f |= FV;
    cpu.f = f;
    return r;
}

/* 16-bit math */
static uint16_t add16(uint16_t a, uint16_t b) {
    uint32_t sum = (uint32_t)a + b;
    uint16_t r = (uint16_t)sum;
    uint8_t f = (cpu.f & (FS | FZ | FV));
    f |= ((r >> 8) & (FY | FX));
    if (((a & 0x0FFF) + (b & 0x0FFF)) & 0x1000) f |= FH;
    if (sum & 0x10000) f |= FC;
    cpu.f = f;
    return r;
}

static uint16_t adc16(uint16_t a, uint16_t b) {
    uint8_t cy = (cpu.f & FC) ? 1 : 0;
    uint32_t sum = (uint32_t)a + b + cy;
    uint16_t r = (uint16_t)sum;
    uint8_t f = 0;
    if (r & 0x8000) f |= FS;
    if (r == 0)     f |= FZ;
    if (((a & 0x0FFF) + (b & 0x0FFF) + cy) & 0x1000) f |= FH;
    if ((~(a ^ b) & (a ^ r) & 0x8000) != 0) f |= FV;
    if (sum & 0x10000) f |= FC;
    f |= ((r >> 8) & (FY | FX));
    cpu.f = f;
    return r;
}

static uint16_t sbc16(uint16_t a, uint16_t b) {
    uint8_t cy = (cpu.f & FC) ? 1 : 0;
    uint32_t diff = (uint32_t)a - b - cy;
    uint16_t r = (uint16_t)diff;
    uint8_t f = FN;
    if (r & 0x8000) f |= FS;
    if (r == 0)     f |= FZ;
    if (((a & 0x0FFF) - (b & 0x0FFF) - cy) & 0x1000) f |= FH;
    if (((a ^ b) & (a ^ r) & 0x8000) != 0) f |= FV;
    if (diff & 0x10000) f |= FC;
    f |= ((r >> 8) & (FY | FX));
    cpu.f = f;
    return r;
}

/* Accumulator rotates — flag-sparse forms (preserve S/Z/P/V) */
static void rlca(void) {
    uint8_t b7 = cpu.a >> 7;
    cpu.a = (uint8_t)((cpu.a << 1) | b7);
    cpu.f = (cpu.f & (FS | FZ | FV)) | (cpu.a & (FY | FX)) | (b7 ? FC : 0);
}
static void rrca(void) {
    uint8_t b0 = cpu.a & 1;
    cpu.a = (uint8_t)((cpu.a >> 1) | (b0 << 7));
    cpu.f = (cpu.f & (FS | FZ | FV)) | (cpu.a & (FY | FX)) | (b0 ? FC : 0);
}
static void rla(void) {
    uint8_t b7 = cpu.a >> 7;
    uint8_t cy = (cpu.f & FC) ? 1 : 0;
    cpu.a = (uint8_t)((cpu.a << 1) | cy);
    cpu.f = (cpu.f & (FS | FZ | FV)) | (cpu.a & (FY | FX)) | (b7 ? FC : 0);
}
static void rra(void) {
    uint8_t b0 = cpu.a & 1;
    uint8_t cy = (cpu.f & FC) ? 1 : 0;
    cpu.a = (uint8_t)((cpu.a >> 1) | (cy << 7));
    cpu.f = (cpu.f & (FS | FZ | FV)) | (cpu.a & (FY | FX)) | (b0 ? FC : 0);
}

/* Decimal adjust (Zilog algorithm — correct for both add and sub directions) */
static void daa(void) {
    uint8_t a = cpu.a;
    uint8_t adj = 0;
    uint8_t new_cy = 0;
    if ((cpu.f & FH) || (a & 0x0F) > 9) adj |= 0x06;
    if ((cpu.f & FC) || a > 0x99)       { adj |= 0x60; new_cy = 1; }
    uint8_t old = a;
    if (cpu.f & FN) a = (uint8_t)(a - adj);
    else            a = (uint8_t)(a + adj);
    uint8_t f = cpu.f & FN;
    f |= (a & (FS | FY | FX));
    if (a == 0) f |= FZ;
    if (new_cy)  f |= FC;
    /* H flag reflects whether a half-adjustment actually happened */
    if (cpu.f & FN) { if ((cpu.f & FH) && ((old & 0x0F) < 6)) f |= FH; }
    else            { if ((old & 0x0F) > 9)                   f |= FH; }
    f |= parity_tbl[a];
    cpu.a = a;
    cpu.f = f;
}

/* General rotates/shifts (CB-prefix forms) */
static uint8_t op_rlc(uint8_t v) {
    uint8_t b7 = v >> 7;
    uint8_t r = (uint8_t)((v << 1) | b7);
    cpu.f = (r & (FS | FY | FX)) | parity_tbl[r] | (b7 ? FC : 0) | (r == 0 ? FZ : 0);
    return r;
}
static uint8_t op_rrc(uint8_t v) {
    uint8_t b0 = v & 1;
    uint8_t r = (uint8_t)((v >> 1) | (b0 << 7));
    cpu.f = (r & (FS | FY | FX)) | parity_tbl[r] | (b0 ? FC : 0) | (r == 0 ? FZ : 0);
    return r;
}
static uint8_t op_rl(uint8_t v) {
    uint8_t b7 = v >> 7;
    uint8_t cy = (cpu.f & FC) ? 1 : 0;
    uint8_t r = (uint8_t)((v << 1) | cy);
    cpu.f = (r & (FS | FY | FX)) | parity_tbl[r] | (b7 ? FC : 0) | (r == 0 ? FZ : 0);
    return r;
}
static uint8_t op_rr(uint8_t v) {
    uint8_t b0 = v & 1;
    uint8_t cy = (cpu.f & FC) ? 1 : 0;
    uint8_t r = (uint8_t)((v >> 1) | (cy << 7));
    cpu.f = (r & (FS | FY | FX)) | parity_tbl[r] | (b0 ? FC : 0) | (r == 0 ? FZ : 0);
    return r;
}
static uint8_t op_sla(uint8_t v) {
    uint8_t b7 = v >> 7;
    uint8_t r = (uint8_t)(v << 1);
    cpu.f = (r & (FS | FY | FX)) | parity_tbl[r] | (b7 ? FC : 0) | (r == 0 ? FZ : 0);
    return r;
}
static uint8_t op_sra(uint8_t v) {
    uint8_t b0 = v & 1;
    uint8_t r = (uint8_t)((v >> 1) | (v & 0x80));
    cpu.f = (r & (FS | FY | FX)) | parity_tbl[r] | (b0 ? FC : 0) | (r == 0 ? FZ : 0);
    return r;
}
static uint8_t op_sll(uint8_t v) {   /* undocumented */
    uint8_t b7 = v >> 7;
    uint8_t r = (uint8_t)((v << 1) | 1);
    cpu.f = (r & (FS | FY | FX)) | parity_tbl[r] | (b7 ? FC : 0) | (r == 0 ? FZ : 0);
    return r;
}
static uint8_t op_srl(uint8_t v) {
    uint8_t b0 = v & 1;
    uint8_t r = (uint8_t)(v >> 1);
    cpu.f = (r & (FS | FY | FX)) | parity_tbl[r] | (b0 ? FC : 0) | (r == 0 ? FZ : 0);
    return r;
}

static void op_bit(int b, uint8_t v, uint8_t yx_src) {
    uint8_t bit = (uint8_t)(1 << b);
    uint8_t r = v & bit;
    uint8_t f = (cpu.f & FC) | FH;
    if (r == 0) f |= FZ | FP;
    if (b == 7 && r) f |= FS;
    f |= (yx_src & (FY | FX));
    cpu.f = f;
}

/* Forward decls for prefix dispatchers */
static int exec_cb(void);
static int exec_ed(void);
static int exec_xy(uint16_t *ireg);

/* ====================================================================== */
/* Main decode — unprefixed opcodes.                                       */
/* ====================================================================== */
int cpu_step(void) {
    if (!parity_initialized) parity_init();

    /* Interrupt sampling at the instruction boundary.
     *
     * NMI is non-maskable: always delivered if pending. Pushes PC,
     * IFF2 saves IFF1 (so RETN can restore it), IFF1 clears, vector
     * to 0x0066. Cost: 11 T-states. Wakes from HALT. */
    if (g_nmi_pending) {
        g_nmi_pending = 0;
        cpu.iff2 = cpu.iff1;
        cpu.iff1 = 0;
        cpu.halted = 0;
        push16(cpu.pc);
        cpu.pc = 0x0066;
        cpu.cycles += 11;
        return 11;
    }

    /* Maskable IRQ — delivered only when IFF1 is set. Pushes PC,
     * clears both IFFs, dispatches per cpu.im. Wakes from HALT. */
    if (g_irq_pending && cpu.iff1) {
        g_irq_pending = 0;
        cpu.iff1 = cpu.iff2 = 0;
        cpu.halted = 0;
        push16(cpu.pc);
        switch (cpu.im) {
        default:
        case 0:
            /* IM 0: device puts an opcode on the bus; CPU executes
             * it. The canonical use is RST n (opcodes 0xC7, 0xCF,
             * ..., 0xFF — pattern 11nnn111). We extract n*8 from a
             * RST-shaped opcode; anything else falls back to vector
             * 0x0038. Full IM 0 (executing arbitrary opcodes from
             * the IRQ data byte) isn't needed by anything we run. */
            if ((g_irq_data & 0xC7) == 0xC7) {
                cpu.pc = (uint16_t)(g_irq_data & 0x38);
            } else {
                cpu.pc = 0x0038;
            }
            cpu.cycles += 13;
            return 13;
        case 1:
            cpu.pc = 0x0038;
            cpu.cycles += 13;
            return 13;
        case 2: {
            /* Vector pointer = (I << 8) | data; read 16-bit target. */
            uint16_t vec = ((uint16_t)cpu.i << 8) | g_irq_data;
            uint16_t lo  = mem_read(vec);
            uint16_t hi  = mem_read((uint16_t)(vec + 1));
            cpu.pc = (uint16_t)(lo | (hi << 8));
            cpu.cycles += 19;
            return 19;
        }
        }
    }

    if (cpu.halted) {
        cpu.cycles += 4;
        return 4;
    }

    /* 8080 personality: peek the next opcode; if it's a Z80-only one,
     * either advance over it (NOP) or halt with a reason (TRAP). Done
     * before fetch8() so a TRAP leaves PC pointing at the offending
     * byte for the monitor's disassembly to land on. */
    if (cpu_personality == PERS_8080) {
        uint8_t peek = mem_read(cpu.pc);
        if (z80_only_opcode(peek)) {
            if (cpu_trap_mode == TRAP_TRAP) {
                snprintf(cpu_trap_reason, sizeof cpu_trap_reason,
                         "8080: Z80-only opcode %02X at %04X", peek, cpu.pc);
                cpu.halted = 1;
                cpu.cycles += 4;
                return 4;
            }
            /* NOP: consume the byte, 4 cycles, no other effect. */
            cpu.pc++;
            cpu.cycles += 4;
            return 4;
        }
    }

    uint8_t op = fetch8();
    inc_r();

    int t = 4;

    switch (op) {
    /* ---- 0x00-0x3F: misc, 16-bit loads, relative jumps, INC/DEC rp, etc. */
    case 0x00: break;                                           /* NOP */

    case 0x01: SET_BC(fetch16()); t = 10; break;                /* LD BC,nn */
    case 0x11: SET_DE(fetch16()); t = 10; break;                /* LD DE,nn */
    case 0x21: SET_HL(fetch16()); t = 10; break;                /* LD HL,nn */
    case 0x31: cpu.sp = fetch16(); t = 10; break;               /* LD SP,nn */

    case 0x02: mem_write(BC(), cpu.a); t = 7; break;            /* LD (BC),A */
    case 0x12: mem_write(DE(), cpu.a); t = 7; break;            /* LD (DE),A */
    case 0x0A: cpu.a = mem_read(BC()); t = 7; break;            /* LD A,(BC) */
    case 0x1A: cpu.a = mem_read(DE()); t = 7; break;            /* LD A,(DE) */

    case 0x22: { uint16_t a = fetch16(); mem_write16(a, HL()); t = 16; break; } /* LD (nn),HL */
    case 0x2A: { uint16_t a = fetch16(); SET_HL(mem_read16(a)); t = 16; break; } /* LD HL,(nn) */
    case 0x32: { uint16_t a = fetch16(); mem_write(a, cpu.a); t = 13; break; } /* LD (nn),A */
    case 0x3A: { uint16_t a = fetch16(); cpu.a = mem_read(a); t = 13; break; } /* LD A,(nn) */

    case 0x03: SET_BC(BC() + 1); t = 6; break;                  /* INC BC */
    case 0x13: SET_DE(DE() + 1); t = 6; break;                  /* INC DE */
    case 0x23: SET_HL(HL() + 1); t = 6; break;                  /* INC HL */
    case 0x33: cpu.sp++;         t = 6; break;                  /* INC SP */
    case 0x0B: SET_BC(BC() - 1); t = 6; break;                  /* DEC BC */
    case 0x1B: SET_DE(DE() - 1); t = 6; break;                  /* DEC DE */
    case 0x2B: SET_HL(HL() - 1); t = 6; break;                  /* DEC HL */
    case 0x3B: cpu.sp--;         t = 6; break;                  /* DEC SP */

    case 0x09: SET_HL(add16(HL(), BC())); t = 11; break;        /* ADD HL,BC */
    case 0x19: SET_HL(add16(HL(), DE())); t = 11; break;        /* ADD HL,DE */
    case 0x29: SET_HL(add16(HL(), HL())); t = 11; break;        /* ADD HL,HL */
    case 0x39: SET_HL(add16(HL(), cpu.sp)); t = 11; break;      /* ADD HL,SP */

    /* INC r / DEC r for r=B,C,D,E,H,L,A (NOT (HL); 34/35 handled below) */
    case 0x04: cpu.b = inc8(cpu.b); break;
    case 0x0C: cpu.c = inc8(cpu.c); break;
    case 0x14: cpu.d = inc8(cpu.d); break;
    case 0x1C: cpu.e = inc8(cpu.e); break;
    case 0x24: cpu.h = inc8(cpu.h); break;
    case 0x2C: cpu.l = inc8(cpu.l); break;
    case 0x3C: cpu.a = inc8(cpu.a); break;
    case 0x05: cpu.b = dec8(cpu.b); break;
    case 0x0D: cpu.c = dec8(cpu.c); break;
    case 0x15: cpu.d = dec8(cpu.d); break;
    case 0x1D: cpu.e = dec8(cpu.e); break;
    case 0x25: cpu.h = dec8(cpu.h); break;
    case 0x2D: cpu.l = dec8(cpu.l); break;
    case 0x3D: cpu.a = dec8(cpu.a); break;

    case 0x34: { uint16_t a = HL(); mem_write(a, inc8(mem_read(a))); t = 11; break; } /* INC (HL) */
    case 0x35: { uint16_t a = HL(); mem_write(a, dec8(mem_read(a))); t = 11; break; } /* DEC (HL) */

    /* LD r,n */
    case 0x06: cpu.b = fetch8(); t = 7; break;
    case 0x0E: cpu.c = fetch8(); t = 7; break;
    case 0x16: cpu.d = fetch8(); t = 7; break;
    case 0x1E: cpu.e = fetch8(); t = 7; break;
    case 0x26: cpu.h = fetch8(); t = 7; break;
    case 0x2E: cpu.l = fetch8(); t = 7; break;
    case 0x3E: cpu.a = fetch8(); t = 7; break;
    case 0x36: mem_write(HL(), fetch8()); t = 10; break;        /* LD (HL),n */

    case 0x07: rlca(); break;
    case 0x0F: rrca(); break;
    case 0x17: rla();  break;
    case 0x1F: rra();  break;
    case 0x27: daa();  break;
    case 0x2F: cpu.a = ~cpu.a;                                  /* CPL */
               cpu.f = (cpu.f & (FS | FZ | FP | FC)) | FH | FN | (cpu.a & (FY | FX));
               break;
    case 0x37: cpu.f = (cpu.f & (FS | FZ | FP)) | FC | (cpu.a & (FY | FX)); break; /* SCF */
    case 0x3F: { uint8_t c = (cpu.f & FC) ? 1 : 0;                                 /* CCF */
                 cpu.f = (cpu.f & (FS | FZ | FP)) | (c ? FH : FC) | (cpu.a & (FY | FX)); break; }

    case 0x08: { uint16_t t16 = AF();                                                /* EX AF,AF' */
                 SET_AF(((uint16_t)cpu.a_ << 8) | cpu.f_);
                 cpu.a_ = (uint8_t)(t16 >> 8); cpu.f_ = (uint8_t)t16; t = 4; break; }
    case 0xD9: { uint16_t tb = BC(), td = DE(), th = HL();                           /* EXX */
                 SET_BC(((uint16_t)cpu.b_ << 8) | cpu.c_);
                 SET_DE(((uint16_t)cpu.d_ << 8) | cpu.e_);
                 SET_HL(((uint16_t)cpu.h_ << 8) | cpu.l_);
                 cpu.b_ = (uint8_t)(tb >> 8); cpu.c_ = (uint8_t)tb;
                 cpu.d_ = (uint8_t)(td >> 8); cpu.e_ = (uint8_t)td;
                 cpu.h_ = (uint8_t)(th >> 8); cpu.l_ = (uint8_t)th;
                 t = 4; break; }

    /* JR d / JR cc,d / DJNZ d */
    case 0x18: { int8_t d = (int8_t)fetch8(); cpu.pc = (uint16_t)(cpu.pc + d); t = 12; break; }
    case 0x20: { int8_t d = (int8_t)fetch8(); if (!(cpu.f & FZ)) { cpu.pc = (uint16_t)(cpu.pc + d); t = 12; } else t = 7; break; }
    case 0x28: { int8_t d = (int8_t)fetch8(); if  (cpu.f & FZ)  { cpu.pc = (uint16_t)(cpu.pc + d); t = 12; } else t = 7; break; }
    case 0x30: { int8_t d = (int8_t)fetch8(); if (!(cpu.f & FC)) { cpu.pc = (uint16_t)(cpu.pc + d); t = 12; } else t = 7; break; }
    case 0x38: { int8_t d = (int8_t)fetch8(); if  (cpu.f & FC)  { cpu.pc = (uint16_t)(cpu.pc + d); t = 12; } else t = 7; break; }
    case 0x10: { int8_t d = (int8_t)fetch8(); cpu.b--;
                 if (cpu.b != 0) { cpu.pc = (uint16_t)(cpu.pc + d); t = 13; } else t = 8; break; }

    /* ---- 0x40-0x7F: LD r,r' (with 0x76 = HALT) -------------------------- */
    case 0x76: cpu.halted = 1; cpu.pc--; break;                 /* HALT */

    /* ---- 0x80-0xBF: 8-bit ALU r or (HL) --------------------------------- */

    /* ---- 0xC0-0xFF: RET cc, POP, JP cc, IN/OUT, prefixes, etc. ---------- */
    case 0xC3: cpu.pc = fetch16(); t = 10; break;               /* JP nn */
    case 0xC2: { uint16_t a = fetch16(); if (!(cpu.f & FZ)) cpu.pc = a; t = 10; break; }
    case 0xCA: { uint16_t a = fetch16(); if  (cpu.f & FZ)  cpu.pc = a; t = 10; break; }
    case 0xD2: { uint16_t a = fetch16(); if (!(cpu.f & FC)) cpu.pc = a; t = 10; break; }
    case 0xDA: { uint16_t a = fetch16(); if  (cpu.f & FC)  cpu.pc = a; t = 10; break; }
    case 0xE2: { uint16_t a = fetch16(); if (!(cpu.f & FP)) cpu.pc = a; t = 10; break; }
    case 0xEA: { uint16_t a = fetch16(); if  (cpu.f & FP)  cpu.pc = a; t = 10; break; }
    case 0xF2: { uint16_t a = fetch16(); if (!(cpu.f & FS)) cpu.pc = a; t = 10; break; }
    case 0xFA: { uint16_t a = fetch16(); if  (cpu.f & FS)  cpu.pc = a; t = 10; break; }
    case 0xE9: cpu.pc = HL(); t = 4; break;                     /* JP (HL) */

    case 0xCD: { uint16_t a = fetch16(); push16(cpu.pc); cpu.pc = a; t = 17; break; } /* CALL nn */
    case 0xC4: { uint16_t a = fetch16(); if (!(cpu.f & FZ)) { push16(cpu.pc); cpu.pc = a; t = 17; } else t = 10; break; }
    case 0xCC: { uint16_t a = fetch16(); if  (cpu.f & FZ)  { push16(cpu.pc); cpu.pc = a; t = 17; } else t = 10; break; }
    case 0xD4: { uint16_t a = fetch16(); if (!(cpu.f & FC)) { push16(cpu.pc); cpu.pc = a; t = 17; } else t = 10; break; }
    case 0xDC: { uint16_t a = fetch16(); if  (cpu.f & FC)  { push16(cpu.pc); cpu.pc = a; t = 17; } else t = 10; break; }
    case 0xE4: { uint16_t a = fetch16(); if (!(cpu.f & FP)) { push16(cpu.pc); cpu.pc = a; t = 17; } else t = 10; break; }
    case 0xEC: { uint16_t a = fetch16(); if  (cpu.f & FP)  { push16(cpu.pc); cpu.pc = a; t = 17; } else t = 10; break; }
    case 0xF4: { uint16_t a = fetch16(); if (!(cpu.f & FS)) { push16(cpu.pc); cpu.pc = a; t = 17; } else t = 10; break; }
    case 0xFC: { uint16_t a = fetch16(); if  (cpu.f & FS)  { push16(cpu.pc); cpu.pc = a; t = 17; } else t = 10; break; }

    case 0xC9: cpu.pc = pop16(); t = 10; break;                 /* RET */
    case 0xC0: if (!(cpu.f & FZ)) { cpu.pc = pop16(); t = 11; } else t = 5; break;
    case 0xC8: if  (cpu.f & FZ)  { cpu.pc = pop16(); t = 11; } else t = 5; break;
    case 0xD0: if (!(cpu.f & FC)) { cpu.pc = pop16(); t = 11; } else t = 5; break;
    case 0xD8: if  (cpu.f & FC)  { cpu.pc = pop16(); t = 11; } else t = 5; break;
    case 0xE0: if (!(cpu.f & FP)) { cpu.pc = pop16(); t = 11; } else t = 5; break;
    case 0xE8: if  (cpu.f & FP)  { cpu.pc = pop16(); t = 11; } else t = 5; break;
    case 0xF0: if (!(cpu.f & FS)) { cpu.pc = pop16(); t = 11; } else t = 5; break;
    case 0xF8: if  (cpu.f & FS)  { cpu.pc = pop16(); t = 11; } else t = 5; break;

    case 0xC7: push16(cpu.pc); cpu.pc = 0x00; t = 11; break;    /* RST 00H */
    case 0xCF: push16(cpu.pc); cpu.pc = 0x08; t = 11; break;
    case 0xD7: push16(cpu.pc); cpu.pc = 0x10; t = 11; break;
    case 0xDF: push16(cpu.pc); cpu.pc = 0x18; t = 11; break;
    case 0xE7: push16(cpu.pc); cpu.pc = 0x20; t = 11; break;
    case 0xEF: push16(cpu.pc); cpu.pc = 0x28; t = 11; break;
    case 0xF7: push16(cpu.pc); cpu.pc = 0x30; t = 11; break;
    case 0xFF: push16(cpu.pc); cpu.pc = 0x38; t = 11; break;

    case 0xC1: SET_BC(pop16()); t = 10; break;                  /* POP BC */
    case 0xD1: SET_DE(pop16()); t = 10; break;
    case 0xE1: SET_HL(pop16()); t = 10; break;
    case 0xF1: SET_AF(pop16()); t = 10; break;
    case 0xC5: push16(BC()); t = 11; break;                     /* PUSH BC */
    case 0xD5: push16(DE()); t = 11; break;
    case 0xE5: push16(HL()); t = 11; break;
    case 0xF5: push16(AF()); t = 11; break;

    case 0xEB: { uint16_t t16 = DE(); SET_DE(HL()); SET_HL(t16); t = 4; break; } /* EX DE,HL */
    case 0xE3: { uint16_t t16 = mem_read16(cpu.sp); mem_write16(cpu.sp, HL()); SET_HL(t16); t = 19; break; } /* EX (SP),HL */

    case 0xF9: cpu.sp = HL(); t = 6; break;                     /* LD SP,HL */

    case 0xF3: cpu.iff1 = cpu.iff2 = 0; t = 4; break;           /* DI */
    case 0xFB: cpu.iff1 = cpu.iff2 = 1; t = 4; break;           /* EI (immediate; no interrupt source emulated) */

    /* Immediate-operand ALU */
    case 0xC6: cpu.a = add8(cpu.a, fetch8(), 0); t = 7; break;
    case 0xCE: cpu.a = add8(cpu.a, fetch8(), (cpu.f & FC) ? 1 : 0); t = 7; break;
    case 0xD6: cpu.a = sub8(cpu.a, fetch8(), 0); t = 7; break;
    case 0xDE: cpu.a = sub8(cpu.a, fetch8(), (cpu.f & FC) ? 1 : 0); t = 7; break;
    case 0xE6: cpu.a = and8(cpu.a, fetch8()); t = 7; break;
    case 0xEE: cpu.a = xor8(cpu.a, fetch8()); t = 7; break;
    case 0xF6: cpu.a = or8 (cpu.a, fetch8()); t = 7; break;
    case 0xFE: cp8(cpu.a, fetch8());          t = 7; break;

    case 0xD3: { uint8_t p = fetch8(); io_out(p, cpu.a); t = 11 + g_io_wait_states; break; }  /* OUT (n),A */
    case 0xDB: { uint8_t p = fetch8(); cpu.a = io_in(p); t = 11 + g_io_wait_states; break; }  /* IN A,(n) */

    case 0xCB: t = exec_cb(); break;
    case 0xED: t = exec_ed(); break;
    case 0xDD: t = exec_xy(&cpu.ix); break;
    case 0xFD: t = exec_xy(&cpu.iy); break;

    default:
        /* LD r,r' range 0x40-0x7F and ALU range 0x80-0xBF: handle by pattern */
        if ((op & 0xC0) == 0x40) {
            /* LD r,r'  (0x76 HALT already handled above) */
            int y = (op >> 3) & 7;
            int z = op & 7;
            uint8_t v = (z == 6) ? mem_read(HL()) : *reg8(z);
            if (y == 6) { mem_write(HL(), v); t = 7; }
            else { *reg8(y) = v; t = (z == 6) ? 7 : 4; }
        } else if ((op & 0xC0) == 0x80) {
            int g = (op >> 3) & 7;  /* 0:ADD 1:ADC 2:SUB 3:SBC 4:AND 5:XOR 6:OR 7:CP */
            int z = op & 7;
            uint8_t v = (z == 6) ? mem_read(HL()) : *reg8(z);
            uint8_t cy = (cpu.f & FC) ? 1 : 0;
            switch (g) {
            case 0: cpu.a = add8(cpu.a, v, 0); break;
            case 1: cpu.a = add8(cpu.a, v, cy); break;
            case 2: cpu.a = sub8(cpu.a, v, 0); break;
            case 3: cpu.a = sub8(cpu.a, v, cy); break;
            case 4: cpu.a = and8(cpu.a, v); break;
            case 5: cpu.a = xor8(cpu.a, v); break;
            case 6: cpu.a = or8 (cpu.a, v); break;
            case 7: cp8 (cpu.a, v); break;
            }
            t = (z == 6) ? 7 : 4;
        } else {
            /* Should be exhaustive; treat as NOP and continue. */
            if (mark_seen(seen_unk_main, op)) warn_unk("main", op, (uint16_t)(cpu.pc - 1));
            t = 4;
        }
        break;
    }

    cpu.cycles += t;
    return t;
}

/* ====================================================================== */
/* CB prefix — bit ops and general rotates/shifts on r or (HL).            */
/* ====================================================================== */
static int exec_cb(void) {
    uint8_t op = fetch8();
    inc_r();
    int z = op & 7;
    int op_kind = (op >> 6) & 3;   /* 0=rot/shift, 1=BIT, 2=RES, 3=SET */
    int y = (op >> 3) & 7;         /* rot-select or bit number */

    uint16_t a = HL();
    uint8_t v = (z == 6) ? mem_read(a) : *reg8(z);
    uint8_t r = v;
    int t = (z == 6) ? 15 : 8;

    if (op_kind == 0) {
        switch (y) {
        case 0: r = op_rlc(v); break;
        case 1: r = op_rrc(v); break;
        case 2: r = op_rl (v); break;
        case 3: r = op_rr (v); break;
        case 4: r = op_sla(v); break;
        case 5: r = op_sra(v); break;
        case 6: r = op_sll(v); break;   /* undocumented */
        case 7: r = op_srl(v); break;
        }
    } else if (op_kind == 1) {
        /* BIT y,r/(HL) — no write-back */
        uint8_t yx_src = (z == 6) ? (uint8_t)(a >> 8) : v;  /* close-enough for MEMPTR */
        op_bit(y, v, yx_src);
        if (z == 6) t = 12;
        return t;
    } else if (op_kind == 2) {
        r = (uint8_t)(v & ~(1 << y));   /* RES */
    } else {
        r = (uint8_t)(v | (1 << y));    /* SET */
    }

    if (z == 6) mem_write(a, r);
    else        *reg8(z) = r;
    return t;
}

/* ====================================================================== */
/* ED prefix — block ops, extended loads, NEG, RETI/RETN, IM, etc.         */
/* ====================================================================== */
static int exec_ed(void) {
    uint8_t op = fetch8();
    inc_r();

    switch (op) {
    /* IN r,(C) / OUT (C),r / IN (C). g_io_wait_states is updated by
     * io_in / io_out; cards that need a settling delay (D+7A analog
     * ports) bump it via io_add_wait inside their port_in/port_out. */
    case 0x40: cpu.b = io_in(cpu.c); cpu.f = (cpu.f & FC) | (cpu.b & (FS | FY | FX)) | parity_tbl[cpu.b] | (cpu.b == 0 ? FZ : 0); return 12 + g_io_wait_states;
    case 0x48: cpu.c = io_in(cpu.c); cpu.f = (cpu.f & FC) | (cpu.c & (FS | FY | FX)) | parity_tbl[cpu.c] | (cpu.c == 0 ? FZ : 0); return 12 + g_io_wait_states;
    case 0x50: cpu.d = io_in(cpu.c); cpu.f = (cpu.f & FC) | (cpu.d & (FS | FY | FX)) | parity_tbl[cpu.d] | (cpu.d == 0 ? FZ : 0); return 12 + g_io_wait_states;
    case 0x58: cpu.e = io_in(cpu.c); cpu.f = (cpu.f & FC) | (cpu.e & (FS | FY | FX)) | parity_tbl[cpu.e] | (cpu.e == 0 ? FZ : 0); return 12 + g_io_wait_states;
    case 0x60: cpu.h = io_in(cpu.c); cpu.f = (cpu.f & FC) | (cpu.h & (FS | FY | FX)) | parity_tbl[cpu.h] | (cpu.h == 0 ? FZ : 0); return 12 + g_io_wait_states;
    case 0x68: cpu.l = io_in(cpu.c); cpu.f = (cpu.f & FC) | (cpu.l & (FS | FY | FX)) | parity_tbl[cpu.l] | (cpu.l == 0 ? FZ : 0); return 12 + g_io_wait_states;
    case 0x70: { uint8_t v = io_in(cpu.c); cpu.f = (cpu.f & FC) | (v & (FS | FY | FX)) | parity_tbl[v] | (v == 0 ? FZ : 0); return 12 + g_io_wait_states; }
    case 0x78: cpu.a = io_in(cpu.c); cpu.f = (cpu.f & FC) | (cpu.a & (FS | FY | FX)) | parity_tbl[cpu.a] | (cpu.a == 0 ? FZ : 0); return 12 + g_io_wait_states;

    case 0x41: io_out(cpu.c, cpu.b); return 12 + g_io_wait_states;
    case 0x49: io_out(cpu.c, cpu.c); return 12 + g_io_wait_states;
    case 0x51: io_out(cpu.c, cpu.d); return 12 + g_io_wait_states;
    case 0x59: io_out(cpu.c, cpu.e); return 12 + g_io_wait_states;
    case 0x61: io_out(cpu.c, cpu.h); return 12 + g_io_wait_states;
    case 0x69: io_out(cpu.c, cpu.l); return 12 + g_io_wait_states;
    case 0x71: io_out(cpu.c, 0);     return 12 + g_io_wait_states;   /* OUT (C),0 undocumented */
    case 0x79: io_out(cpu.c, cpu.a); return 12 + g_io_wait_states;

    /* SBC/ADC HL,rr */
    case 0x42: SET_HL(sbc16(HL(), BC()));    return 15;
    case 0x52: SET_HL(sbc16(HL(), DE()));    return 15;
    case 0x62: SET_HL(sbc16(HL(), HL()));    return 15;
    case 0x72: SET_HL(sbc16(HL(), cpu.sp));  return 15;
    case 0x4A: SET_HL(adc16(HL(), BC()));    return 15;
    case 0x5A: SET_HL(adc16(HL(), DE()));    return 15;
    case 0x6A: SET_HL(adc16(HL(), HL()));    return 15;
    case 0x7A: SET_HL(adc16(HL(), cpu.sp));  return 15;

    /* LD (nn),rr / LD rr,(nn) */
    case 0x43: { uint16_t a = fetch16(); mem_write16(a, BC()); return 20; }
    case 0x53: { uint16_t a = fetch16(); mem_write16(a, DE()); return 20; }
    case 0x63: { uint16_t a = fetch16(); mem_write16(a, HL()); return 20; }  /* official ED form */
    case 0x73: { uint16_t a = fetch16(); mem_write16(a, cpu.sp); return 20; }
    case 0x4B: { uint16_t a = fetch16(); SET_BC(mem_read16(a)); return 20; }
    case 0x5B: { uint16_t a = fetch16(); SET_DE(mem_read16(a)); return 20; }
    case 0x6B: { uint16_t a = fetch16(); SET_HL(mem_read16(a)); return 20; }
    case 0x7B: { uint16_t a = fetch16(); cpu.sp = mem_read16(a); return 20; }

    /* NEG (0x44, and aliases 0x4C, 0x54, 0x5C, 0x64, 0x6C, 0x74, 0x7C) */
    case 0x44: case 0x4C: case 0x54: case 0x5C:
    case 0x64: case 0x6C: case 0x74: case 0x7C:
        cpu.a = sub8(0, cpu.a, 0);
        return 8;

    /* RETN / RETI — identical to RET here; peripherals aren't emulated */
    case 0x45: case 0x55: case 0x65: case 0x75:  /* RETN */
    case 0x4D: case 0x5D: case 0x6D: case 0x7D:  /* RETI */
        cpu.iff1 = cpu.iff2;
        cpu.pc = pop16();
        return 14;

    case 0x46: case 0x4E: case 0x66: case 0x6E: cpu.im = 0; return 8;  /* IM 0 */
    case 0x56: case 0x76:                          cpu.im = 1; return 8;  /* IM 1 */
    case 0x5E: case 0x7E:                          cpu.im = 2; return 8;  /* IM 2 */

    /* LD I,A / LD R,A / LD A,I / LD A,R */
    case 0x47: cpu.i = cpu.a; return 9;
    case 0x4F: cpu.r = cpu.a; return 9;
    case 0x57: cpu.a = cpu.i;
               cpu.f = (cpu.f & FC) | (cpu.a & (FS | FY | FX)) | (cpu.a == 0 ? FZ : 0) | (cpu.iff2 ? FV : 0);
               return 9;
    case 0x5F: cpu.a = cpu.r;
               cpu.f = (cpu.f & FC) | (cpu.a & (FS | FY | FX)) | (cpu.a == 0 ? FZ : 0) | (cpu.iff2 ? FV : 0);
               return 9;

    /* RRD / RLD */
    case 0x67: { uint8_t m = mem_read(HL());
                 uint8_t new_m = (uint8_t)(((cpu.a & 0x0F) << 4) | (m >> 4));
                 cpu.a = (uint8_t)((cpu.a & 0xF0) | (m & 0x0F));
                 mem_write(HL(), new_m);
                 cpu.f = (cpu.f & FC) | (cpu.a & (FS | FY | FX)) | parity_tbl[cpu.a] | (cpu.a == 0 ? FZ : 0);
                 return 18; }
    case 0x6F: { uint8_t m = mem_read(HL());
                 uint8_t new_m = (uint8_t)(((m & 0x0F) << 4) | (cpu.a & 0x0F));
                 cpu.a = (uint8_t)((cpu.a & 0xF0) | (m >> 4));
                 mem_write(HL(), new_m);
                 cpu.f = (cpu.f & FC) | (cpu.a & (FS | FY | FX)) | parity_tbl[cpu.a] | (cpu.a == 0 ? FZ : 0);
                 return 18; }

    /* Block ops: implemented as "one iteration per step" with PC-backup
     * for the R-suffixed forms, which correctly interleaves with interrupts
     * (if we ever wire them up) and keeps cycle accounting simple. */
    case 0xA0: { /* LDI */
        uint8_t v = mem_read(HL());
        mem_write(DE(), v);
        SET_HL(HL() + 1);
        SET_DE(DE() + 1);
        SET_BC(BC() - 1);
        cpu.f = (cpu.f & (FS | FZ | FC)) | (BC() ? FV : 0);
        return 16;
    }
    case 0xA8: { /* LDD */
        uint8_t v = mem_read(HL());
        mem_write(DE(), v);
        SET_HL(HL() - 1);
        SET_DE(DE() - 1);
        SET_BC(BC() - 1);
        cpu.f = (cpu.f & (FS | FZ | FC)) | (BC() ? FV : 0);
        return 16;
    }
    case 0xB0: { /* LDIR */
        uint8_t v = mem_read(HL());
        mem_write(DE(), v);
        SET_HL(HL() + 1);
        SET_DE(DE() + 1);
        SET_BC(BC() - 1);
        if (BC() != 0) { cpu.pc -= 2; cpu.f |= FV; return 21; }
        cpu.f = (cpu.f & (FS | FZ | FC));
        return 16;
    }
    case 0xB8: { /* LDDR */
        uint8_t v = mem_read(HL());
        mem_write(DE(), v);
        SET_HL(HL() - 1);
        SET_DE(DE() - 1);
        SET_BC(BC() - 1);
        if (BC() != 0) { cpu.pc -= 2; cpu.f |= FV; return 21; }
        cpu.f = (cpu.f & (FS | FZ | FC));
        return 16;
    }
    case 0xA1: { /* CPI */
        uint8_t m = mem_read(HL());
        uint8_t r = (uint8_t)(cpu.a - m);
        SET_HL(HL() + 1);
        SET_BC(BC() - 1);
        uint8_t f = (cpu.f & FC) | FN;
        if (r == 0) f |= FZ;
        if (r & 0x80) f |= FS;
        if (((cpu.a & 0x0F) - (m & 0x0F)) & 0x10) f |= FH;
        if (BC() != 0) f |= FV;
        cpu.f = f;
        return 16;
    }
    case 0xA9: { /* CPD */
        uint8_t m = mem_read(HL());
        uint8_t r = (uint8_t)(cpu.a - m);
        SET_HL(HL() - 1);
        SET_BC(BC() - 1);
        uint8_t f = (cpu.f & FC) | FN;
        if (r == 0) f |= FZ;
        if (r & 0x80) f |= FS;
        if (((cpu.a & 0x0F) - (m & 0x0F)) & 0x10) f |= FH;
        if (BC() != 0) f |= FV;
        cpu.f = f;
        return 16;
    }
    case 0xB1: { /* CPIR */
        uint8_t m = mem_read(HL());
        uint8_t r = (uint8_t)(cpu.a - m);
        SET_HL(HL() + 1);
        SET_BC(BC() - 1);
        uint8_t f = (cpu.f & FC) | FN;
        if (r == 0) f |= FZ;
        if (r & 0x80) f |= FS;
        if (((cpu.a & 0x0F) - (m & 0x0F)) & 0x10) f |= FH;
        if (BC() != 0) f |= FV;
        cpu.f = f;
        if (BC() != 0 && r != 0) { cpu.pc -= 2; return 21; }
        return 16;
    }
    case 0xB9: { /* CPDR */
        uint8_t m = mem_read(HL());
        uint8_t r = (uint8_t)(cpu.a - m);
        SET_HL(HL() - 1);
        SET_BC(BC() - 1);
        uint8_t f = (cpu.f & FC) | FN;
        if (r == 0) f |= FZ;
        if (r & 0x80) f |= FS;
        if (((cpu.a & 0x0F) - (m & 0x0F)) & 0x10) f |= FH;
        if (BC() != 0) f |= FV;
        cpu.f = f;
        if (BC() != 0 && r != 0) { cpu.pc -= 2; return 21; }
        return 16;
    }

    /* Block I/O. Capture g_io_wait_states right after the io_in/
     * io_out call so the wait count survives the surrounding
     * bookkeeping and gets included in the returned cycle count. */
    case 0xA2: { /* INI */
        uint8_t v = io_in(cpu.c);
        int w = g_io_wait_states;
        mem_write(HL(), v);
        cpu.b--;
        SET_HL(HL() + 1);
        cpu.f = (cpu.b == 0 ? FZ : 0) | FN;
        return 16 + w;
    }
    case 0xAA: { /* IND */
        uint8_t v = io_in(cpu.c);
        int w = g_io_wait_states;
        mem_write(HL(), v);
        cpu.b--;
        SET_HL(HL() - 1);
        cpu.f = (cpu.b == 0 ? FZ : 0) | FN;
        return 16 + w;
    }
    case 0xB2: { /* INIR */
        uint8_t v = io_in(cpu.c);
        int w = g_io_wait_states;
        mem_write(HL(), v);
        cpu.b--;
        SET_HL(HL() + 1);
        cpu.f = FZ | FN;
        if (cpu.b != 0) { cpu.pc -= 2; cpu.f &= ~FZ; return 21 + w; }
        (void)v;
        return 16 + w;
    }
    case 0xBA: { /* INDR */
        uint8_t v = io_in(cpu.c);
        int w = g_io_wait_states;
        mem_write(HL(), v);
        cpu.b--;
        SET_HL(HL() - 1);
        cpu.f = FZ | FN;
        if (cpu.b != 0) { cpu.pc -= 2; cpu.f &= ~FZ; return 21 + w; }
        (void)v;
        return 16 + w;
    }
    case 0xA3: { /* OUTI */
        uint8_t v = mem_read(HL());
        io_out(cpu.c, v);
        int w = g_io_wait_states;
        cpu.b--;
        SET_HL(HL() + 1);
        cpu.f = (cpu.b == 0 ? FZ : 0) | FN;
        return 16 + w;
    }
    case 0xAB: { /* OUTD */
        uint8_t v = mem_read(HL());
        io_out(cpu.c, v);
        int w = g_io_wait_states;
        cpu.b--;
        SET_HL(HL() - 1);
        cpu.f = (cpu.b == 0 ? FZ : 0) | FN;
        return 16 + w;
    }
    case 0xB3: { /* OTIR */
        uint8_t v = mem_read(HL());
        io_out(cpu.c, v);
        int w = g_io_wait_states;
        cpu.b--;
        SET_HL(HL() + 1);
        cpu.f = FZ | FN;
        if (cpu.b != 0) { cpu.pc -= 2; cpu.f &= ~FZ; return 21 + w; }
        return 16 + w;
    }
    case 0xBB: { /* OTDR */
        uint8_t v = mem_read(HL());
        io_out(cpu.c, v);
        int w = g_io_wait_states;
        cpu.b--;
        SET_HL(HL() - 1);
        cpu.f = FZ | FN;
        if (cpu.b != 0) { cpu.pc -= 2; cpu.f &= ~FZ; return 21 + w; }
        return 16 + w;
    }

    default:
        /* Unimplemented/reserved ED opcode — Zilog hardware NOPs (8 T-states).
         * Warn once so unusual guest software is visible. */
        if (mark_seen(seen_unk_ed, op)) warn_unk("ED", op, (uint16_t)(cpu.pc - 2));
        return 8;
    }
}

/* ====================================================================== */
/* DD / FD prefix — IX/IY variants of opcodes that touch HL, H, L, or (HL).
 * Opcodes that don't reference HL execute as if the prefix weren't there,
 * costing the 4 extra T-states (real Z80 behavior).                       */
/* ====================================================================== */

/* IXH/IXL helpers — used for undocumented 8-bit halves access */
static uint8_t  get_rhh(uint16_t *ireg) { return (uint8_t)(*ireg >> 8); }
static uint8_t  get_rhl(uint16_t *ireg) { return (uint8_t)(*ireg & 0xFF); }
static void     set_rhh(uint16_t *ireg, uint8_t v) { *ireg = (uint16_t)((v << 8) | (*ireg & 0xFF)); }
static void     set_rhl(uint16_t *ireg, uint8_t v) { *ireg = (uint16_t)((*ireg & 0xFF00) | v); }

/* Translate 3-bit register index under an indexed prefix:
 *  4 (H) → IRH   5 (L) → IRL   6 ((HL)) → (IR+d)
 * Caller resolves via these helpers. */
static uint8_t xy_get_r(int idx, uint16_t *ireg, int8_t *d_out, int *touched_mem) {
    *touched_mem = 0;
    switch (idx) {
    case 0: return cpu.b;
    case 1: return cpu.c;
    case 2: return cpu.d;
    case 3: return cpu.e;
    case 4: return get_rhh(ireg);
    case 5: return get_rhl(ireg);
    case 6: {
        int8_t d = (int8_t)fetch8();
        if (d_out) *d_out = d;
        *touched_mem = 1;
        return mem_read((uint16_t)(*ireg + d));
    }
    case 7: return cpu.a;
    }
    return 0;
}

static void xy_set_r(int idx, uint16_t *ireg, int8_t d, uint8_t v) {
    switch (idx) {
    case 0: cpu.b = v; break;
    case 1: cpu.c = v; break;
    case 2: cpu.d = v; break;
    case 3: cpu.e = v; break;
    case 4: set_rhh(ireg, v); break;
    case 5: set_rhl(ireg, v); break;
    case 6: mem_write((uint16_t)(*ireg + d), v); break;
    case 7: cpu.a = v; break;
    }
}

/* DD/FD CB d op — bit/shift on (IX+d) or (IY+d), with optional r-copy side-effect */
static int exec_xy_cb(uint16_t *ireg) {
    int8_t d = (int8_t)fetch8();
    uint8_t op = fetch8();
    /* R is NOT incremented for the displacement byte, but IS for the op byte */
    inc_r();
    uint16_t a = (uint16_t)(*ireg + d);
    uint8_t v = mem_read(a);
    uint8_t r = v;
    int z = op & 7;
    int op_kind = (op >> 6) & 3;
    int y = (op >> 3) & 7;

    if (op_kind == 0) {
        switch (y) {
        case 0: r = op_rlc(v); break;
        case 1: r = op_rrc(v); break;
        case 2: r = op_rl (v); break;
        case 3: r = op_rr (v); break;
        case 4: r = op_sla(v); break;
        case 5: r = op_sra(v); break;
        case 6: r = op_sll(v); break;
        case 7: r = op_srl(v); break;
        }
    } else if (op_kind == 1) {
        /* BIT y,(IR+d) — no write-back, no r copy */
        op_bit(y, v, (uint8_t)(a >> 8));
        return 20;
    } else if (op_kind == 2) {
        r = (uint8_t)(v & ~(1 << y));
    } else {
        r = (uint8_t)(v | (1 << y));
    }

    mem_write(a, r);
    /* Undocumented side-effect: z != 6 also copies the result to the register */
    if (z != 6 && reg8(z) != NULL) *reg8(z) = r;
    return 23;
}

static int exec_xy(uint16_t *ireg) {
    uint8_t op = fetch8();
    inc_r();

    /* Quick dispatch for common IX/IY ops; fall through to "non-indexed" at end */
    switch (op) {
    /* LD rr,nn / LD rr,(nn) / LD (nn),rr / INC/DEC IR / ADD IR,rr */
    case 0x21: *ireg = fetch16(); return 14;
    case 0x22: { uint16_t a = fetch16(); mem_write16(a, *ireg); return 20; }
    case 0x2A: { uint16_t a = fetch16(); *ireg = mem_read16(a); return 20; }
    case 0x23: (*ireg)++; return 10;
    case 0x2B: (*ireg)--; return 10;

    case 0x09: *ireg = add16(*ireg, BC()); return 15;
    case 0x19: *ireg = add16(*ireg, DE()); return 15;
    case 0x29: *ireg = add16(*ireg, *ireg); return 15;
    case 0x39: *ireg = add16(*ireg, cpu.sp); return 15;

    case 0x24: set_rhh(ireg, inc8(get_rhh(ireg))); return 8;   /* INC IRH */
    case 0x2C: set_rhl(ireg, inc8(get_rhl(ireg))); return 8;   /* INC IRL */
    case 0x25: set_rhh(ireg, dec8(get_rhh(ireg))); return 8;
    case 0x2D: set_rhl(ireg, dec8(get_rhl(ireg))); return 8;
    case 0x26: set_rhh(ireg, fetch8()); return 11;             /* LD IRH,n */
    case 0x2E: set_rhl(ireg, fetch8()); return 11;             /* LD IRL,n */

    case 0x34: { int8_t d = (int8_t)fetch8(); uint16_t a = (uint16_t)(*ireg + d);
                 mem_write(a, inc8(mem_read(a))); return 23; } /* INC (IR+d) */
    case 0x35: { int8_t d = (int8_t)fetch8(); uint16_t a = (uint16_t)(*ireg + d);
                 mem_write(a, dec8(mem_read(a))); return 23; }
    case 0x36: { int8_t d = (int8_t)fetch8(); uint8_t v = fetch8();
                 mem_write((uint16_t)(*ireg + d), v); return 19; }  /* LD (IR+d),n */

    case 0xE1: *ireg = pop16(); return 14;      /* POP IR */
    case 0xE5: push16(*ireg);   return 15;
    case 0xE3: { uint16_t t16 = mem_read16(cpu.sp); mem_write16(cpu.sp, *ireg); *ireg = t16; return 23; }
    case 0xE9: cpu.pc = *ireg;  return 8;       /* JP (IR) */
    case 0xF9: cpu.sp = *ireg;  return 10;      /* LD SP,IR */

    case 0xCB: return exec_xy_cb(ireg);
    }

    /* LD r,r' and 8-bit ALU under prefix: handle patterns.
     * For opcodes in 0x40-0x7F and 0x80-0xBF, the prefix replaces
     * references to H/L/(HL) with IRH/IRL/(IR+d). */
    if ((op & 0xC0) == 0x40) {
        int y = (op >> 3) & 7;
        int z = op & 7;
        if (y == 6 && z == 6) { cpu.halted = 1; cpu.pc--; return 4; } /* HALT — prefix ignored */
        int8_t d = 0;
        int touched = 0;
        uint8_t v;
        /* Special case: if either y or z is 6, the OTHER side is a main 8-bit reg
         * (H/L NOT translated to IRH/IRL when (IR+d) is in play). */
        if (y == 6 || z == 6) {
            /* source */
            if (z == 6) {
                d = (int8_t)fetch8();
                v = mem_read((uint16_t)(*ireg + d));
                touched = 1;
            } else {
                v = *reg8(z);  /* untranslated H/L */
            }
            /* destination */
            if (y == 6) {
                if (!touched) d = (int8_t)fetch8();
                mem_write((uint16_t)(*ireg + d), v);
            } else {
                *reg8(y) = v;  /* untranslated */
            }
            return 19;
        }
        /* Neither operand is (HL): H/L are translated to IRH/IRL */
        uint8_t src;
        switch (z) {
        case 4: src = get_rhh(ireg); break;
        case 5: src = get_rhl(ireg); break;
        default: src = *reg8(z); break;
        }
        switch (y) {
        case 4: set_rhh(ireg, src); break;
        case 5: set_rhl(ireg, src); break;
        default: *reg8(y) = src; break;
        }
        return 8;
    }
    if ((op & 0xC0) == 0x80) {
        int g = (op >> 3) & 7;
        int z = op & 7;
        uint8_t v;
        int t = 8;
        if (z == 6) {
            int8_t d = (int8_t)fetch8();
            v = mem_read((uint16_t)(*ireg + d));
            t = 19;
        } else if (z == 4) { v = get_rhh(ireg); }
        else if (z == 5)   { v = get_rhl(ireg); }
        else               { v = *reg8(z); }
        uint8_t cy = (cpu.f & FC) ? 1 : 0;
        switch (g) {
        case 0: cpu.a = add8(cpu.a, v, 0);  break;
        case 1: cpu.a = add8(cpu.a, v, cy); break;
        case 2: cpu.a = sub8(cpu.a, v, 0);  break;
        case 3: cpu.a = sub8(cpu.a, v, cy); break;
        case 4: cpu.a = and8(cpu.a, v);     break;
        case 5: cpu.a = xor8(cpu.a, v);     break;
        case 6: cpu.a = or8 (cpu.a, v);     break;
        case 7: cp8 (cpu.a, v);             break;
        }
        return t;
    }

    /* Prefix had no effect on this opcode — back up so the main dispatcher
     * re-handles it; charge 4 T-states for the consumed prefix. */
    cpu.pc--;
    return 4;
}

/* ====================================================================== */
/* Reset                                                                    */
/* ====================================================================== */
void cpu_reset(uint16_t start_pc) {
    if (!parity_initialized) parity_init();
    memset(seen_unk_main, 0, sizeof seen_unk_main);
    memset(seen_unk_ed,   0, sizeof seen_unk_ed);
    memset(&cpu, 0, sizeof cpu);
    cpu.pc = start_pc;
    cpu.sp = 0xFFFF;
    cpu.i = cpu.r = 0;
    cpu.iff1 = cpu.iff2 = 0;
    cpu.im = 0;
    cpu.halted = 0;
    cpu.f = 0;
    /* Drop any pending interrupt requests — RESET clears the line. */
    g_irq_pending = 0;
    g_nmi_pending = 0;
    g_irq_data    = 0xFF;
    mmu_reset();
}
