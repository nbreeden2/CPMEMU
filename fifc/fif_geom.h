/* fif_geom.h — CP/M disk geometry + sector-skew translation.
 *
 * Ported from fifDirSrv 0.2.0  fdc/disk/geometry.py.
 * LOCAL USE ONLY (see README.md).
 */

#ifndef FIFC_FIF_GEOM_H
#define FIFC_FIF_GEOM_H

/* A disk geometry. `trans` is the 1-based sector-skew table (length
 * `trans_len`, == `sectors`) or NULL for an identity (no-skew) mapping.
 * rpm/step_time feed the optional timing model (dropped in the embedded
 * build, kept here so the struct matches the reference 1:1). */
typedef struct {
    int        sectors;     /* sectors per track                          */
    int        blksize;     /* CP/M allocation block size (bytes)         */
    int        dirsize;     /* number of directory extents                */
    int        disksize;    /* number of allocation blocks (data area)    */
    int        offset;      /* reserved/boot tracks before the directory  */
    int        tracks;      /* total tracks                               */
    const int *trans;       /* skew table (1-based), or NULL = identity   */
    int        trans_len;   /* length of trans (0 when trans == NULL)     */
    int        rpm;         /* spindle speed (timing model only)          */
    double     step_time;   /* seconds per track step (timing model only) */
} fif_geom_t;

/* The two reference geometries (from geometry.py). */
extern const fif_geom_t FIF_GEOM_DSK;   /* 8" SSSD floppy: .dsk           */
extern const fif_geom_t FIF_GEOM_HDD;   /* hard disk image: .hdd          */

/* Select a geometry by file extension (".dsk" / ".hdd", case-insensitive).
 * Returns NULL for an unknown extension. */
const fif_geom_t *fif_geom_for_ext(const char *ext);

/* ---- derived properties (geometry.py @property) ---------------------- */

/* True when the directory uses 16-bit block pointers (disksize > 255). */
int fif_geom_blk_mode(const fif_geom_t *g);

/* Extent mask: logical extents per physical directory entry, minus 1. */
int fif_geom_exm(const fif_geom_t *g);

/* Maximum records (128-byte sectors) per physical directory entry. */
int fif_geom_records_per_extent(const fif_geom_t *g);

/* logical sector -> physical sector (0-based result), applying skew. */
int fif_geom_translate_sector(const fif_geom_t *g, int logical_sec);

/* physical (1-based wire) sector -> logical sector index. Returns the
 * index into the skew table, or physical_sec-1 when there is no table.
 * Returns -1 if a skewed sector value isn't found (shouldn't happen for
 * a valid wire sector). */
int fif_geom_reverse_translate(const fif_geom_t *g, int physical_sec);

#endif /* FIFC_FIF_GEOM_H */
