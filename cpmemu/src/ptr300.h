#ifndef CPMEMU_PTR300_H
#define CPMEMU_PTR300_H

#include <stdint.h>
#include "serial.h"

/* IMSAI PTR-300 line printer interface card.
 *
 * Single port (default 0xF6) used for both status and data:
 *   IN  port  → status byte. Bit 2 (0x04) = ready, bit 0..1/3..7 = 0.
 *               Reading 0xFF historically meant "no card on the bus";
 *               the IMSAI BIOS checks for that explicitly. We never
 *               return 0xFF when a backend is configured.
 *   OUT port  → data byte. Hands the byte to the configured backend
 *               (file: for capture, tcp: for a JetDirect-style network
 *               printer, com: for a real serial printer, etc.).
 *
 * The BIOS in cpm2260k routes LST: through this port — see
 * BIOS.ASM's PRINTER EQU 0F6H. Other CP/M BIOSes that wired their
 * line printer the same way will Just Work; ones that used a
 * different port want a different card or a port_base override.
 *
 * Replace SIO_BACKEND with PTR300_BACKEND in CPMEMU.CNF to wire
 * the printer up. The two are independent — you can have an SIO
 * console and a PTR-300 printer at the same time.
 *
 * idle_ms: auto-FF idle timeout. After idle_ms milliseconds with no
 *   LST output, the card sends a single form feed (0x0C) on the
 *   backend's behalf — most network printers won't actually eject a
 *   page until they see a FF, so this lets PIP LST:=FILE.TXT print
 *   without the user manually appending one. 0 disables the feature
 *   (bytes pass through verbatim, no auto-FF). The timer is rearmed
 *   only by *low-ASCII content* bytes (val < 0x80); printer command
 *   bytes (0x80+) and explicit FFs don't arm — keeps the BIOS
 *   cold-boot init byte (0x80) from triggering a blank page. */
void ptr300_init(uint8_t port_base, serial_backend_t *backend, int idle_ms);

#endif
