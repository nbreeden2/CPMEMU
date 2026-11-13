#ifndef CPMEMU_DAZZLER_H
#define CPMEMU_DAZZLER_H

#include <stdint.h>

/* Cromemco DAZZLER S-100 graphics card emulation. Registers ports 0E
 * (control + vblank status) and 0F (mode) with the S-100 card registry
 * and, if a display address is provided, streams 2K framebuffers at
 * ~30Hz to a separate display program over TCP.
 *
 * The card is registered unconditionally — programs that write to
 * ports 0E/0F work whether or not a display is attached. Only the
 * frame streaming is gated on having a display target.
 *
 * Port semantics (from Cromemco DAZZLER8 + d64x64.mac):
 *   0E write: bit 7 = enable, bits 6:0 = FBBASE >> 1
 *             (FBBASE = (val & 0x7F) << 9, 512-byte aligned)
 *   0E read : bit 6 = active scan flag. HIGH during visible raster,
 *             LOW during vertical blank (~10% of a 60Hz cycle).
 *             d64x64.mac's DZWAIT loops on bit 6 to find the vblank
 *             window for tear-free buffer swaps.
 *   0F write: mode byte. 0x3F = 64×64, 16-color, 2K, RGB.
 */
/* `base` is the strapped port pair (DAZZLER_BASE, normally 0x0E): the
 * register described above as 0E is base, 0F is base + 1. */
void dazzler_init(const char *host_or_null, uint16_t port, uint8_t base);

/* The port the card was installed at (its "0E" register). */
uint8_t dazzler_port_base(void);

/* Live state read out by the control protocol's dazzler.state RPC.
 * fbbase is the actual 512-byte-aligned framebuffer base derived from
 * the most recent OUT 0E (in [0x0000, 0xFE00]). mode is the most
 * recent OUT 0F (resolution + foreground color). enable is bit 7 of
 * port 0E. */
void dazzler_get_state(int *enable, uint16_t *fbbase, uint8_t *mode);

#endif
