#include "am9511_card.h"
#include "am9511/am9511.h"
#include "s100.h"
#include "trace.h"

#include <stdio.h>
#include <stdint.h>

/* Conventional Am9511 port assignment, also what Z80pack imsaisim
 * uses. am_create() stores these inside the chip context for use by
 * am_dump() debug output; they don't affect dispatch. */
#define APU_DATA   0xA2
#define APU_STATUS 0xA3

/* The chip context handle is opaque to us - returned by am_create,
 * passed back to am_push/am_pop/am_status/am_command/am_reset. The
 * core allocates with malloc; there's no teardown API upstream, so
 * we let process exit reclaim the heap on shutdown. */
static void *g_chip = NULL;

/* Tracks whether s100_register actually ran - distinguishes the
 * "APU = off in config" path (g_chip stays NULL, installed = 0)
 * from "APU = on but am_create failed" (still installed = 0,
 * already logged at init time). */
static int g_installed = 0;

static uint8_t apu_port_in(uint8_t port) {
    if (!g_chip) return 0xFF;
    if (port == APU_DATA)   return am_pop(g_chip);
    if (port == APU_STATUS) return am_status(g_chip);
    return 0xFF;
}

static void apu_port_out(uint8_t port, uint8_t val) {
    if (!g_chip) return;
    if (port == APU_DATA)        am_push(g_chip, val);
    else if (port == APU_STATUS) am_command(g_chip, val);
}

static void apu_reset(void) {
    if (g_chip) am_reset(g_chip);
}

static void apu_shutdown(void) {
    /* Upstream chip core has no destroy hook. Leak is fine here -
     * process exit reclaims the malloc'd context. */
    g_chip = NULL;
    g_installed = 0;
}

static s100_card_t apu_card = {
    .name     = "Am9511 APU",
    .reset    = apu_reset,
    .shutdown = apu_shutdown,
    .port_in  = apu_port_in,
    .port_out = apu_port_out,
};

void am9511_card_init(void) {
    static const uint8_t apu_ports[] = { APU_DATA, APU_STATUS };
    g_chip = am_create(APU_STATUS, APU_DATA);
    if (!g_chip) {
        fprintf(stderr, "apu: am_create() failed (out of memory)\n");
        return;
    }
    s100_register(&apu_card, apu_ports, sizeof apu_ports, 0, 0);
    g_installed = 1;
}

int am9511_card_installed(void) {
    return g_installed;
}

uint8_t am9511_card_status(void) {
    return g_chip ? am_status(g_chip) : 0;
}
