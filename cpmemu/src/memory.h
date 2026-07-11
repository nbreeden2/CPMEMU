#ifndef CPMEMU_MEMORY_H
#define CPMEMU_MEMORY_H

#include <stdint.h>

#define MEM_SIZE        0x10000

/* MMU: Z80pack imsaisim-compatible bank-select at port 40h.
 * Bank 0 = the full 64K (g_mem + ROM/protect/watch bitmaps).
 * Banks 1..MMU_MAXSEG-1 = 48K each, mapping addresses 0..MMU_SEGSIZ-1.
 * Common region (MMU_SEGSIZ..0xFFFF) is always served from bank 0.
 * 8 matches the Z80pack imsaisim ceiling. CP/M 3 only needs bank 0
 * (system) + bank 1 (user TPA) to boot; banks 2+ get used when the
 * BIOS sets up per-drive directory hash buffers or sector caches for
 * additional drives (e.g. the I: hard-disk image). Under-allocating
 * makes those writes drop silently and corrupts whichever bank IS
 * selected at the time. */
#define MMU_MAXSEG      8
#define MMU_SEGSIZ      0xC000

extern uint8_t g_selbnk;
extern uint8_t g_banks[MMU_MAXSEG][MMU_SEGSIZ];

/* Clear selbnk back to bank 0. Soft reset: alternate-bank contents
 * survive (matches Z80pack imsaisim). Called from cpu_reset. */
void mmu_reset(void);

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
 * path has no extra overhead beyond a single OR.
 *
 * Bitmaps and watchers apply to bank 0 only — banks 1+ are flat RAM. */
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
    if (g_selbnk != 0 && addr < MMU_SEGSIZ) return g_banks[g_selbnk][addr];
    return g_mem[addr];
}

/* Returns 1 if the byte was stored, 0 if the address is ROM or write-
 * protected and the write was refused. Callers that only care about the
 * side effect (cpu.c, io.c) can ignore the return; loaders (hex.c) and
 * the monitor use it to count skipped bytes.
 *
 * If a card watches this address (g_watch_bits set) we also call the
 * slow-path notifier after a successful store. The fast path — no ROM,
 * no protect, no watchers — is a single OR and a branch.
 *
 * Banked writes (selbnk != 0, addr below the common boundary) land in
 * the selected bank without ROM/protect/watch checks. */
static inline int mem_write(uint16_t addr, uint8_t val) {
    if (g_selbnk != 0 && addr < MMU_SEGSIZ) {
        g_banks[g_selbnk][addr] = val;
        return 1;
    }
    int by = addr >> 3;
    uint8_t mask = (uint8_t)(1u << (addr & 7));
    if ((g_rom_bits[by] | g_prot_bits[by]) & mask) return 0;
    g_mem[addr] = val;
    if (g_watch_bits[by] & mask) s100_mem_write_notify(addr, val);
    return 1;
}

static inline uint16_t mem_read16(uint16_t addr) {
    uint16_t lo = mem_read(addr);
    uint16_t hi = mem_read((uint16_t)(addr + 1));
    return (uint16_t)(lo | (hi << 8));
}

static inline void mem_write16(uint16_t addr, uint16_t val) {
    mem_write(addr, (uint8_t)(val & 0xFF));
    mem_write((uint16_t)(addr + 1), (uint8_t)(val >> 8));
}

/* Clear all ROM marks (whole 64K becomes RAM). */
void mem_rom_clear(void);

/* Clear ROM marks for [start, end) so that region becomes writable RAM.
 * Used by the Cromemco bank card to drop the C000-DFFF boot-ROM overlay
 * on the first OUT 40h. The bytes already in g_mem are left intact (the
 * OS overwrites them). */
void mem_rom_clear_range(uint16_t start, uint16_t end);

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
