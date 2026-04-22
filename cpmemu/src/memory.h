#ifndef CPMEMU_MEMORY_H
#define CPMEMU_MEMORY_H

#include <stdint.h>

#define MEM_SIZE        0x10000

/* The 64K address space plus two 1-bit-per-address masks:
 *   g_rom_bits  — set by a ROM= / --rom HEX load; cannot be cleared at runtime.
 *   g_prot_bits — set by the monitor's P command (1K block granularity);
 *                 clearable with P -xxxx or P -.
 * mem_write refuses an address if EITHER bit is set. With both bitmaps
 * all-zero, the full 64K is writable. */
extern uint8_t g_mem[MEM_SIZE];
extern uint8_t g_rom_bits [MEM_SIZE / 8];
extern uint8_t g_prot_bits[MEM_SIZE / 8];

static inline int mem_is_rom(uint16_t addr) {
    return (g_rom_bits[addr >> 3] >> (addr & 7)) & 1;
}

static inline int mem_is_protected(uint16_t addr) {
    return (g_prot_bits[addr >> 3] >> (addr & 7)) & 1;
}

static inline uint8_t mem_read(uint16_t addr) {
    return g_mem[addr];
}

/* Returns 1 if the byte was stored, 0 if the address is ROM or write-
 * protected and the write was refused. Callers that only care about the
 * side effect (cpu.c, io.c) can ignore the return; loaders (hex.c) and
 * the monitor use it to count skipped bytes. */
static inline int mem_write(uint16_t addr, uint8_t val) {
    int by = addr >> 3;
    uint8_t mask = (uint8_t)(1u << (addr & 7));
    if ((g_rom_bits[by] | g_prot_bits[by]) & mask) return 0;
    g_mem[addr] = val;
    return 1;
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

/* 1K-granularity write protect (monitor P command). set/clear operate on
 * the aligned 1K block containing addr (base = addr & 0xFC00). */
void mem_prot_set_1k  (uint16_t addr);
void mem_prot_clear_1k(uint16_t addr);
void mem_prot_clear_all(void);
int  mem_prot_1k_is_set(uint16_t addr);

#endif
