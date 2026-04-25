#ifndef CPMEMU_SERIAL_TCP_H
#define CPMEMU_SERIAL_TCP_H

#include <stdint.h>
#include "serial.h"

/* Create a TCP serial backend that connects to host:port as a client.
 * Returns a pointer that stays valid for the process lifetime (the
 * backend owns its memory until shutdown). Returns NULL on allocation
 * failure or on an invalid host (must be dotted-quad IPv4 today; no
 * DNS). The returned pointer is handed to a serial card as its
 * backend — see io.c.
 *
 * The connection is opened lazily and reconnects on drop, using the
 * same non-blocking connect + select-based poll pattern as dazzler.c.
 * Neither connect nor send ever blocks the CPU loop. */
serial_backend_t *serial_tcp_new(const char *host, uint16_t port);

/* Create a listening TCP serial backend. Binds 127.0.0.1:port,
 * accepts one client at a time. When the client disconnects, the
 * listener goes back to accepting. Intended for letting PuTTY /
 * teraterm / any raw-TCP terminal program attach to cpmemu as the
 * console. No authentication — localhost-only bind is the safety net.
 *
 * accept() is non-blocking; nothing on this path ever blocks the CPU. */
serial_backend_t *serial_tcp_listen(uint16_t port);

#endif
