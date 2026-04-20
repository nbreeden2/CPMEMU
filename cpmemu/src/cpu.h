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

void cpu_reset(uint16_t start_pc);
int  cpu_step(void);   /* returns T-states of this instruction */

#endif
