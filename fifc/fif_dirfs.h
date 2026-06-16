/* fif_dirfs.h — directory-as-live-disk backend (DIR drive type).
 *
 * Ported from fifDirSrv 0.2.0  fdc/disk/filesystem/dirfs.py (DirDisk).
 * LOCAL USE ONLY (see README.md).
 *
 * F4 implements the READ path: boot tracks ($BOOT), the synthesized
 * directory sectors, and file data blocks mapped back to host files.
 * The host file-watcher and its threading are intentionally NOT ported
 * (the embedded build copies files in before running and never reloads).
 * F5 adds the write path.
 */

#ifndef FIFC_FIF_DIRFS_H
#define FIFC_FIF_DIRFS_H

#include <stdint.h>

#include "fif_const.h"
#include "fif_disk.h"   /* fif_drive_t */

/* (Re)build the in-memory directory for a DIR drive from its host tree at
 * d->path: runs build_directory into d->dirdata (+ d->boot, d->dirbytes) and
 * parse_dir into d->dir. Returns FIF_OK, or FIF_A1_NOT_READY if the tree
 * won't fit the geometry / can't be scanned. */
fif_result_t fif_dirfs_load(fif_drive_t *d);

/* Read one sector of a DIR drive into out[128]. Always FIF_OK except on a
 * genuinely missing host file for an allocated block (FIF_H91_INOPERABLE);
 * unallocated blocks read back as 0xE5, short files pad with 0x1A (EOF). */
fif_result_t fif_dirfs_read_sector(fif_drive_t *d, int trk, int sec,
                                   uint8_t out[FIF_SEC_SZ]);

/* Write one sector to a DIR drive (F5). Boot sectors go to $BOOT; directory
 * sectors are diffed extent-by-extent and reverse-mapped to host file
 * create/delete/rename/extend operations; data sectors for an already-owned
 * block are written straight to the owning file; data sectors for a not-yet-
 * allocated block are buffered until the directory extent that allocates the
 * block arrives. Returns FIF_OK, or FIF_H91_INOPERABLE on a host I/O error. */
fif_result_t fif_dirfs_write_sector(fif_drive_t *d, int trk, int sec,
                                    const uint8_t *data);

#endif /* FIFC_FIF_DIRFS_H */
