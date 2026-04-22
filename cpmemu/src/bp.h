#ifndef CPMEMU_BP_H
#define CPMEMU_BP_H

#include <stdint.h>

/* Per-address breakpoint bitmap, mirror of the ROM bitmap pattern in
 * memory.h. The main run loop checks bp_is_set(cpu.pc) before each
 * cpu_step; hitting a set bit drops into the monitor BEFORE the target
 * instruction executes. T single-step bypasses this check entirely. */
extern uint8_t g_bp_bits[0x10000 / 8];
extern int     g_bp_count;

static inline int bp_is_set(uint16_t addr) {
    return (g_bp_bits[addr >> 3] >> (addr & 7)) & 1;
}

void bp_set      (uint16_t addr);
void bp_clear    (uint16_t addr);
void bp_clear_all(void);

/* Call fn(addr) for each set breakpoint in ascending address order. */
void bp_foreach  (void (*fn)(uint16_t addr));

#endif
