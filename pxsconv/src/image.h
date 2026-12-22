/* image.h - turn an ordinary picture into an SDI 48K page. */
#ifndef IMAGE_H
#define IMAGE_H

#include <stdint.h>

enum { FIT_FIT, FIT_FILL, FIT_STRETCH };
enum { DITHER_NONE, DITHER_FS, DITHER_ORDERED };
enum { MODE_NYBBLE, MODE_BIT };

typedef struct {
    int mode;                 /* MODE_NYBBLE 378x241x16, MODE_BIT 756x482x2 */
    int fit;
    int dither;
    int grey;                 /* nybble: 16 greys instead of a chosen map */
    int have_palette;         /* use `palette` as given */
    uint8_t palette[16][3];   /* 0-15 per channel */
    uint8_t border[3];        /* 0-255, the --fit borders */
} conv_opts_t;

/* Scale (sw x sh RGB, 8 bits) to the mode's grid, as it will look on a
 * 4:3 screen. Returns malloc'd float RGB (0-255), *tw x *th. */
float *image_scale(const uint8_t *src, int sw, int sh, const conv_opts_t *o,
                   int *tw, int *th);

/* Pick the Colour Map (unless given) and map every pixel to a slot.
 * img (tw x th float RGB) is changed by dithering. idx gets tw*th
 * slots; cm gets the Colour Map (0-15 per channel). */
void image_quantize(float *img, int tw, int th, const conv_opts_t *o,
                    uint8_t *idx, uint8_t cm[16][3]);

/* Slots -> the 48K page (control columns, Colour Map, 82h/83h). */
void image_to_page(const uint8_t *idx, const uint8_t cm[16][3], int mode,
                   uint8_t *page);

#endif
