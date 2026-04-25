#include "serial_com.h"
#include "tty.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* COM-port serial backend. Wraps a Win32 file handle in synchronous
 * mode with COMMTIMEOUTS configured so reads return immediately
 * with whatever bytes are available (or 0 if none) and writes don't
 * block. tick() pumps any pending bytes from the OS into a ring
 * buffer; rx()/rx_ready() drain the ring without ever calling the
 * Win32 I/O functions on the hot path.
 *
 * Same shape as serial_tcp.c minus the connection state machine —
 * a COM port is either open or unrecoverable. If the user pulls a
 * USB-serial dongle the next ReadFile/WriteFile fails and we close
 * the handle; the backend goes silent (TX drops, RX blocks forever).
 * Reopen-on-disconnect can come later if it's worth the complexity. */

#define RX_BUFSZ 256

typedef struct {
    serial_backend_t base;
    char             name_buf[40];   /* "com:COM12:115200,8N1" */
    HANDLE           h;

    uint8_t          rx_buf[RX_BUFSZ];
    int              rx_head;
    int              rx_tail;
} com_backend_t;

/* ----- Ring buffer ---------------------------------------------------- */

static int  ring_empty(com_backend_t *c) { return c->rx_head == c->rx_tail; }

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

/* ----- Pump: drain the OS read queue into the ring once. ------------- */

static void pump_recv(com_backend_t *c) {
    if (c->h == INVALID_HANDLE_VALUE) return;
    for (;;) {
        uint8_t buf[64];
        DWORD got = 0;
        if (!ReadFile(c->h, buf, sizeof buf, &got, NULL)) {
            /* Hard failure (device removed, driver glitch). Close
             * the handle so we stop trying. */
            DWORD err = GetLastError();
            fprintf(stderr, "%s: ReadFile failed (err %lu), closing\n",
                    c->base.name, (unsigned long)err);
            CloseHandle(c->h);
            c->h = INVALID_HANDLE_VALUE;
            return;
        }
        if (got == 0) return;       /* nothing pending right now */
        for (DWORD i = 0; i < got; i++) ring_put(c, buf[i]);
    }
}

/* ----- serial_backend_t vtable ---------------------------------------- */

static int com_rx_ready(serial_backend_t *b) {
    com_backend_t *c = (com_backend_t *)b;
    if (!ring_empty(c)) return 1;
    pump_recv(c);
    return !ring_empty(c);
}

static uint8_t com_rx(serial_backend_t *b) {
    com_backend_t *c = (com_backend_t *)b;
    /* Same blocking discipline as the TCP backend: spin on the ring,
     * pump from the OS each pass, honor stop and break-to-monitor
     * signals so the user never gets stuck waiting on a quiet UART. */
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
    if (c->h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    if (!WriteFile(c->h, &val, 1, &written, NULL)) {
        DWORD err = GetLastError();
        fprintf(stderr, "%s: WriteFile failed (err %lu), closing\n",
                c->base.name, (unsigned long)err);
        CloseHandle(c->h);
        c->h = INVALID_HANDLE_VALUE;
        return;
    }
    /* written == 0 with our zero-timeout COMMTIMEOUTS just means
     * the OS write buffer was full — drop the byte, matching real
     * UART behavior under flow control. */
}

static void com_tick(serial_backend_t *b) {
    pump_recv((com_backend_t *)b);
}

static void com_shutdown(serial_backend_t *b) {
    com_backend_t *c = (com_backend_t *)b;
    if (c->h != INVALID_HANDLE_VALUE) {
        CloseHandle(c->h);
        c->h = INVALID_HANDLE_VALUE;
    }
}

/* ----- Factory --------------------------------------------------------- */

serial_backend_t *serial_com_new(const char *port_name,
                                  int baud,
                                  int data_bits,
                                  char parity,
                                  int stop_bits) {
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

    /* \\.\COMn form works for all port numbers including COM10+. */
    char path[32];
    snprintf(path, sizeof path, "\\\\.\\%s", port_name);

    HANDLE h = CreateFileA(path,
                           GENERIC_READ | GENERIC_WRITE,
                           0,                     /* exclusive */
                           NULL,
                           OPEN_EXISTING,
                           0,                     /* synchronous */
                           NULL);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "serial_com: cannot open %s (err %lu)\n",
                port_name, (unsigned long)GetLastError());
        return NULL;
    }

    DCB dcb;
    memset(&dcb, 0, sizeof dcb);
    dcb.DCBlength = sizeof dcb;
    if (!GetCommState(h, &dcb)) {
        fprintf(stderr, "serial_com: GetCommState failed (err %lu)\n",
                (unsigned long)GetLastError());
        CloseHandle(h);
        return NULL;
    }
    dcb.BaudRate = (DWORD)baud;
    dcb.ByteSize = (BYTE)data_bits;
    dcb.Parity   = (parity == 'E') ? EVENPARITY :
                   (parity == 'O') ? ODDPARITY  : NOPARITY;
    dcb.StopBits = (stop_bits == 2) ? TWOSTOPBITS : ONESTOPBIT;
    /* No hardware or software flow control — we want raw bytes.
     * Real CP/M software didn't expect host-driven flow control
     * either; modems used XON/XOFF in band when needed. */
    dcb.fOutxCtsFlow  = FALSE;
    dcb.fOutxDsrFlow  = FALSE;
    dcb.fDtrControl   = DTR_CONTROL_ENABLE;
    dcb.fRtsControl   = RTS_CONTROL_ENABLE;
    dcb.fInX          = FALSE;
    dcb.fOutX         = FALSE;
    dcb.fBinary       = TRUE;
    if (!SetCommState(h, &dcb)) {
        fprintf(stderr, "serial_com: SetCommState failed (err %lu)\n",
                (unsigned long)GetLastError());
        CloseHandle(h);
        return NULL;
    }

    /* Make ReadFile/WriteFile return immediately with whatever's
     * available — no blocking. With ReadIntervalTimeout=MAXDWORD
     * and both totals = 0, ReadFile returns instantly: with bytes
     * if any are queued, or 0 bytes if not. WriteFile with both
     * timeouts = 0 returns whatever the OS could buffer right now. */
    COMMTIMEOUTS to;
    to.ReadIntervalTimeout         = MAXDWORD;
    to.ReadTotalTimeoutMultiplier  = 0;
    to.ReadTotalTimeoutConstant    = 0;
    to.WriteTotalTimeoutMultiplier = 0;
    to.WriteTotalTimeoutConstant   = 0;
    if (!SetCommTimeouts(h, &to)) {
        fprintf(stderr, "serial_com: SetCommTimeouts failed (err %lu)\n",
                (unsigned long)GetLastError());
        CloseHandle(h);
        return NULL;
    }

    com_backend_t *c = (com_backend_t *)calloc(1, sizeof *c);
    if (!c) {
        CloseHandle(h);
        return NULL;
    }
    c->h = h;
    snprintf(c->name_buf, sizeof c->name_buf, "com:%s:%d,%d%c%d",
             port_name, baud, data_bits, parity, stop_bits);

    c->base.name     = c->name_buf;
    c->base.rx_ready = com_rx_ready;
    c->base.rx       = com_rx;
    c->base.tx       = com_tx;
    c->base.tick     = com_tick;
    c->base.shutdown = com_shutdown;
    /* reset: NULL — DTR-toggle reset of attached hardware is a
     * future feature, not the same thing as CPU reset. */

    fprintf(stderr, "%s: opened\n", c->base.name);
    return &c->base;
}
