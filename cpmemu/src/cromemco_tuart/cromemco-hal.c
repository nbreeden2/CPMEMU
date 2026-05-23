/* cpmemu HAL for the vendored Cromemco TU-ART code.
 *
 * Phase C1 implementation: stubs. Provides the storage and
 * function symbols the vendored cromemco-tu-art.c expects, but no
 * actual I/O happens yet. Phase C2 will wire this to our
 * serial_backend_t so the TU-ART becomes a real console.
 *
 * Z80pack's own cromemco-hal.c is ~490 lines of POSIX (pthread,
 * unix_terminal, webtty, generic-at-modem). We're not vendoring
 * that - we'll grow a Windows-friendly HAL from scratch that just
 * dispatches to our existing serial backends. */

#include "cromemco-hal.h"
#include "sim.h"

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

/* Phase C1: empty fall-through table. Phase C2 populates with
 * stdio/socket/file backends bridged to serial_backend_t. */
hal_device_t tuart[MAX_TUART_PORT][MAX_HAL_DEV];

void hal_reset(void) {
    /* No state to reset in Phase C1. */
}

void hal_status_in(tuart_port_t dev, BYTE *stat) {
    (void)dev;
    /* Default to "no RDA, TBE always set" so the TU-ART data-out
     * paths complete instead of spinning forever. Phase C2 fills
     * in real status from the backend. */
    if (stat) *stat = 0x04;   /* TBE = bit 2 in TU-ART status byte */
}

int hal_data_in(tuart_port_t dev) {
    (void)dev;
    return 0;
}

void hal_data_out(tuart_port_t dev, BYTE data) {
    (void)dev; (void)data;
    /* Discard in Phase C1. Phase C2 forwards to backend->tx. */
}

int hal_alive(tuart_port_t dev) {
    (void)dev;
    return 0;
}
