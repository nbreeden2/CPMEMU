#ifndef CPMEMU_AM9511_CARD_H
#define CPMEMU_AM9511_CARD_H

#include <stdint.h>

/* Am9511A APU floating-point coprocessor card.
 *
 * S-100 wrapper around the vendored Z80pack chip emulation in
 * cpmemu/src/am9511/. Claims two ports:
 *   A2h  data    — pop reads pull a byte off the chip's stack;
 *                  push writes feed the chip's stack inbox.
 *   A3h  status  — read returns the status register (busy, sign,
 *                  zero, error code); write is interpreted as an
 *                  operation latch (opcode low 5 bits + format
 *                  flags upper 3).
 *
 * Matches the conventional port assignment used by Z80pack imsaisim
 * and by software like the user's local AM9511.MAC. The chip's RPN
 * stack is 16 bytes - four 32-bit floats or fewer larger operands.
 *
 * The chip core uses host-native double for the actual math and
 * converts on the boundary via cpmemu/src/am9511/floatcnv.c -
 * "feature complete, beta" per upstream README, validated enough
 * to run MBASIC and the bundled Z80pack test suite. */
void am9511_card_init(void);

/* Introspection for MON> APU. installed() returns 1 if the card
 * registered successfully (APU = on and am_create succeeded);
 * status() returns the chip's current status byte (busy / sign /
 * zero / error / carry encoded per the Am9511A datasheet) or 0
 * if the card isn't installed. */
int     am9511_card_installed(void);
uint8_t am9511_card_status(void);

#endif
