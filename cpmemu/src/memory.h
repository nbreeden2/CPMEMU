#ifndef CPMEMU_MEMORY_H
#define CPMEMU_MEMORY_H

#include <stdint.h>

#define MEM_SIZE        0x10000

/* The 64K address space plus a 1-bit-per-address ROM mask. A bit in
 * g_rom_bits is set iff that address was populated by a ROM= HEX load
 * (or --rom). Writes through mem_write are ignored for those addresses;
 * everything else is RAM. With no ROM loaded, the bitmap is all-zero and
 * the full 64K is writable. */
extern uint8_t g_mem[MEM_SIZE];
extern uint8_t g_rom_bits[MEM_SIZE / 8];

static inline int mem_is_rom(uint16_t addr) {
    return (g_rom_bits[addr >> 3] >> (addr & 7)) & 1;
}

static inline uint8_t mem_read(uint16_t addr) {
    return g_mem[addr];
}

static inline void mem_write(uint16_t addr, uint8_t val) {
    if (mem_is_rom(addr)) return;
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

/* Clear all ROM marks (whole 64K becomes RAM). */
void mem_rom_clear(void);

/* Unconditional write to g_mem plus mark-as-ROM. Used by the HEX loader
 * in ROM mode; bypasses mem_write's protection because we are the loader. */
void mem_rom_store(uint16_t addr, uint8_t val);

#endif
