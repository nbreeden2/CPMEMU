/* serial_com_posix.c - com: serial backend on Linux (LINUX_PORT.md section
 * 6.6): a host serial device such as /dev/ttyUSB0, opened raw with termios
 * through common/hostserial.h. Same shape as serial_com_win.c: tick()
 * pumps bytes from the device into a ring buffer, rx()/rx_ready() drain
 * the ring. If the device goes away (USB adapter pulled) the port is
 * closed and the channel goes quiet.
 *
 *   SIO2_CHA = com:/dev/ttyUSB0:9600,8N1 */

#include "bglog.h"
#include "serial_com.h"
#include "tty.h"
#include "plat.h"
#include "hostserial.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RX_BUFSZ 256

typedef struct {
    serial_backend_t base;
    char             name_buf[300];  /* "com:/dev/ttyUSB0:9600,8N1" */
    hostser_t        port;
    uint8_t          rx_buf[RX_BUFSZ];
    int              rx_head;
    int              rx_tail;
} com_backend_t;

static int  ring_empty(com_backend_t *c) { return c->rx_head == c->rx_tail; }
static int  ring_space(com_backend_t *c) {
    return (c->rx_tail - c->rx_head - 1 + RX_BUFSZ) % RX_BUFSZ;
}

static void ring_put(com_backend_t *c, uint8_t b) {
    int next = (c->rx_head + 1) % RX_BUFSZ;
    if (next == c->rx_tail) return;
    c->rx_buf[c->rx_head] = b;
    c->rx_head = next;
}

static uint8_t ring_get(com_backend_t *c) {
    uint8_t b = c->rx_buf[c->rx_tail];
    c->rx_tail = (c->rx_tail + 1) % RX_BUFSZ;
    return b;
}

/* Move what the device has into the ring; bytes that don't fit stay in
 * the kernel's buffer until the ring drains. */
static void pump_recv(com_backend_t *c) {
    while (hostser_is_open(&c->port)) {
        uint8_t buf[64];
        int room = ring_space(c);
        if (room <= 0) return;
        long got = hostser_read(&c->port, buf, (size_t)(room < 64 ? room : 64));
        if (got < 0) {
            bglog("%s: %s, closing", c->base.name, c->port.err);
            return;
        }
        if (got == 0) return;
        for (long i = 0; i < got; i++) ring_put(c, buf[i]);
    }
}

static int com_rx_ready(serial_backend_t *b) {
    com_backend_t *c = (com_backend_t *)b;
    if (!ring_empty(c)) return 1;
    pump_recv(c);
    return !ring_empty(c);
}

static uint8_t com_rx(serial_backend_t *b) {
    com_backend_t *c = (com_backend_t *)b;
    /* Same discipline as the TCP backend: wait on the ring, pump the
     * device each pass, give way to stop and break-to-monitor. */
    while (ring_empty(c)) {
        if (tty_stop_requested()) return 0;
        if (tty_monitor_requested()) return 0;
        pump_recv(c);
        if (ring_empty(c)) {
            tty_pump_stdin();
            tty_invoke_idle_hook();
            Sleep(1);
        }
    }
    return ring_get(c);
}

static void com_tx(serial_backend_t *b, uint8_t val) {
    com_backend_t *c = (com_backend_t *)b;
    if (!hostser_is_open(&c->port)) return;
    if (hostser_write(&c->port, &val, 1) != 0)
        bglog("%s: %s, closing", c->base.name, c->port.err);
}

static void com_tick(serial_backend_t *b) { pump_recv((com_backend_t *)b); }

static void com_shutdown(serial_backend_t *b) {
    hostser_close(&((com_backend_t *)b)->port);
}

serial_backend_t *serial_com_new(const char *port_name, int baud, int data_bits,
                                 char parity, int stop_bits) {
    if (!port_name || !*port_name) {
        fprintf(stderr, "serial_com: empty port name\n");
        return NULL;
    }
    if (baud <= 0) {
        fprintf(stderr, "serial_com: bad baud %d\n", baud);
        return NULL;
    }
    if (data_bits < 5 || data_bits > 8) {
        fprintf(stderr, "serial_com: bad data bits %d\n", data_bits);
        return NULL;
    }
    if (parity != 'N' && parity != 'E' && parity != 'O') {
        fprintf(stderr, "serial_com: bad parity '%c' (use N/E/O)\n", parity);
        return NULL;
    }
    if (stop_bits != 1 && stop_bits != 2) {
        fprintf(stderr, "serial_com: bad stop bits %d (use 1 or 2)\n", stop_bits);
        return NULL;
    }
    com_backend_t *c = (com_backend_t *)calloc(1, sizeof *c);
    if (!c) return NULL;
    if (hostser_open(&c->port, port_name, (unsigned long)baud, data_bits,
                     parity, stop_bits) != 0) {
        fprintf(stderr, "serial_com: %s\n", c->port.err);
        free(c);
        return NULL;
    }
    snprintf(c->name_buf, sizeof c->name_buf, "com:%s:%d,%d%c%d",
             port_name, baud, data_bits, parity, stop_bits);
    c->base.name     = c->name_buf;
    c->base.rx_ready = com_rx_ready;
    c->base.rx       = com_rx;
    c->base.tx       = com_tx;
    c->base.tick     = com_tick;
    c->base.shutdown = com_shutdown;
    fprintf(stderr, "%s: opened\n", c->base.name);
    return &c->base;
}
