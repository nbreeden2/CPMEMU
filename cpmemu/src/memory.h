#ifndef CPMEMU_MEMORY_H
#define CPMEMU_MEMORY_H

#include <stdint.h>

#define MEM_SIZE        0x10000

/* The 64K address space plus three 1-bit-per-address masks:
 *   g_rom_bits   — set by a ROM= / --rom HEX load; cannot be cleared at runtime.
 *   g_prot_bits  — set by the monitor's PROTECT command (1K block granularity);
 *                  clearable with PROTECT -xxxx or PROTECT -.
 *   g_watch_bits — set by s100_register() for cards that want to be
 *                  notified when an address in their watched range is
 *                  written (shadow-RAM cards like DAZZLER). Defined
 *                  in s100.c.
 * mem_write refuses an address if g_rom_bits OR g_prot_bits is set; if
 * g_watch_bits is set, it also calls s100_mem_write_notify after the
 * store. With all bitmaps zero, the full 64K is writable and the write
 * path has no extra overhead beyond a single OR. */
extern uint8_t g_mem[MEM_SIZE];
extern uint8_t g_rom_bits  [MEM_SIZE / 8];
extern uint8_t g_prot_bits [MEM_SIZE / 8];
extern uint8_t g_watch_bits[MEM_SIZE / 8];

/* Declared here too (also in s100.h) so mem_write's inline can call it
 * without dragging s100.h into every cpu.c translation unit. */
void s100_mem_write_notify(uint16_t addr, uint8_t val);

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
 * the monitor use it to count skipped bytes.
 *
 * If a card watches this address (g_watch_bits set) we also call the
 * slow-path notifier after a successful store. The fast path — no ROM,
 * no protect, no watchers — is a single OR and a branch. */
static inline int mem_write(uint16_t addr, uint8_t val) {
    int by = addr >> 3;
    uint8_t mask = (uint8_t)(1u << (addr & 7));
    if ((g_rom_bits[by] | g_prot_bits[by]) & mask) return 0;
    g_mem[addr] = val;
    if (g_watch_bits[by] & mask) s100_mem_write_notify(addr, val);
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
