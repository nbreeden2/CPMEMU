#ifndef CPMEMU_MEMORY_H
#define CPMEMU_MEMORY_H

#include <stdint.h>

#define MEM_SIZE        0x10000

/* MMU: bank-select at port 40h. Two models share the bank storage:
 *
 *  1. Binary Z80pack imsaisim MMU (MMU=on): value N selects bank N.
 *     Bank 0 = full 64K (g_mem). Banks 1+ map only 0..MMU_SEGSIZ-1 (48K);
 *     MMU_SEGSIZ..0xFFFF is always common (bank 0). This is what CP/M 3
 *     uses. Selected when g_cromemco_bank == 0.
 *
 *  2. Cromemco RDOS-3 / CDOS / Cromix banking (CROMEMCO_BANK=on): banks
 *     are the FULL 64K, one-hot selected on port 40h, with a runtime
 *     `common` flag - when set, the upper 32K (0x8000..0xFFFF) is shared
 *     across all banks (writes mirror to every bank; reads take the
 *     selected bank, which holds the mirrored copy). Multi-user Cromix
 *     needs this. Selected when g_cromemco_bank == 1.
 *
 * Bank storage is 64K per bank so both models use the same array; the
 * binary MMU simply never touches the top 16K of banks 1+. 8 banks
 * matches the imsaisim ceiling and covers Cromemco's 7 (0..6). */
#define MMU_MAXSEG      8
#define MMU_SEGSIZ      0xC000      /* binary-MMU common boundary */
#define MMU_BANKSZ      0x10000     /* per-bank storage (full 64K) */

extern uint8_t g_selbnk;
extern uint8_t g_banks[MMU_MAXSEG][MMU_BANKSZ];

/* Cromemco banking mode: 1 = 64K banks + common flag (model 2 above),
 * 0 = binary imsaisim MMU (model 1). Set once at card install.
 * g_cromemco_common tracks the current upper-32K-shared state. */
extern int     g_cromemco_bank;
extern uint8_t g_cromemco_common;

/* Clear selbnk back to bank 0 (and Cromemco common off). Soft reset:
 * alternate-bank contents survive (matches Z80pack). From cpu_reset. */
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

/* Cromemco 48KTP dual-port video RAM. When a 48KTP page is banked into
 * 0x4000-0xFFFF (OUT 40h selected bank 5 or 6), this points at that
 * page's 48K buffer (index 0 = address 0x4000); NULL means bank 0 - main
 * memory - so the SDI's video RAM never occupies the CPU's own RAM. The
 * low 16K (0x0000-0x3FFF) stays main memory in every bank. Set by the
 * SDI card's OUT 40h handler; NULL at power-on and after RESET. */
extern uint8_t *g_48ktp_page;

/* Set to 1 by the mem_write hook on any CPU write to banked-in 48KTP
 * video RAM. The SDI tick reads it to know a video page changed (the
 * write bypasses s100_mem_write_notify, so the card's normal dirty
 * tracking never sees it) and clears it after streaming the frame. */
extern uint8_t g_48ktp_dirty;

/* Tarbell 1011D boot ROM (tarbell.c). While non-NULL, reads of 0000-001F
 * return these 32 bytes instead of RAM (writes still go to RAM), and the
 * first read of any address above 001F switches the ROM off, as on the
 * board. The card sets it again at power-on and reset. */
extern const uint8_t *g_tarbell_rom;

static inline int mem_is_rom(uint16_t addr) {
    return (g_rom_bits[addr >> 3] >> (addr & 7)) & 1;
}

static inline int mem_is_protected(uint16_t addr) {
    return (g_prot_bits[addr >> 3] >> (addr & 7)) & 1;
}

static inline uint8_t mem_read(uint16_t addr) {
    if (g_tarbell_rom) {
        if (addr < 0x0020) return g_tarbell_rom[addr];
        g_tarbell_rom = 0;
    }
    /* 48KTP video RAM banked into 0x4000-0xFFFF hides everything there
     * (main memory, banks, ROM) - matches the real board. The low 16K
     * always falls through to normal memory (common). */
    if (g_48ktp_page) {
        if (addr >= 0x4000) return g_48ktp_page[addr - 0x4000];
        /* Low 16K while a 48KTP page is in: main memory (bank 0), even
         * under Cromemco banking. The manual (pp. 34, 57) says only this
         * 16K stays visible, and programs keep their code there. */
        return g_mem[addr];
    }
    if (g_cromemco_bank) {
        /* 64K banks. Reads always take the selected bank; the common
         * upper-32K copy lives there too (writes mirror it). */
        if (g_selbnk != 0) return g_banks[g_selbnk][addr];
        return g_mem[addr];
    }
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
    /* 48KTP video RAM: a CPU write to 0x4000-0xFFFF while a page is
     * banked in lands in that page (not main memory / ROM), so the video
     * buffer never consumes the CPU's own RAM. */
    if (g_48ktp_page && addr >= 0x4000) {
        g_48ktp_page[addr - 0x4000] = val;
        g_48ktp_dirty = 1;
        return 1;
    }
    /* A 48KTP page is in: the low 16K is main memory (see mem_read), so
     * skip the bank selection and use the checked write below. */
    if (g_48ktp_page) {
    } else if (g_cromemco_bank) {
        /* Common upper-32K: mirror the write to every bank so any bank
         * reads the same shared copy (z80pack's common model). */
        if (g_cromemco_common && addr >= 0x8000) {
            g_mem[addr] = val;
            for (int i = 1; i < MMU_MAXSEG; i++) g_banks[i][addr] = val;
            return 1;
        }
        if (g_selbnk != 0) { g_banks[g_selbnk][addr] = val; return 1; }
        /* bank 0, non-common: fall through to the ROM/protect-checked
         * write below (keeps the C000-DFFF boot-ROM overlay honored
         * until CROMEMCO_BANK drops it on the first OUT 40h). */
    } else if (g_selbnk != 0 && addr < MMU_SEGSIZ) {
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

/* Power-on memory: fill main memory and every bank with zeros or random
 * data, and clear the ROM and protect marks (reload the ROM after).
 * Returns the seed used: the given one when seed_set, else a fresh one.
 * mem_power_on_byte() continues the same random stream for cards that
 * hold RAM of their own. */
uint32_t mem_power_on(int random, int seed_set, uint32_t seed);
uint8_t  mem_power_on_byte(void);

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
