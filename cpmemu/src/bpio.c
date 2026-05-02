#include "bpio.h"
#include "cpu.h"
#include "trace.h"
#include <string.h>

/* Storage. 256 ports x 2 directions x (1 mode byte + 32 bitmap bytes)
 * = 256 * 2 * 33 = 16,896 bytes total. Fixed allocation; no dynamic
 * growth. The mode byte is BPIO_OFF / BPIO_ANY / BPIO_SET. The bitmap
 * is unused in OFF/ANY modes but kept zero so listing logic is
 * uniform. */
static uint8_t g_bpio_mode  [256][2];
static uint8_t g_bpio_bitmap[256][2][32];

int g_bpio_active = 0;

volatile int      g_bpio_hit       = 0;
volatile uint8_t  g_bpio_hit_dir   = 0;
volatile uint8_t  g_bpio_hit_port  = 0;
volatile uint8_t  g_bpio_hit_value = 0;
volatile uint16_t g_bpio_hit_pc    = 0;

void bpio_init(void) {
    memset(g_bpio_mode,   0, sizeof g_bpio_mode);
    memset(g_bpio_bitmap, 0, sizeof g_bpio_bitmap);
    g_bpio_active    = 0;
    g_bpio_hit       = 0;
    g_bpio_hit_dir   = 0;
    g_bpio_hit_port  = 0;
    g_bpio_hit_value = 0;
    g_bpio_hit_pc    = 0;
}

int bpio_set(uint8_t port, uint8_t dir, uint8_t mode,
             const uint8_t *values, int nvalues) {
    if (dir > 1) return -1;
    if (mode > BPIO_SET) return -1;
    if (mode == BPIO_SET && (nvalues < 1 || nvalues > BPIO_MAX_VALUES))
        return -1;

    int was_active = (g_bpio_mode[port][dir] != BPIO_OFF);
    int now_active = (mode != BPIO_OFF);

    g_bpio_mode[port][dir] = mode;
    memset(g_bpio_bitmap[port][dir], 0, 32);
    if (mode == BPIO_SET) {
        for (int i = 0; i < nvalues; i++) {
            uint8_t v = values[i];
            g_bpio_bitmap[port][dir][v >> 3] |= (uint8_t)(1u << (v & 7));
        }
    }

    if      ( now_active && !was_active) g_bpio_active++;
    else if (!now_active &&  was_active) g_bpio_active--;

    return 0;
}

int bpio_clear_dir(int dir) {
    int dlo = (dir == BPIO_DIR_ALL) ? 0 : dir;
    int dhi = (dir == BPIO_DIR_ALL) ? 1 : dir;
    if (dlo < 0 || dhi > 1) return 0;
    int cleared = 0;
    for (int p = 0; p < 256; p++) {
        for (int d = dlo; d <= dhi; d++) {
            if (g_bpio_mode[p][d] != BPIO_OFF) {
                g_bpio_mode[p][d] = BPIO_OFF;
                memset(g_bpio_bitmap[p][d], 0, 32);
                g_bpio_active--;
                cleared++;
            }
        }
    }
    return cleared;
}

int bpio_clear_port(uint8_t port, int dir) {
    int dlo = (dir == BPIO_DIR_ALL) ? 0 : dir;
    int dhi = (dir == BPIO_DIR_ALL) ? 1 : dir;
    if (dlo < 0 || dhi > 1) return 0;
    int cleared = 0;
    for (int d = dlo; d <= dhi; d++) {
        if (g_bpio_mode[port][d] != BPIO_OFF) {
            g_bpio_mode[port][d] = BPIO_OFF;
            memset(g_bpio_bitmap[port][d], 0, 32);
            g_bpio_active--;
            cleared++;
        }
    }
    return cleared;
}

uint8_t bpio_mode(uint8_t port, uint8_t dir) {
    if (dir > 1) return BPIO_OFF;
    return g_bpio_mode[port][dir];
}

int bpio_values(uint8_t port, uint8_t dir, uint8_t *out, int cap) {
    if (dir > 1) return 0;
    int n = 0;
    for (int v = 0; v < 256 && n < cap; v++) {
        if (g_bpio_bitmap[port][dir][v >> 3] & (1u << (v & 7))) {
            out[n++] = (uint8_t)v;
        }
    }
    return n;
}

void bpio_check(uint8_t port, uint8_t dir, uint8_t value) {
    /* Caller (io_in/io_out) gates on g_bpio_active for speed; this
     * defensive recheck is essentially free. */
    uint8_t mode = g_bpio_mode[port][dir];
    if (mode == BPIO_OFF) return;
    if (mode == BPIO_SET &&
        !(g_bpio_bitmap[port][dir][value >> 3] & (1u << (value & 7))))
        return;

    /* Trace every match — useful even if the user GOes past a series
     * of triggers; the trace log captures all of them while only the
     * last sticks in g_bpio_hit_* for the monitor banner. */
    trace_printf("BPIO: %c %02X = %02X PC=%04X",
                 dir == BPIO_DIR_R ? 'R' : 'W',
                 (unsigned)port, (unsigned)value, (unsigned)cpu.pc);

    g_bpio_hit       = 1;
    g_bpio_hit_dir   = dir;
    g_bpio_hit_port  = port;
    g_bpio_hit_value = value;
    g_bpio_hit_pc    = cpu.pc;
}
