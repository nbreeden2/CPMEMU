#ifndef CPMEMU_CROMEMCO_TUART_CARD_H
#define CPMEMU_CROMEMCO_TUART_CARD_H

#include "serial.h"

/* Cromemco TU-ART S-100 wrapper. The vendored chip code in
 * src/cromemco_tuart/ is a single instance for each of three
 * "channels" (0a, 1a, 1b) backed by file-scope globals — they're
 * separate hardware in cromemcosim's standard wiring. We expose
 * one init function per channel; each claims its canonical port
 * range and attaches a serial backend via the HAL.
 *
 * Canonical port layout (from cromemcosim/srcsim/simio.c):
 *   TU-ART 0A: 0x00 status/baud, 0x01 data, 0x02 cmd, 0x03 int,
 *              0x05-0x09 timers 1-5
 *   TU-ART 1A: 0x20-0x24 (status, data, cmd, int, parallel)
 *   TU-ART 1B: 0x50-0x54 (same layout as 1A)
 *
 * 0a wired in C2; 1a + 1b added in C3. Each card has its own init,
 * its own s100 registration, its own backend slot in the HAL.
 */
void cromemco_tuart_0a_init(serial_backend_t *backend);
void cromemco_tuart_1a_init(serial_backend_t *backend);
void cromemco_tuart_1b_init(serial_backend_t *backend);

#endif
