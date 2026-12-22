/* pxs.h - Cromemco's compressed SDI picture format (.PXS).
 *
 * A .PXS file holds the whole 48K of one 48KTP page, 4000h-FFFFh, in
 * memory order, control columns included: the port 82h/83h bytes at
 * 40F1h/40F2h and the Colour Map at 40F8h (red), 41F8h (green), 42F8h
 * (blue), byte i low nybble = slot 2i, high nybble = slot 2i+1.
 * The format is described in PXS_TOOLS.md. This is a port of the
 * reference code, cpmemu/tests/sdi/pxs.py: encoding the same page gives
 * the same file, byte for byte. */
#ifndef PXS_H
#define PXS_H

#include <stddef.h>
#include <stdint.h>

#define PXS_PAGE    0xC000      /* 4000h-FFFFh */
#define PXS_HDR     0x342       /* header bytes */
#define PXS_P82     0x0F1       /* control bytes, offsets from 4000h */
#define PXS_P83     0x0F2
#define PXS_CMAP_R  0x0F8
#define PXS_CMAP_G  0x1F8
#define PXS_CMAP_B  0x2F8

typedef struct {
    int run_bits, escape, runs;
    size_t used;                /* bytes of the file the picture used */
} pxs_info_t;

/* PXS bytes -> page (PXS_PAGE bytes). 0 = ok, else -1 with err set. */
int pxs_decode(const uint8_t *d, size_t n, uint8_t *page, pxs_info_t *info,
               char *err, size_t errn);

/* Page -> malloc'd PXS bytes (padded to whole 128-byte records).
 * run_bits 0 = try 4-14; min_run 0 = try 2, 3, 4, 6, 8. NULL on error. */
uint8_t *pxs_encode(const uint8_t *page, int run_bits, int min_run,
                    size_t *outlen);

/* Colour Map slots as 0-15 intensities. */
void pxs_colour_map(const uint8_t *page, uint8_t cm[16][3]);
void pxs_set_colour_map(uint8_t *page, const uint8_t cm[16][3]);

/* Draw a page as sdi-display does: 378x241, or 756x482 with the bit
 * option (port 82h F). malloc'd RGB, w*h*3 bytes. */
uint8_t *pxs_render(const uint8_t *page, int *w, int *h);

#endif
