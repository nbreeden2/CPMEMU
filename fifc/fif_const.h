/* fif_const.h — FIF disk constants and result codes.
 *
 * Ported from fifDirSrv 0.2.0  fdc/disk/constants.py.
 * LOCAL USE ONLY — derived from David McNaughton's proprietary fifDirSrv
 * with permission; not for redistribution. See README.md.
 */

#ifndef FIFC_FIF_CONST_H
#define FIFC_FIF_CONST_H

/* ---- byte-level constants -------------------------------------------- */
#define FIF_DEL_BYTE      0xE5  /* deleted dir entry / empty-sector fill     */
#define FIF_EOF_BYTE      0x1A  /* CP/M text EOF; pads a short file's sector */
#define FIF_EXT_SZ        32    /* directory extent size (bytes)             */
#define FIF_SEC_SZ        128   /* sector size (bytes)                       */
#define FIF_SENTINEL_BYTE 0xA1  /* synthetic dir-extent marker for the host  */
                                /* watcher. The embedded build never WRITES  */
                                /* it, but parse_dir must still SKIP it.     */

/* ---- DiskCmd: command nibble (high nibble of DD byte 0) -------------- */
typedef enum {
    FIF_CMD_WRITE  = 1,
    FIF_CMD_READ   = 2,
    FIF_CMD_FORMAT = 3,
    FIF_CMD_VERIFY = 4,
} fif_diskcmd_t;

/* ---- SectorType: classification of a served sector (logging/events) -- */
typedef enum {
    FIF_ST_BOOT,    /* 'B'  boot tracks                                    */
    FIF_ST_DIR,     /* 'D'  directory area                                 */
    FIF_ST_DATA,    /* 'E'  data block owned by no file (empty)            */
    FIF_ST_BUFFER,  /* '#'  buffered pending write (dirfs)                 */
    FIF_ST_USER,    /* a user-number hex 0..F — dirfs data owned by a file */
} fif_sectype_t;

/* ---- SectorMode (logging) -------------------------------------------- */
typedef enum {
    FIF_SM_READ,    /* 'R' */
    FIF_SM_WRITE,   /* 'W' */
    FIF_SM_LOCAL,   /* '?' */
} fif_secmode_t;

/* ---- FifResult: FIF disk-controller result codes --------------------- *
 * From the original IMSAI FIF firmware (z80pack imsai-fif.c).
 * MSB = error class, LSB = error number.  Values are the on-wire result
 * byte the CP/M BIOS reads back, so they MUST match the reference. */
typedef enum {
    FIF_OK                 = 0x01,  /* success                              */
    FIF_IGNORED            = 0x00,  /* LOCAL drive — emulator-specific      */

    /* Class 1 — command-string errors (0xCn) */
    FIF_C1_RESULT_NOT_INIT = 0xC1,  /* result byte not pre-zeroed           */
    FIF_C2_NO_DRIVE        = 0xC2,  /* no drive selected (unit 0)           */
    FIF_C3_MULTI_DRIVE     = 0xC3,  /* >1 drive-select bit set              */
    FIF_C4_BAD_CMD         = 0xC4,  /* illegal command number               */
    FIF_C5_BAD_TRACK       = 0xC5,  /* illegal track address                */
    FIF_C6_BAD_SECTOR      = 0xC6,  /* illegal sector address               */
    FIF_C7_BAD_BUFFER      = 0xC7,  /* illegal buffer address               */
    FIF_C8_BAD_FORMAT      = 0xC8,  /* illegal byte-3 format                */

    /* Class 2 — operator-recoverable errors (0xAn) */
    FIF_A1_NOT_READY       = 0xA1,  /* selected drive not ready             */
    FIF_A2_HW_WPROT        = 0xA2,  /* hardware write-protected             */
    FIF_A3_SW_WPROT        = 0xA3,  /* software write-protected             */
    FIF_A4_SEC_LEN         = 0xA4,  /* sector-length mismatch               */

    /* Class 3 — hardware failures (0x9n) */
    FIF_H91_INOPERABLE     = 0x91,  /* drive not operable                   */
    FIF_H92_TRACK_ERR      = 0x92,  /* track address error                  */
    FIF_H93_SYNC_ERR       = 0x93,  /* data sync error                      */
    FIF_H98_FMT_FAIL       = 0x98,  /* format operation failed              */
} fif_result_t;

#endif /* FIFC_FIF_CONST_H */
