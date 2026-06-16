/* fif_geom.c — disk geometries + sector-skew translation.
 *
 * Ported from fifDirSrv 0.2.0  fdc/disk/geometry.py.
 * LOCAL USE ONLY (see README.md).
 */

#include "fif_geom.h"

#include <string.h>

/* IBM 3740 8" SSSD sector interleave (1-based), 26 sectors. */
static const int TRANS8[26] = {
    1, 7, 13, 19, 25, 5, 11, 17, 23, 3, 9, 15, 21,
    2, 8, 14, 20, 26, 6, 12, 18, 24, 4, 10, 16, 22
};

const fif_geom_t FIF_GEOM_DSK = {
    .sectors = 26, .blksize = 1024, .dirsize = 64,
    .disksize = 243, .offset = 2, .tracks = 77,
    .trans = TRANS8, .trans_len = 26,
    .rpm = 360, .step_time = 0.008,
};

const fif_geom_t FIF_GEOM_HDD = {
    .sectors = 128, .blksize = 2048, .dirsize = 1024,
    .disksize = 2040, .offset = 0, .tracks = 255,
    .trans = NULL, .trans_len = 0,
    .rpm = 3000, .step_time = 0.001,
};

const fif_geom_t *fif_geom_for_ext(const char *ext) {
    if (ext == NULL) return NULL;
    if (*ext == '.') ext++;                 /* tolerate leading dot */
    /* case-insensitive compare against "dsk" / "hdd" */
    char e[4] = {0};
    for (int i = 0; i < 3 && ext[i]; i++) {
        char c = ext[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        e[i] = c;
    }
    if (strcmp(e, "dsk") == 0) return &FIF_GEOM_DSK;
    if (strcmp(e, "hdd") == 0) return &FIF_GEOM_HDD;
    return NULL;
}

int fif_geom_blk_mode(const fif_geom_t *g) {
    return g->disksize > 255;
}

int fif_geom_exm(const fif_geom_t *g) {
    if (fif_geom_blk_mode(g))
        return (g->blksize / 2048) - 1;
    return (g->blksize / 1024) - 1;
}

int fif_geom_records_per_extent(const fif_geom_t *g) {
    return 128 * (fif_geom_exm(g) + 1);
}

int fif_geom_translate_sector(const fif_geom_t *g, int logical_sec) {
    if (g->trans == NULL) return logical_sec;
    return g->trans[logical_sec] - 1;
}

int fif_geom_reverse_translate(const fif_geom_t *g, int physical_sec) {
    if (g->trans == NULL) return physical_sec - 1;
    for (int i = 0; i < g->trans_len; i++) {
        if (g->trans[i] == physical_sec) return i;
    }
    return -1;
}
