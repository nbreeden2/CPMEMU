#ifndef CPMEMU_MEMORY_H
#define CPMEMU_MEMORY_H

#include <stdint.h>

#define MEM_SIZE        0x10000
#define ROM_START       0xF800
#define ROM_END         0xFFFF

extern uint8_t g_mem[MEM_SIZE];

static inline uint8_t mem_read(uint16_t addr) {
    return g_mem[addr];
}

static inline void mem_write(uint16_t addr, uint8_t val) {
    if (addr >= ROM_START) return;   /* F800-FFFF is ROM; silently ignore */
    g_mem[addr] = val;
}

static inline uint16_t mem_read16(uint16_t addr) {
    uint16_t lo = g_mem[addr];
    uint16_t hi = g_mem[(uint16_t)(addr + 1)];
    return (uint16_t)(lo | (hi << 8));
}

static inline void mem_write16(uint16_t addr, uint16_t val) {
    mem_write(addr, (uint8_t)(val & 0xFF));
    mem_write((uint16_t)(addr + 1), (uint8_t)(val >> 8));
}

#endif
