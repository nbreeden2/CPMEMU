/* serial_com_posix.c - host serial ports on Linux. Not built yet: the
 * termios backend comes in phase 3 (LINUX_PORT.md section 6.6). Until
 * then a com: backend fails to open, and the channel is idle. */

#include "serial_com.h"
#include <stdio.h>

serial_backend_t *serial_com_new(const char *port_name, int baud,
                                 int data_bits, char parity, int stop_bits) {
    (void)baud; (void)data_bits; (void)parity; (void)stop_bits;
    fprintf(stderr, "serial_com: host serial ports are not supported on "
                    "Linux yet (%s)\n", port_name ? port_name : "");
    return NULL;
}
