#ifndef CPMEMU_SIO2_H
#define CPMEMU_SIO2_H

#include <stdint.h>
#include "serial.h"

/* IMSAI / Cromemco SIO-2: two Intel 8251 USART channels.
 *
 * Layout, relative to a configurable port_base:
 *   port_base+0  Channel A data
 *   port_base+1  Channel A control/status
 *   port_base+2  Channel B data
 *   port_base+3  Channel B control/status
 *   port_base+6  Card-level control (CARRIER DETECT init bits)
 *                — accepted and silently ignored, the BIOS only
 *                writes here at boot and never reads it back.
 *
 * 8251 status byte (read of control port):
 *   bit 0  TxRDY      — TX register empty (we always set)
 *   bit 1  RxRDY      — RX byte available
 *   bit 2  TxEMPTY    — TX serializer empty (we always set)
 *
 * Each channel binds to its own serial_backend_t. NULL = absent
 * (the channel's two ports stay inert). Up to two SIO-2 cards are
 * supported; typical IMSAI/Cromemco systems put the first at
 * port_base 0x02 (TTY+KBD) and the second at 0x22 (AUX+USR).
 *
 * Replaces the placeholder SIO card when the user opts in via the
 * CPMEMU.CNF SIO2_CHA/CHB or SIO2B_CHA/CHB keys. */
/* baud_a / baud_b are optional per-channel TxRDY throttles. 0 = unthrottled
 * (TxRDY always set, period-authentic for an emulated host with no host-CPU
 * cap). Non-zero gates TxRDY for one 10-bit-time interval per byte at the
 * given rate, so the 8080's UART polling loops pace correctly regardless of
 * host CPU speed. Useful when CPU_SPEED is 0 (unlimited) and downstream
 * software (e.g. tek-display at 1200/9600 baud) can't keep up with raw
 * host-CPU byte rates. */
void sio2_init(uint8_t port_base,
               serial_backend_t *cha,
               serial_backend_t *chb,
               int               baud_a,
               int               baud_b);

#endif
