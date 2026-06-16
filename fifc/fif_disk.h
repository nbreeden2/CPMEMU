/* fif_disk.h — FIF disk core public API: drive map, command dispatch,
 * and the in-memory directory model.
 *
 * Ported from fifDirSrv 0.2.0  fdc/disk/fif/drive.py (+ dirfs.py model).
 * LOCAL USE ONLY (see README.md).
 *
 * The single seam the rest of the system uses is fif_execute_command():
 * cpmemu's fif.c assembles a 7-byte DD from CP/M RAM, fills a fif_command_t,
 * and calls this instead of framing it over TCP (Path A). The standalone
 * server (Path B) does the same after base64+CRC decoding.
 */

#ifndef FIFC_FIF_DISK_H
#define FIFC_FIF_DISK_H

#include <stdint.h>
#include <stdio.h>

#include "fif_const.h"
#include "fif_geom.h"

/* ---- a parsed disk command (one DD) ---------------------------------- */
typedef struct {
    int            unit;      /* drive-select bits: 1,2,4,8,15 (0 = none)   */
    int            cmd;       /* fif_diskcmd_t, or a raw int if unrecognized*/
    int            track;
    int            sector;    /* 1-based wire sector                        */
    int            dma_addr;  /* CP/M DMA address (informational here)      */
    const uint8_t *data;      /* 128 bytes for WRITE, else NULL             */
    int            data_len;  /* 128 for WRITE, else 0                      */
} fif_command_t;

/* ---- in-memory directory model (mirrors parse_dir's dir[16]) --------- *
 * One merged entry per (user, filename): all extents of a file accumulate
 * into a single entry whose `data` is the concatenation of their block
 * pointers (zeros included, exactly like the Python list) in directory
 * order. Sized for the worst-case geometry (HDD). */
#define FIF_NAME_LEN       13                 /* "FILENAME.EXT" + NUL        */
#define FIF_MAX_DIRENT     1024               /* max distinct files (dirsize)*/
#define FIF_MAX_BLOCKPTRS  (1024 * 16)        /* dirsize * ptrs-per-extent   */
#define FIF_MAX_DIRBYTES   (FIF_EXT_SZ * FIF_MAX_DIRENT)  /* raw dir image   */

typedef struct {
    uint8_t user;                 /* 0..15                                  */
    char    name[FIF_NAME_LEN];   /* "FILENAME.EXT" (spaces kept, like key) */
    int     blocks;               /* count of non-zero block pointers       */
    int     recs;                 /* sum of rc bytes across extents          */
    int     data_off;             /* start index into fif_dir_t.blockptrs   */
    int     data_len;             /* number of block pointers (zeros incl.) */
} fif_direntry_t;

typedef struct {
    fif_direntry_t ent[FIF_MAX_DIRENT];
    int            nent;
    uint16_t       blockptrs[FIF_MAX_BLOCKPTRS];
    int            nblockptrs;
} fif_dir_t;

/* ---- pending write (dirfs buffer) ------------------------------------ *
 * A data sector written to a block no file owns yet. Held until the
 * directory extent that allocates the block arrives, then flushed to the
 * owning host file (dirfs.py self.buffer). blk is set to -1 once consumed. */
typedef struct {
    int     lsec;                 /* logical linear sector */
    int     blk;                  /* block number, or -1 once flushed */
    uint8_t data[FIF_SEC_SZ];
} fif_pending_t;

/* ---- a mounted drive ------------------------------------------------- */
typedef enum { FIF_DT_LOCAL, FIF_DT_IMG, FIF_DT_DIR } fif_drivetype_t;

typedef struct {
    int               unit;            /* 1,2,4,8,15                        */
    char              drive;           /* 'A','B','C','D','I'               */
    fif_drivetype_t   type;
    const fif_geom_t *geom;
    int               write_protected;
    char              path[260];       /* image path (IMG) or dir root (DIR)*/

    /* IMG backend */
    FILE             *img_fd;          /* open handle (F1)                  */

    /* DIR backend (F3..F5) */
    int               boot;            /* $BOOT present                     */
    uint8_t           dirdata[FIF_MAX_DIRBYTES];  /* raw synthetic directory*/
    int               dirbytes;        /* valid length of dirdata           */
    fif_dir_t         dir;             /* parsed directory                  */

    /* DIR write buffer (F5): grows on demand, freed at unmount. */
    fif_pending_t    *buffer;
    int               nbuffer;
    int               cap_buffer;
} fif_drive_t;

/* ---- the drive map (A,B,C,D,I) --------------------------------------- */
#define FIF_NUM_DRIVES 5

typedef struct {
    fif_drive_t drives[FIF_NUM_DRIVES];   /* always 5: A,B,C,D,I            */
} fif_drivemap_t;

/* ---- lifecycle ------------------------------------------------------- *
 * F0: fif_drivemap_init() sets up the 5 fixed units as LOCAL (unmounted).
 * Later phases add mounting (.dsk/.hdd image or .unpacked dir). The caller
 * owns the fif_drivemap_t storage (it is large — heap-allocate it). */
void fif_drivemap_init(fif_drivemap_t *dm);
void fif_drivemap_close(fif_drivemap_t *dm);

/* Find a drive by unit-select bits (1,2,4,8,15). NULL if not a valid unit. */
fif_drive_t *fif_drivemap_unit(fif_drivemap_t *dm, int unit);

/* ---- mounting -------------------------------------------------------- *
 * Mount a raw .dsk/.hdd image on a unit, using that unit's fixed geometry
 * (A-D = floppy, I = hard disk). Opens read/write, or read-only when
 * write_protected. Returns FIF_OK, FIF_C2/C3 for a bad unit, or
 * FIF_A1_NOT_READY if the image can't be opened. (Mounting a .unpacked
 * directory is added in F3.) */
fif_result_t fif_mount_image(fif_drivemap_t *dm, int unit,
                             const char *path, int write_protected);

/* Mount an unpacked directory tree (.unpacked: numbered user subdirs 0..15
 * + optional $BOOT) on a unit, using that unit's fixed geometry. Builds the
 * synthetic CP/M directory at mount time. Returns FIF_OK, FIF_C2/C3 for a
 * bad unit, or FIF_A1_NOT_READY if the tree won't fit / can't be scanned. */
fif_result_t fif_mount_dir(fif_drivemap_t *dm, int unit,
                           const char *root, int write_protected);

/* Detach any backend on a drive, returning it to LOCAL/unmounted. */
void fif_drive_unmount(fif_drive_t *d);

/* ---- the command seam ------------------------------------------------ *
 * Execute one DD. On a READ that produced data, up to FIF_SEC_SZ bytes are
 * written to resp[] and *resp_len is set to that length; otherwise
 * *resp_len is 0. *out_unit echoes the command's unit. Returns the FIF
 * result byte the BIOS reads back. */
fif_result_t fif_execute_command(fif_drivemap_t *dm,
                                 const fif_command_t *cmd,
                                 uint8_t resp[FIF_SEC_SZ],
                                 int *resp_len,
                                 int *out_unit);

/* Human-readable result name (for logging / the F2 harness). */
const char *fif_result_name(fif_result_t r);

#endif /* FIFC_FIF_DISK_H */
