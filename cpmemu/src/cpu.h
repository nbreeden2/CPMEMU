#ifndef CPMEMU_CPU_H
#define CPMEMU_CPU_H

#include <stdint.h>

typedef struct {
    /* Main register set */
    uint8_t a, f;
    uint8_t b, c;
    uint8_t d, e;
    uint8_t h, l;
    /* Shadow register set (AF'/BC'/DE'/HL') */
    uint8_t a_, f_;
    uint8_t b_, c_;
    uint8_t d_, e_;
    uint8_t h_, l_;
    /* Index registers */
    uint16_t ix, iy;
    /* Program counter and stack pointer */
    uint16_t pc, sp;
    /* Interrupt vector high byte and memory-refresh counter */
    uint8_t i, r;
    /* Interrupt enable flip-flops and mode */
    uint8_t iff1, iff2;
    uint8_t im;
    /* Halted flag — set by HALT, cleared by interrupt */
    int halted;
    /* Running total T-states (cycles) executed */
    uint64_t cycles;
} z80_t;

extern z80_t cpu;

/* CPU personality. Z80 is the historical default and supports the full
 * documented Z80 instruction set + the undocumented opcodes the
 * disassembler knows about. 8080 mode rejects (or NOPs) the 12 opcodes
 * the 8080 left undocumented but Z80 redefined:
 *   08 10 18 20 28 30 38 CB D9 DD ED FD
 * In TRAP mode hitting any of those halts the CPU with a message; in
 * NOP mode the opcode is consumed as a single-byte NOP (4 cycles) and
 * the CPU continues. The setting affects the disassembler and register
 * display via the monitor too — Intel mnemonics, 8080-only registers. */
typedef enum {
    PERS_Z80  = 0,
    PERS_8080 = 1,
} personality_t;

typedef enum {
    TRAP_NOP  = 0,   /* default in 8080 mode */
    TRAP_TRAP = 1,
} trap_mode_t;

extern personality_t cpu_personality;
extern trap_mode_t   cpu_trap_mode;
/* Set when an 8080-mode trap fires. Monitor reads + clears it. */
extern char          cpu_trap_reason[80];

void cpu_reset(uint16_t start_pc);
int  cpu_step(void);   /* returns T-states of this instruction */

/* Raise a maskable interrupt. The CPU samples at instruction
 * boundaries: at the next cpu_step() entry, if IFF1 is set, the
 * interrupt is accepted (current PC pushed, IFF1/IFF2 cleared,
 * dispatch per cpu.im). If IFF1 is clear (DI in effect) the request
 * stays pending until enabled or cleared. The optional `data` byte
 * is the opcode byte the device would have placed on the bus; only
 * meaningful in IM 0 (interpreted as a RST opcode) and IM 2 (low
 * half of the vector pointer paired with cpu.i). Ignored in IM 1.
 *
 * Edge-triggered semantics: each call queues one pending interrupt;
 * a second call before delivery overwrites the data byte but does
 * not stack. Devices with continuously-asserted lines should re-call
 * cpu_irq each tick until the CPU services the device. */
void cpu_irq(uint8_t data);

/* 1 while a maskable IRQ is raised but not yet serviced by the CPU. */
int  cpu_irq_pending(void);

/* Raise a non-maskable interrupt — bypasses IFF1, vector to 0x0066,
 * preserves IFF2 (so RETN restores IFF1=IFF2 for nested-EI patterns).
 * Wakes the CPU from HALT. Used by debuggers for "pause from
 * outside" and by hardware fault handlers. */
void cpu_nmi(void);

#endif
