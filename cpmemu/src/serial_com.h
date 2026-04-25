#ifndef CPMEMU_SERIAL_COM_H
#define CPMEMU_SERIAL_COM_H

#include <stdint.h>
#include "serial.h"

/* Create a Win32 COM-port serial backend.
 *
 *   port_name   "COM4", "COM12", etc. (no leading slashes — the
 *               backend prepends \\.\ internally so COM10+ work).
 *   baud        9600, 19200, 115200, etc. Anything SetCommState
 *               accepts on the host's driver.
 *   data_bits   5..8.
 *   parity      'N' (none), 'E' (even), 'O' (odd).
 *   stop_bits   1 or 2.
 *
 * Returns NULL on bad parameters or if CreateFile/SetCommState fails;
 * a diagnostic line is printed to stderr first. The factory opens
 * the port immediately — there is no lazy "retry on tick" like the
 * TCP client backend, since a missing COM port is usually a config
 * mistake, not a transient condition. */
serial_backend_t *serial_com_new(const char *port_name,
                                  int baud,
                                  int data_bits,
                                  char parity,
                                  int stop_bits);

#endif
