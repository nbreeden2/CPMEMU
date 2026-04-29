#ifndef CPMEMU_IO_H
#define CPMEMU_IO_H

#include <stdint.h>
#include "serial.h"

/* Register the emulator's built-in cards (SIO, FIF, CP-A) with the
 * S-100 card registry. Must be called after s100_init() and before
 * any CPU I/O happens. */
void    io_init(void);

/* Parse an SIO_BACKEND-style spec ("cmd", "tcp:H:P", "tcp-listen:P",
 * "com:COMn:baud,DPS", "file:PATH", "modem:[opts]") into a backend
 * pointer. NULL or empty spec returns the cmd backend. Returns NULL
 * on a malformed/unknown spec (with a diagnostic on stderr). Used by
 * the SIO placeholder card (legacy SIO_BACKEND) and by the SIO-2 /
 * 88-2SIO cards (one spec per channel — SIO2_CHA, SIO2_CHB,
 * SIO88_CHA, SIO88_CHB). */
serial_backend_t *io_pick_backend(const char *spec);

uint8_t io_in (uint8_t port);
void    io_out(uint8_t port, uint8_t value);

/* IMSAI CP-A port FF is two independent things: the DATA switches on
 * the front panel (read via IN A,(FF)) and the Programmed Output LEDs
 * (written via OUT (FF),A). The emulator holds them as separate state.
 * These accessors let the monitor read/write the switch latch. */
uint8_t io_get_switches(void);
void    io_set_switches(uint8_t v);

#endif
