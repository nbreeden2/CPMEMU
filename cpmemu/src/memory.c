#include "memory.h"
#include <string.h>

uint8_t g_mem[MEM_SIZE];
uint8_t g_rom_bits [MEM_SIZE / 8];
uint8_t g_prot_bits[MEM_SIZE / 8];

uint8_t g_selbnk = 0;
uint8_t g_banks[MMU_MAXSEG][MMU_BANKSZ];

int     g_cromemco_bank   = 0;   /* set at CROMEMCO_BANK card install */
uint8_t g_cromemco_common = 0;

uint8_t *g_48ktp_page = 0;       /* NULL = bank 0 (main memory); see memory.h */
uint8_t  g_48ktp_dirty = 0;      /* set by mem_write hook; read/cleared by SDI */

void mmu_reset(void) {
    g_selbnk = 0;
    g_cromemco_common = 0;   /* g_cromemco_bank (the mode) persists */
    g_48ktp_page = 0;        /* power-on / RESET = bank 0 */
}

void mem_rom_clear(void) {
    memset(g_rom_bits, 0, sizeof g_rom_bits);
}

void mem_rom_clear_range(uint16_t start, uint16_t end) {
    for (uint32_t a = start; a < end; a++)
        g_rom_bits[a >> 3] &= (uint8_t)~(1u << (a & 7));
}

void mem_rom_store(uint16_t addr, uint8_t val) {
    g_mem[addr] = val;
    g_rom_bits[addr >> 3] |= (uint8_t)(1u << (addr & 7));
}

/* 1K block = 0x400 addresses = 0x80 bitmap bytes. We flip whole bytes of
 * the bitmap since every set spans an aligned 1K block. */
void mem_prot_set_1k(uint16_t addr) {
    uint16_t base = (uint16_t)(addr & 0xFC00);
    memset(&g_prot_bits[base >> 3], 0xFF, 0x80);
}

void mem_prot_clear_1k(uint16_t addr) {
    uint16_t base = (uint16_t)(addr & 0xFC00);
    memset(&g_prot_bits[base >> 3], 0x00, 0x80);
}

void mem_prot_clear_all(void) {
    memset(g_prot_bits, 0, sizeof g_prot_bits);
}

int mem_prot_1k_is_set(uint16_t addr) {
    uint16_t base = (uint16_t)(addr & 0xFC00);
    return (g_prot_bits[base >> 3] & 0x01) != 0;
}
