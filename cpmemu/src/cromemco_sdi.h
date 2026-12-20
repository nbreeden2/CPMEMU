#ifndef CPMEMU_CROMEMCO_SDI_H
#define CPMEMU_CROMEMCO_SDI_H

#include <stdint.h>

/* Cromemco SDI (Standard Display Interface) S-100 graphics card.
 *
 * A two-board DMA colour-graphics card: 16-colour palette, up to
 * 756x482, nybble/bit-mapped modes, windowing, auto-fill. See
 * SDI_CARD.md for the full design.
 *
 * S1 scope (this file): the bus-visible port surface only —
 *   80h OUT : Colour Map data byte 1 (RRRR CCCC = red + slot code)
 *   81h OUT : Colour Map data byte 2 (BBBB GGGG = blue + green);
 *             the 81h write commits the pending slot.
 *   82h OUT : control register  (E S D R C F B A)
 *   82h IN  : status register   (VG VS HG ODD .. .. .. ..)
 *   83h OUT : secondary control (.. .. .. .. AF IN PI TP)
 *
 * The status bits are synthesized from a wall-clock timer
 * (QueryPerformanceCounter) so a tight `IN 82h` poll loop — which
 * costs no emulated cycles here — still sees VS/VG/HG toggle at the
 * real ~60 Hz / 15.734 kHz rates. No frame buffer is pushed and no
 * display process is contacted yet; that arrives in S2/S3.
 *
 * host may be NULL (no external display wanted). port 0 -> default
 * 13752. Both are stored for the S2 display-streaming work; S1
 * ignores them beyond the MON> CARDS status line. */
void cromemco_sdi_card_init(const char *host_or_null, uint16_t port,
                            int n_48ktp);

/* Power-on: fill the 48KTP pages with random data (or zeros). */
void cromemco_sdi_power_on(int random);

#endif
