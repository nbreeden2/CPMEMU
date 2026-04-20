#include "io.h"
#include "tty.h"
#include "fif.h"
#include <stdio.h>

/* I/O port dispatch.
 *
 * IMSAI 8080 / CP/M BIOS + MEMON/80 port layout:
 *   02h TTY data, 03h TTY status  (SIO-2 channel 0)
 *   04h KBD data, 05h KBD status  (SIO-2 channel 1)
 *   08h SIO1 control
 *   22h AUX data, 23h AUX status  (SIO-2 board #2 channel 0)
 *   24h USR data, 25h USR status  (SIO-2 board #2 channel 1)
 *   28h SIO2 control
 *   F3h MPU-B memory control
 *   F6h IMSAI PTR-300 printer
 *   F7h 8259 PIC
 *   FDh FIF FDC                    (phase 2 — stubbed here)
 *   FFh programmed-output LEDs
 *
 * For phase 1 all SIO data/status ports are tied to one TTY (the host console).
 * Status ports return bit0 = TX ready (always 1), bit1 = RX ready (from TTY).
 * Other ports are stubs: reads return 0xFF, writes are silently ignored.
 */

static int is_sio_data(uint8_t p) {
    return p == 0x02 || p == 0x04 || p == 0x22 || p == 0x24;
}
static int is_sio_status(uint8_t p) {
    return p == 0x03 || p == 0x05 || p == 0x23 || p == 0x25;
}

uint8_t io_in(uint8_t port) {
    if (is_sio_data(port)) {
        /* Blocking-read consumers poll status first; but the monitor may
         * read data unconditionally expecting the char to be there.
         * Block here until a byte is available. */
        return tty_rx();
    }
    if (is_sio_status(port)) {
        uint8_t s = 0x01;                    /* TX always ready */
        if (tty_rx_ready()) s |= 0x02;       /* RX ready */
        return s;
    }
    if (port == 0xFD) return fif_port_in();
    /* Unmapped ports: float-high like an undriven bus. */
    return 0xFF;
}

void io_out(uint8_t port, uint8_t value) {
    if (is_sio_data(port)) {
        tty_tx(value);
        return;
    }
    if (is_sio_status(port)) {
        /* Writes to the 8251 control register during init — ignore. */
        return;
    }
    if (port == 0xFD) {
        fif_port_out(value);
        return;
    }
    if (port == 0xFF) {
        /* LEDs: inverted bits on real hardware; log for visibility. */
        fprintf(stderr, "[LEDs %02X]\n", (unsigned)(~value & 0xFF));
        return;
    }
    /* Everything else silently discarded. */
}
