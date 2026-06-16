/* fif_image.c — raw .dsk/.hdd disk-image backend (IMG drive type).
 *
 * Ported from fifDirSrv 0.2.0  fdc/disk/fif/image.py (ImageDisk).
 * LOCAL USE ONLY (see README.md).
 */

#include "fif_image.h"

#include <stdio.h>
#include <string.h>

/* Linear byte offset of a (track, 1-based sector) within the image. */
static long sector_pos(const fif_geom_t *g, int trk, int sec) {
    return ((long)trk * g->sectors + sec - 1) * FIF_SEC_SZ;
}

int fif_image_open(fif_drive_t *d, int read_only) {
    if (d->img_fd) { fclose(d->img_fd); d->img_fd = NULL; }
    d->img_fd = fopen(d->path, read_only ? "rb" : "r+b");
    return d->img_fd ? 0 : -1;
}

void fif_image_close(fif_drive_t *d) {
    if (d->img_fd) { fclose(d->img_fd); d->img_fd = NULL; }
}

fif_result_t fif_image_read_sector(fif_drive_t *d, int trk, int sec,
                                   uint8_t out[FIF_SEC_SZ]) {
    if (!d->img_fd) return FIF_H91_INOPERABLE;
    if (fseek(d->img_fd, sector_pos(d->geom, trk, sec), SEEK_SET) != 0)
        return FIF_H91_INOPERABLE;
    size_t n = fread(out, 1, FIF_SEC_SZ, d->img_fd);
    if (n < (size_t)FIF_SEC_SZ)
        memset(out + n, 0x00, (size_t)FIF_SEC_SZ - n);  /* pad short EOF read */
    return FIF_OK;
}

fif_result_t fif_image_write_sector(fif_drive_t *d, int trk, int sec,
                                    const uint8_t data[FIF_SEC_SZ]) {
    if (!d->img_fd || !data) return FIF_H91_INOPERABLE;
    if (fseek(d->img_fd, sector_pos(d->geom, trk, sec), SEEK_SET) != 0)
        return FIF_H91_INOPERABLE;
    if (fwrite(data, 1, FIF_SEC_SZ, d->img_fd) != (size_t)FIF_SEC_SZ)
        return FIF_H91_INOPERABLE;
    fflush(d->img_fd);
    return FIF_OK;
}

int fif_image_format_new(const char *path, const fif_geom_t *geom) {
    /* Refuse to overwrite (image.py opens 'xb'). */
    FILE *probe = fopen(path, "rb");
    if (probe) { fclose(probe); return -1; }

    FILE *f = fopen(path, "wb");
    if (!f) return -1;

    uint8_t buf[FIF_SEC_SZ];
    memset(buf, FIF_DEL_BYTE, sizeof buf);

    long total_sectors = (long)geom->sectors * geom->tracks;
    int rc = 0;
    for (long i = 0; i < total_sectors; i++) {
        if (fwrite(buf, 1, FIF_SEC_SZ, f) != (size_t)FIF_SEC_SZ) { rc = -1; break; }
    }
    fclose(f);
    return rc;
}
