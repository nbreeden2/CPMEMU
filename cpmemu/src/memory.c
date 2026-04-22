#include "memory.h"
#include <string.h>

uint8_t g_mem[MEM_SIZE];
uint8_t g_rom_bits[MEM_SIZE / 8];

void mem_rom_clear(void) {
    memset(g_rom_bits, 0, sizeof g_rom_bits);
}

void mem_rom_store(uint16_t addr, uint8_t val) {
    g_mem[addr] = val;
    g_rom_bits[addr >> 3] |= (uint8_t)(1u << (addr & 7));
}
