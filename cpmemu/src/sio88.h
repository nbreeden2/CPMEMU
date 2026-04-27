#ifndef CPMEMU_SIO88_H
#define CPMEMU_SIO88_H

#include <stdint.h>
#include "serial.h"

/* MITS / Altair 88-2SIO: two Motorola 6850 ACIA channels.
 *
 * Layout, relative to a configurable port_base:
 *   port_base+0  Channel A control/status
 *   port_base+1  Channel A data
 *   port_base+2  Channel B control/status
 *   port_base+3  Channel B data
 *
 * No card-level control port — unlike the IMSAI SIO-2, the 6850
 * keeps all of its config inside the per-channel control register.
 *
 * 6850 status byte (read of control port):
 *   bit 0  RDRF  — receive data register full
 *   bit 1  TDRE  — transmit data register empty (we always set)
 *
 * Bit positions are swapped vs the 8251 (TxRDY=0/RxRDY=1) and the
 * data/status port address ordering is reversed too — software
 * written for one chip does not work as-is on the other.
 *
 * Up to two cards supported; common Altair systems used a single
 * 88-2SIO at port_base 0x10. */
/* baud_a / baud_b: optional per-channel TxRDY (TDRE) throttle. Same
 * semantics as sio2_init — see sio2.h. 0 = unthrottled (TDRE always
 * set). */
void sio88_init(uint8_t port_base,
                serial_backend_t *cha,
                serial_backend_t *chb,
                int               baud_a,
                int               baud_b);

#endif
