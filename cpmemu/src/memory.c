#include "memory.h"
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "plat.h"

uint8_t g_mem[MEM_SIZE];
uint8_t g_rom_bits [MEM_SIZE / 8];
uint8_t g_prot_bits[MEM_SIZE / 8];

uint8_t g_selbnk = 0;
uint8_t g_banks[MMU_MAXSEG][MMU_BANKSZ];

int     g_cromemco_bank   = 0;   /* set at CROMEMCO_BANK card install */
uint8_t g_cromemco_common = 0;

const uint8_t *g_tarbell_rom = 0; /* NULL = no Tarbell boot ROM showing */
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

/* ---- Power-on memory (FRONT_PANEL.md section 10.1) ---------------------
 * Real RAM wakes up holding random data, not zeros. mem_power_on fills
 * main memory and every bank (zeros or random), clears the ROM and 1K
 * protect marks (the ROM is reloaded afterwards by the caller) and hands
 * out the same random stream to cards with RAM of their own (the 48KTP
 * pages) through mem_power_on_byte. A fixed seed repeats the pattern. */
static uint32_t g_po_rng = 1;

uint8_t mem_power_on_byte(void) {
    uint32_t x = g_po_rng;                  /* xorshift32 */
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g_po_rng = x;
    return (uint8_t)(x >> 24);
}

uint32_t mem_power_on(int random, int seed_set, uint32_t seed) {
    if (!seed_set) {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        seed = (uint32_t)t.QuadPart ^ (uint32_t)(t.QuadPart >> 32) ^ GetCurrentProcessId();
    }
    g_po_rng = seed ? seed : 0x9E3779B9u;   /* xorshift needs a nonzero state */
    for (int i = 0; i < 16; i++) (void)mem_power_on_byte();
    if (random) {
        for (uint32_t a = 0; a < MEM_SIZE; a++) g_mem[a] = mem_power_on_byte();
        for (int b = 1; b < MMU_MAXSEG; b++)
            for (uint32_t a = 0; a < MMU_BANKSZ; a++) g_banks[b][a] = mem_power_on_byte();
    } else {
        memset(g_mem, 0, sizeof g_mem);
        for (int b = 1; b < MMU_MAXSEG; b++) memset(g_banks[b], 0, MMU_BANKSZ);
    }
    memset(g_rom_bits, 0, sizeof g_rom_bits);
    memset(g_prot_bits, 0, sizeof g_prot_bits);
    return seed;
}
