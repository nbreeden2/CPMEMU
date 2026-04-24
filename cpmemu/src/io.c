#include "io.h"
#include "tty.h"
#include "fif.h"
#include "s100.h"
#include "control.h"

#include <stdio.h>

/* I/O dispatch layer.
 *
 * The CPU calls io_in/io_out, which delegate to the S-100 card
 * registry. Built-in devices live here as s100_card_t instances and
 * are registered by io_init() at startup. New cards (DAZZLER, etc.)
 * can live in their own .c files and self-register the same way.
 *
 * Built-in cards:
 *   SIO — SIO-2 serial ports (02/03, 04/05, 22/23, 24/25) tied to
 *         the host console TTY.
 *   FIF — port FD, bridges to the fdcServer disk service.
 *   CPA — IMSAI CP-A front panel, port FF: OUT drives the Programmed
 *         Output LEDs, IN reads the DATA/SENSE switches. The monitor's
 *         K command manipulates the switch register in this module.
 */

/* ---- SIO card (SIO-2 serial, one console) ----------------------------- */

static int sio_is_data(uint8_t p) {
    return p == 0x02 || p == 0x04 || p == 0x22 || p == 0x24;
}

static uint8_t sio_port_in(uint8_t port) {
    if (sio_is_data(port)) {
        /* Blocking — consumers typically poll status first, but the
         * ROM monitor reads data directly expecting a byte. */
        return tty_rx();
    }
    /* Status port: TX always ready; RX reflects the host queue. */
    uint8_t s = 0x01;
    if (tty_rx_ready()) s |= 0x02;
    return s;
}

static void sio_port_out(uint8_t port, uint8_t val) {
    if (sio_is_data(port)) {
        tty_tx(val);
        control_event_console_output(val);
        return;
    }
    /* Status-port writes are 8251 control-register init; ignore. */
}

static s100_card_t sio_card = {
    .name = "SIO",
    .port_in  = sio_port_in,
    .port_out = sio_port_out,
};

/* ---- FIF card (fdcServer bridge) -------------------------------------- */

static uint8_t fif_card_port_in(uint8_t port) {
    (void)port;
    return fif_port_in();
}

static void fif_card_port_out(uint8_t port, uint8_t val) {
    (void)port;
    fif_port_out(val);
}

static s100_card_t fif_card = {
    .name = "FIF",
    .port_in  = fif_card_port_in,
    .port_out = fif_card_port_out,
};

/* ---- CP-A front panel (port FF: LEDs + DATA switches) ---------------- */

static uint8_t g_switches = 0x00;

uint8_t io_get_switches(void)      { return g_switches; }
void    io_set_switches(uint8_t v) { g_switches = v;    }

#define ANSI_RED    "\033[31m"
#define ANSI_RESET  "\033[0m"

static uint8_t cpa_port_in(uint8_t port) {
    (void)port;
    return g_switches;
}

static void cpa_port_out(uint8_t port, uint8_t val) {
    (void)port;
    /* LEDs are active-low: bit=0 lights the LED, bit=1 dark. Visual
     * shows the physical state (inverted); hex shows what the CPU
     * wrote, so the two pieces are complementary. */
    uint8_t lit = (uint8_t)(~val & 0xFF);
    fputs("[LEDs ", stderr);
    for (int b = 7; b >= 0; b--) {
        if ((lit >> b) & 1) fputs(ANSI_RED   "\xFE", stderr);
        else                fputs(ANSI_RESET "\xF9", stderr);
    }
    fprintf(stderr, ANSI_RESET "][%02X]\n", val);
}

static s100_card_t cpa_card = {
    .name = "CP-A",
    .port_in  = cpa_port_in,
    .port_out = cpa_port_out,
};

/* ---- Thin CPU I/O wrappers ------------------------------------------- */

uint8_t io_in (uint8_t port)              { return s100_port_in(port); }
void    io_out(uint8_t port, uint8_t val) { s100_port_out(port, val); }

/* ---- Init — called once from main after s100_init() ------------------ */

void io_init(void) {
    static const uint8_t sio_ports[] = {
        0x02, 0x03, 0x04, 0x05, 0x22, 0x23, 0x24, 0x25
    };
    static const uint8_t fif_ports[] = { 0xFD };
    static const uint8_t cpa_ports[] = { 0xFF };

    s100_register(&sio_card, sio_ports, sizeof sio_ports, 0, 0);
    s100_register(&fif_card, fif_ports, sizeof fif_ports, 0, 0);
    s100_register(&cpa_card, cpa_ports, sizeof cpa_ports, 0, 0);
}
