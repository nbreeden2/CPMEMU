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
 *   FFh CP-A front panel — DATA switches (in), LED latch (out)
 *
 * For phase 1 all SIO data/status ports are tied to one TTY (the host console).
 * Status ports return bit0 = TX ready (always 1), bit1 = RX ready (from TTY).
 * Other ports are stubs: reads return 0xFF, writes are silently ignored.
 */

/* CP-A DATA switches. Default 0x00 (all down). The monitor's K command
 * sets this; IN A,(FF) reads it. Independent of the LED output latch. */
static uint8_t g_switches = 0x00;

uint8_t io_get_switches(void)        { return g_switches; }
void    io_set_switches(uint8_t v)   { g_switches = v; }

/* ANSI red for lit LEDs, reset for dim. Requires ENABLE_VIRTUAL_TERMINAL_
 * PROCESSING on the stderr handle — tty_init sets that up. */
#define ANSI_RED    "\033[31m"
#define ANSI_RESET  "\033[0m"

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
    if (port == 0xFF) return g_switches;     /* CP-A DATA switches */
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
        /* CP-A Programmed Output LEDs. Active-low on real hardware:
         * bit=0 lights the LED. Visual shows the physical state (what
         * you'd see on the panel); the hex after shows the raw byte
         * the CPU wrote, so the two pieces of the display are
         * complementary rather than redundant. */
        uint8_t lit = (uint8_t)(~value & 0xFF);
        fputs("[LEDs ", stderr);
        for (int b = 7; b >= 0; b--) {
            if ((lit >> b) & 1) fputs(ANSI_RED   "\xFE", stderr);
            else                fputs(ANSI_RESET "\xF9", stderr);
        }
        fprintf(stderr, ANSI_RESET "][%02X]\n", value);
        return;
    }
    /* Everything else silently discarded. */
}
