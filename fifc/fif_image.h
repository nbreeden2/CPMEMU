/* fif_image.h — raw .dsk/.hdd disk-image backend (IMG drive type).
 *
 * Ported from fifDirSrv 0.2.0  fdc/disk/fif/image.py (ImageDisk).
 * LOCAL USE ONLY (see README.md).
 *
 * IMG sector I/O is a straight LINEAR mapping into the image file:
 *     byte_pos = (trk * sectors + sec - 1) * 128
 * It is NOT sector-skew translated — the on-disk image is already stored in
 * physical order and the BIOS requests physical sectors. (The skew table
 * matters only for the DIR/dirfs backend and for sector classification.)
 */

#ifndef FIFC_FIF_IMAGE_H
#define FIFC_FIF_IMAGE_H

#include <stdint.h>

#include "fif_const.h"
#include "fif_geom.h"
#include "fif_disk.h"   /* fif_drive_t */

/* Open d->path into d->img_fd ("r+b", or "rb" when read_only). Any prior
 * handle on the drive is closed first. Returns 0 on success, -1 on failure. */
int  fif_image_open(fif_drive_t *d, int read_only);
void fif_image_close(fif_drive_t *d);

/* Linear sector read/write. read fills out[128] (zero-padded if the image is
 * short at EOF — a correctly sized image never is). Returns FIF_OK, or
 * FIF_H91_INOPERABLE on no-open-file / seek / I/O error. */
fif_result_t fif_image_read_sector (fif_drive_t *d, int trk, int sec,
                                     uint8_t out[FIF_SEC_SZ]);
fif_result_t fif_image_write_sector(fif_drive_t *d, int trk, int sec,
                                     const uint8_t data[FIF_SEC_SZ]);

/* Create a new empty image filled with 0xE5 (DEL_BYTE), sized
 * sectors*tracks*128. Refuses to overwrite an existing file (image.py 'xb').
 * Returns 0 on success, -1 if the file exists or on I/O error. */
int fif_image_format_new(const char *path, const fif_geom_t *geom);

#endif /* FIFC_FIF_IMAGE_H */
