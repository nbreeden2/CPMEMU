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

/* Per-access wait-state side channel. io_in/io_out zero this on entry;
 * cards that need to extend the bus cycle (e.g. D+7A's 5us analog-
 * settling delay) call io_add_wait(N) from inside their port_in/
 * port_out handler to add N T-states. The CPU's IN/OUT instructions
 * read g_io_wait_states after the io_in/io_out call returns and add
 * it to the instruction's cycle count.
 *
 * Cards that don't opt in (most of them) leave g_io_wait_states at 0
 * and the instruction takes its normal 11/12/16/21 cycles. */
extern int g_io_wait_states;
void io_add_wait(int n);

/* IMSAI CP-A port FF is two independent things: the DATA switches on
 * the front panel (read via IN A,(FF)) and the Programmed Output LEDs
 * (written via OUT (FF),A). The emulator holds them as separate state.
 * These accessors let the monitor read/write the switch latch. */
uint8_t io_get_switches(void);
void    io_set_switches(uint8_t v);

/* Per-port write log (MON> LOGIO command). Up to LOGIO_MAX ports can
 * be logged simultaneously, each to its own file. Re-opening a port
 * already being logged replaces that slot's file. Each byte the CPU
 * writes to a watched port is appended as "%02X\n" and fflush'd so the
 * file is durable even if the emulator is killed. */
#define LOGIO_MAX 4

int  io_logio_open(uint8_t port, const char *path);   /* 0 ok, -1 fopen failed, -2 no free slot */
int  io_logio_close_port(uint8_t port);               /* 1 if was active, 0 otherwise */
void io_logio_close_all(void);
int  io_logio_get(int idx, uint8_t *port_out, const char **path_out); /* 1 if slot idx active */

#endif
