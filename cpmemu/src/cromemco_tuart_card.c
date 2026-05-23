#include "cromemco_tuart_card.h"
#include "s100.h"
#include "config.h"
/* sim.h must precede cromemco-tu-art.h - the upstream header uses
 * BYTE in its prototypes but doesn't include sim.h itself. */
#include "cromemco_tuart/sim.h"
#include "cromemco_tuart/cromemco-tu-art.h"
#include "cromemco_tuart/cromemco-hal.h"

#include <stdio.h>

/* Thin s100 wrapper over the vendored TU-ART chip code. The chip
 * itself owns its state in file-scope globals (uart0a_*); this
 * wrapper just dispatches CPU port I/O to the right chip function
 * and pumps the HAL tick once per s100 tick. */

static uint8_t card0a_port_in(uint8_t port) {
    switch (port) {
        case 0x00: return cromemco_tuart_0a_status_in();
        case 0x01: return cromemco_tuart_0a_data_in();
        case 0x03: return cromemco_tuart_0a_interrupt_in();
        /* 0x02 (command) and 0x05-0x09 (timers) are out-only in the
         * cromemcosim canonical wiring. Reads to those ports on real
         * hardware float the bus; mirror that with 0xFF. */
        default:   return 0xFF;
    }
}

static void card0a_port_out(uint8_t port, uint8_t val) {
    switch (port) {
        case 0x00: cromemco_tuart_0a_baud_out      (val); break;
        case 0x01: cromemco_tuart_0a_data_out      (val); break;
        case 0x02: cromemco_tuart_0a_command_out   (val); break;
        case 0x03: cromemco_tuart_0a_interrupt_out (val); break;
        case 0x05: cromemco_tuart_0a_timer1_out    (val); break;
        case 0x06: cromemco_tuart_0a_timer2_out    (val); break;
        case 0x07: cromemco_tuart_0a_timer3_out    (val); break;
        case 0x08: cromemco_tuart_0a_timer4_out    (val); break;
        case 0x09: cromemco_tuart_0a_timer5_out    (val); break;
        default: break;
    }
}

static void card0a_reset(void) {
    cromemco_tuart_reset();
    hal_reset();
}

static void card0a_tick(void) {
    cromemco_hal_tick();
}

static s100_card_t tuart0a_card = {
    .name     = "Cromemco TU-ART 0A",
    .port_in  = card0a_port_in,
    .port_out = card0a_port_out,
    .reset    = card0a_reset,
    .tick     = card0a_tick,
};

/* 0a canonical ports: status/baud, data, command, interrupt, then
 * the five timer-out ports. Port 0x04 (parallel) is intentionally
 * unclaimed — the cromemcosim wiring omits it on the master TU-ART. */
static const uint8_t tuart0a_ports[] = {
    0x00, 0x01, 0x02, 0x03,
    0x05, 0x06, 0x07, 0x08, 0x09,
};

void cromemco_tuart_0a_init(serial_backend_t *backend) {
    cromemco_hal_attach_backend(TUART0A, backend);
    /* One-time chip reset to put all three internal channels into a
     * known state (TBE armed, RDA clear, timers idle). Subsequent
     * RESETs come via card0a_reset on system RESET. */
    cromemco_tuart_reset();
    s100_register(&tuart0a_card,
                  tuart0a_ports, sizeof tuart0a_ports,
                  0, 0);
    log_status("tuart0a: backend=%s\n",
               backend ? backend->name : "(none)");
}
