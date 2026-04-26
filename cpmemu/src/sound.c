#include "sound.h"
#include "s100.h"

#include <stdio.h>

/* Bus state. Mirrors the most recently acknowledged command byte.
 * Read on port_in returns this value verbatim. Reset clears it.
 *
 * In Step 1 there is no audio player; every valid write is taken as
 * acknowledged. Step 2 will introduce a TCP link, after which this
 * field is driven by NOW_PLAYING / NOW_STOPPED frames from the
 * player rather than echoed straight from the bus write. */
static uint8_t state = 0x00;

static uint8_t sound_port_in(uint8_t port) {
    (void)port;
    return state;
}

static void sound_port_out(uint8_t port, uint8_t val) {
    (void)port;

    /* Bits 7..5 are spec'd "must be zero". A future card revision
     * may use them; today's firmware ignores any write that sets
     * them, leaving state unchanged. */
    if (val & 0xE0) return;

    /* Bit 4 is the command: 0 = STOP, 1 = PLAY. Bits 3..0 are the
     * song index (0..15) for PLAY and don't-care for STOP. */
    if (val & 0x10) {
        state = (uint8_t)(0x10 | (val & 0x0F));
    } else {
        state = 0x00;
    }
}

static void sound_reset(void) {
    /* S-100 RESET (front-panel button or MON> R, broadcast via
     * s100_reset_all). Same effect as a STOP write. */
    state = 0x00;
}

static s100_card_t sound_card = {
    .name     = "SOUND",
    .port_in  = sound_port_in,
    .port_out = sound_port_out,
    .reset    = sound_reset,
};

void sound_init(uint8_t port) {
    uint8_t ports[1] = { port };
    s100_register(&sound_card, ports, sizeof ports, 0, 0);
    fprintf(stderr, "sound @ %02X: stopped (step-1 stub, no audio yet)\n",
            port);
}
