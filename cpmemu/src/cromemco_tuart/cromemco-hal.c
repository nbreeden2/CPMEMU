/* cpmemu HAL for the vendored Cromemco TU-ART code.
 *
 * Z80pack's own cromemco-hal.c is ~490 lines of POSIX (pthread,
 * unix_terminal, webtty, generic-at-modem). We don't vendor that.
 * Instead the HAL bridges each TUART port to a cpmemu
 * serial_backend_t (the same vtable SIO-2 / 88-2SIO use), so the
 * TU-ART can drive any backend we already support: CMD console,
 * TCP socket, COM port, etc.
 *
 * Two cpmemu extensions on top of the upstream HAL surface:
 *   cromemco_hal_attach_backend(dev, be)
 *     - wire a backend to a TUART port; called from cromemco_tuart_card
 *   cromemco_hal_tick(void)
 *     - replaces upstream's 1ms timing thread. The chip code clears
 *       TBE on data_out but never re-arms it (upstream did that in a
 *       background thread we don't have). Without periodic poll the
 *       second character output would hang. Also opportunistically
 *       sets RDA when the backend has rx pending.
 */

#include "cromemco-hal.h"
#include "cromemco-tu-art.h"
#include "sim.h"
#include "../serial.h"

#include <stddef.h>

/* The vendored sim.h shim declares cpu_state / cpu_error extern;
 * the only writers are upstream TU-ART lpt-write error paths that
 * assign STOPPED / IOERROR. We provide the storage here and just
 * let it be set without actually halting anything. */
int cpu_state = 0;
int cpu_error = 0;

/* lpt1 / lpt2 are open file descriptors for printer-output files
 * (lpt1.txt, lpt2.txt). Upstream lazy-opens them via creat() on the
 * first parallel-port write. We provide the storage so the linker
 * is happy; if a Cromemco profile ever exercises the parallel ports
 * we'll get a couple of stray .txt files in cwd, which is the same
 * behavior as Z80pack. Phase C2+ can intercept this if we care. */
int lpt1 = 0;
int lpt2 = 0;

const char *tuart_port_name[MAX_TUART_PORT] = {
    "TU-ART 0A",
    "TU-ART 1A",
    "TU-ART 1B",
};

/* Phase C1 fall-through table. Unused in Phase C2 (we route via
 * the backends[] array below) but kept for upstream symbol parity. */
hal_device_t tuart[MAX_TUART_PORT][MAX_HAL_DEV];

static serial_backend_t *backends[MAX_TUART_PORT];

void cromemco_hal_attach_backend(tuart_port_t dev, serial_backend_t *be) {
    if (dev < 0 || dev >= MAX_TUART_PORT) return;
    backends[dev] = be;
}

void cromemco_hal_tick(void) {
    /* Drain the backend's tick first (TCP reconnect, COM port read
     * draining, etc.) so any newly-arrived rx byte is visible on the
     * subsequent rx_ready check. */
    for (int i = 0; i < MAX_TUART_PORT; i++) {
        serial_backend_t *be = backends[i];
        if (be && be->tick) be->tick(be);
    }

    /* Re-arm TBE. The chip clears it on data_out; the host tx is
     * synchronous from our perspective, so it's safe to declare the
     * buffer empty again on the next tick. 0a uses the value 2 =
     * "went empty, transmit-buffer-empty IRQ pending" (z80pack
     * semantics) so the card wrapper's interrupt logic can fire a TBE
     * interrupt if the guest armed one; it then drops it back to 1.
     * The status read only tests for non-zero, so 2 still reads ready. */
    if (!uart0a_tbe) uart0a_tbe = 2;
    if (!uart1a_tbe) uart1a_tbe = 1;
    if (!uart1b_tbe) uart1b_tbe = 1;

    /* Set RDA when the backend has a byte. The chip only consumes
     * rda in data_in; we leave it set until data_in is called. */
    if (!uart0a_rda && backends[TUART0A] &&
        backends[TUART0A]->rx_ready(backends[TUART0A])) {
        uart0a_rda = 1;
    }
    if (!uart1a_rda && backends[TUART1A] &&
        backends[TUART1A]->rx_ready(backends[TUART1A])) {
        uart1a_rda = 1;
    }
    if (!uart1b_rda && backends[TUART1B] &&
        backends[TUART1B]->rx_ready(backends[TUART1B])) {
        uart1b_rda = 1;
    }
}

void hal_reset(void) {
    for (int i = 0; i < MAX_TUART_PORT; i++) {
        serial_backend_t *be = backends[i];
        if (be && be->reset) be->reset(be);
    }
}

void hal_status_in(tuart_port_t dev, BYTE *stat) {
    /* Only the 1a/1b chip paths call this and they only use the
     * "alive" bit. 0a builds its status from uart0a_tbe/rda
     * directly without consulting the HAL. */
    if (stat) *stat = (backends[dev] != NULL) ? 0x04 : 0x00;
}

int hal_data_in(tuart_port_t dev) {
    if (dev < 0 || dev >= MAX_TUART_PORT) return -1;
    serial_backend_t *be = backends[dev];
    if (!be) return -1;
    if (!be->rx_ready(be)) return -1;
    return be->rx(be);
}

void hal_data_out(tuart_port_t dev, BYTE data) {
    if (dev < 0 || dev >= MAX_TUART_PORT) return;
    serial_backend_t *be = backends[dev];
    if (be) be->tx(be, data);
}

int hal_alive(tuart_port_t dev) {
    if (dev < 0 || dev >= MAX_TUART_PORT) return 0;
    return backends[dev] != NULL;
}
