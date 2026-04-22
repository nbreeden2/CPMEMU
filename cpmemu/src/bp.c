#include "bp.h"
#include <string.h>

uint8_t g_bp_bits[0x10000 / 8];
int     g_bp_count = 0;

void bp_set(uint16_t addr) {
    uint8_t m = (uint8_t)(1u << (addr & 7));
    if (!(g_bp_bits[addr >> 3] & m)) {
        g_bp_bits[addr >> 3] |= m;
        g_bp_count++;
    }
}

void bp_clear(uint16_t addr) {
    uint8_t m = (uint8_t)(1u << (addr & 7));
    if (g_bp_bits[addr >> 3] & m) {
        g_bp_bits[addr >> 3] &= (uint8_t)~m;
        g_bp_count--;
    }
}

void bp_clear_all(void) {
    memset(g_bp_bits, 0, sizeof g_bp_bits);
    g_bp_count = 0;
}

void bp_foreach(void (*fn)(uint16_t addr)) {
    if (g_bp_count == 0) return;
    for (uint32_t a = 0; a < 0x10000u; a++) {
        if (bp_is_set((uint16_t)a)) fn((uint16_t)a);
    }
}
