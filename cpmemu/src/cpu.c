#include "cpu.h"
#include "memory.h"
#include "io.h"
#include "trace.h"
#include "panel.h"
#include <stdio.h>
#include <string.h>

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
 * EI delay: a maskable interrupt is not accepted at the boundary right
 * after EI, so `EI; RETI` at the end of a handler returns before a
 * still-pending request can nest (real Z80 behaviour). g_ei_block is
 * set by EI and consumed at the top of the next cpu_step. */
static int     g_irq_pending = 0;
static uint8_t g_irq_data    = 0xFF;   /* default RST 38h on IM 0 */
static int     g_nmi_pending = 0;
static int     g_ei_block    = 0;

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

/* ====================================================================== */
/* The instruction core, compiled twice (cpu_core.inc): plain, and with   */
/* front-panel bus reporting. cpu_step picks once per instruction.        */
/* ====================================================================== */
#define CORE_HOOKS 0
#include "cpu_core.inc"
#undef CORE_HOOKS
#define CORE_HOOKS 1
#include "cpu_core.inc"
#undef CORE_HOOKS

int cpu_step(void) {
    return g_panel_active ? cpu_step_panel() : cpu_step_plain();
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
    g_ei_block    = 0;
    g_irq_data    = 0xFF;
    mmu_reset();
}
