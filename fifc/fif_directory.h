/* fif_directory.h — CP/M directory build/parse + filename helpers.
 *
 * Ported from fifDirSrv 0.2.0  fdc/disk/filesystem/directory.py.
 * LOCAL USE ONLY (see README.md).
 */

#ifndef FIFC_FIF_DIRECTORY_H
#define FIFC_FIF_DIRECTORY_H

#include <stdint.h>

#include "fif_const.h"
#include "fif_geom.h"
#include "fif_disk.h"   /* fif_dir_t */

/* Max host filename length we handle (before 8.3 mangling). */
#define FIF_HOST_NAME 256

/* Format 11 raw bytes (8-char name + 3-char ext) as "FILENAME.EXT" into
 * out (>= FIF_NAME_LEN). High bits are masked off. When strip != 0, trailing
 * spaces are removed from the name and extension (the on-disk/display form);
 * strip == 0 keeps the padding (the dict-key form used by parse_dir). */
void fif_format_filename(const uint8_t *buf11, int strip, char *out);

/* Strip spaces from a "FILENAME.EXT" string into a clean host filename
 * (e.g. "FOO     .BAS" -> "FOO.BAS"). out must hold >= FIF_NAME_LEN. */
void fif_strip_filename(const char *name, char *out);

/* Parse a directory extent's 16-byte allocation map at buf+offset. Fills
 * blocks_out[] (8 entries in blk_mode, else 16) and *blkcount (non-zero
 * count). Returns the number of block entries written (8 or 16). */
int fif_parse_blocks(const uint8_t *buf, int offset, int blk_mode,
                     uint16_t blocks_out[16], int *blkcount);

/* Parse raw directory bytes into the in-memory model (parse_dir): one merged
 * entry per (user, filename), blocks/recs accumulated, block-pointer lists
 * concatenated in directory order. DEL/SENTINEL/out-of-range users skipped. */
void fif_parse_dir(const uint8_t *dir_data, int dir_len, int blk_mode,
                   fif_dir_t *out);

/* build_directory result. */
typedef enum {
    FIF_BUILD_OK        =  0,
    FIF_BUILD_DISK_FULL = -1,   /* ran out of allocation blocks   */
    FIF_BUILD_DIR_FULL  = -2,   /* ran out of directory extents   */
    FIF_BUILD_IO        = -3,   /* could not scan the tree        */
} fif_build_result_t;

/* Scan an unpacked directory tree under `root` (numbered user subdirs 0..15
 * + optional $BOOT) and synthesize CP/M directory bytes. dirdata_out must
 * hold EXT_SZ*geom->dirsize bytes; on success *dirbytes_out is set to that
 * length and *boot_out to whether $BOOT is present. write_sentinel != 0
 * stamps the watcher sentinel extent in the last slot (embedded build passes
 * 0 — no watcher). Long/illegal host filenames are mangled to 8.3 and the
 * host file is RENAMED to match (shorten). */
fif_build_result_t fif_build_directory(const char *root, const fif_geom_t *geom,
                                       int write_sentinel, uint32_t sentinel,
                                       uint8_t *dirdata_out, int *dirbytes_out,
                                       int *boot_out);

/* Where fif_build_directory reports a host file it had to leave out (two
 * host names that map to one CP/M name). NULL (the default) prints to
 * stderr; cpmemu points it at its background log. */
extern void (*fif_warn_hook)(const char *msg);

/* 8.3 name mangling (shorten). Computes the CP/M 8.3 short name for a host
 * filename: uppercases, blanks illegal chars, and adds a "~N" tail on
 * overlong names, avoiding collisions with the other entries in `names`
 * (nnames host names in the same user dir; `name` itself must be one of
 * them). Writes the short name to out (>= FIF_NAME_LEN) and returns 1; on
 * success the matching `names` entry is replaced with the short name (so
 * later files see it taken), mirroring the reference. Returns 0 if no
 * unique short name is available (too many "~N" collisions). */
int fif_shorten(const char *name, char names[][FIF_HOST_NAME],
                int nnames, char *out);

#endif /* FIFC_FIF_DIRECTORY_H */
