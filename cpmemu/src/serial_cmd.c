#include "serial.h"
#include "tty.h"
#include "control.h"

/* CMD backend — wraps the host-console tty module.
 *
 * There is only one physical stdio pair on the host, so this backend
 * is a file-scope singleton. Any serial card bound to this backend
 * becomes "the host console": its TX bytes go to stdout, its RX reads
 * pull from the keyboard queue, and outbound bytes are announced to
 * the control protocol as console events (matching prior behavior
 * when sio_port_out called control_event_console_output directly).
 *
 * The blocking rx() cooperates with the emulator's idle hook via
 * tty_rx, so cards continue to tick while CP/M is parked on a
 * console read. */

static int cmd_rx_ready(serial_backend_t *b) {
    (void)b;
    return tty_rx_ready();
}

static uint8_t cmd_rx(serial_backend_t *b) {
    (void)b;
    return tty_rx();
}

static void cmd_tx(serial_backend_t *b, uint8_t val) {
    (void)b;
    tty_tx(val);
    control_event_console_output(val);
}

static serial_backend_t cmd_backend = {
    .name     = "cmd",
    .rx_ready = cmd_rx_ready,
    .rx       = cmd_rx,
    .tx       = cmd_tx,
};

serial_backend_t *serial_cmd_get(void) {
    return &cmd_backend;
}
