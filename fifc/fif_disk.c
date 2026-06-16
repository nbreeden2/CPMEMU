/* fif_disk.c — FIF disk core: drive map + command dispatch.
 *
 * Ported from fifDirSrv 0.2.0  fdc/disk/fif/drive.py (DriveMap).
 * LOCAL USE ONLY (see README.md).
 *
 * F0 (this revision): the drive map sets up the 5 fixed units (A,B,C,D,I)
 * as LOCAL/unmounted, and fif_execute_command() implements the full command
 * VALIDATION + dispatch structure from drive.py.execute_command. With no
 * disks mounted every unit is LOCAL, so every command correctly returns
 * IGNORED — exactly as the reference does for an unmapped drive. The IMG and
 * DIR read/write paths are stubs until F1/F3..F5 land.
 */

#include "fif_disk.h"
#include "fif_image.h"
#include "fif_dirfs.h"

#include <string.h>
#include <stdlib.h>

/* Fixed drive-letter -> unit mapping and per-unit geometry (drive.py
 * DISK_TO_UNIT + DPH). A/B/C/D are 8" floppies; I is the hard disk. */
static const struct { char drive; int unit; const fif_geom_t *geom; }
FIF_FIXED[FIF_NUM_DRIVES] = {
    { 'A', 1,  &FIF_GEOM_DSK },
    { 'B', 2,  &FIF_GEOM_DSK },
    { 'C', 4,  &FIF_GEOM_DSK },
    { 'D', 8,  &FIF_GEOM_DSK },
    { 'I', 15, &FIF_GEOM_HDD },
};

void fif_drivemap_init(fif_drivemap_t *dm) {
    memset(dm, 0, sizeof *dm);
    for (int i = 0; i < FIF_NUM_DRIVES; i++) {
        fif_drive_t *d = &dm->drives[i];
        d->drive           = FIF_FIXED[i].drive;
        d->unit            = FIF_FIXED[i].unit;
        d->geom            = FIF_FIXED[i].geom;
        d->type            = FIF_DT_LOCAL;   /* unmounted until a mount API */
        d->write_protected = 0;
        d->img_fd          = NULL;
        d->path[0]         = '\0';
    }
}

void fif_drive_unmount(fif_drive_t *d) {
    if (d->img_fd) { fclose(d->img_fd); d->img_fd = NULL; }
    free(d->buffer);
    d->buffer = NULL;
    d->nbuffer = 0;
    d->cap_buffer = 0;
    d->type    = FIF_DT_LOCAL;
    d->path[0] = '\0';
    d->write_protected = 0;
}

void fif_drivemap_close(fif_drivemap_t *dm) {
    for (int i = 0; i < FIF_NUM_DRIVES; i++)
        fif_drive_unmount(&dm->drives[i]);
}

fif_result_t fif_mount_image(fif_drivemap_t *dm, int unit,
                             const char *path, int write_protected) {
    fif_drive_t *d = fif_drivemap_unit(dm, unit);
    if (d == NULL) return (unit == 0) ? FIF_C2_NO_DRIVE : FIF_C3_MULTI_DRIVE;

    fif_drive_unmount(d);
    strncpy(d->path, path, sizeof d->path - 1);
    d->path[sizeof d->path - 1] = '\0';
    d->write_protected = write_protected ? 1 : 0;

    if (fif_image_open(d, d->write_protected) != 0) {
        d->path[0] = '\0';
        return FIF_A1_NOT_READY;
    }
    d->type = FIF_DT_IMG;
    return FIF_OK;
}

fif_result_t fif_mount_dir(fif_drivemap_t *dm, int unit,
                           const char *root, int write_protected) {
    fif_drive_t *d = fif_drivemap_unit(dm, unit);
    if (d == NULL) return (unit == 0) ? FIF_C2_NO_DRIVE : FIF_C3_MULTI_DRIVE;

    fif_drive_unmount(d);
    strncpy(d->path, root, sizeof d->path - 1);
    d->path[sizeof d->path - 1] = '\0';
    d->write_protected = write_protected ? 1 : 0;

    fif_result_t r = fif_dirfs_load(d);
    if (r != FIF_OK) { d->path[0] = '\0'; return r; }
    d->type = FIF_DT_DIR;
    return FIF_OK;
}

fif_drive_t *fif_drivemap_unit(fif_drivemap_t *dm, int unit) {
    for (int i = 0; i < FIF_NUM_DRIVES; i++) {
        if (dm->drives[i].unit == unit) return &dm->drives[i];
    }
    return NULL;
}

/* ---- backend read/write dispatch ------------------------------------- *
 * Returns the FIF result. On a successful READ, copies the 128-byte sector
 * into resp[] and sets *resp_len = FIF_SEC_SZ. F0 has no live backends, so
 * the IMG/DIR arms are stubs (reachable only once mounting lands). */
static fif_result_t do_read(fif_drive_t *d, int trk, int sec,
                            uint8_t resp[FIF_SEC_SZ], int *resp_len) {
    switch (d->type) {
    case FIF_DT_IMG: {
        fif_result_t r = fif_image_read_sector(d, trk, sec, resp);
        if (r == FIF_OK && resp_len) *resp_len = FIF_SEC_SZ;
        return r;
    }
    case FIF_DT_DIR: {
        fif_result_t r = fif_dirfs_read_sector(d, trk, sec, resp);
        if (r == FIF_OK && resp_len) *resp_len = FIF_SEC_SZ;
        return r;
    }
    default:
        return FIF_H91_INOPERABLE;
    }
}

static fif_result_t do_write(fif_drive_t *d, int trk, int sec,
                             const uint8_t *data) {
    switch (d->type) {
    case FIF_DT_IMG:
        return fif_image_write_sector(d, trk, sec, data);
    case FIF_DT_DIR:
        return fif_dirfs_write_sector(d, trk, sec, data);
    default:
        return FIF_H91_INOPERABLE;
    }
}

fif_result_t fif_execute_command(fif_drivemap_t *dm,
                                 const fif_command_t *cmd,
                                 uint8_t resp[FIF_SEC_SZ],
                                 int *resp_len,
                                 int *out_unit) {
    if (resp_len)  *resp_len = 0;
    if (out_unit)  *out_unit = cmd->unit;

    fif_drive_t *d = fif_drivemap_unit(dm, cmd->unit);
    if (d == NULL) {
        /* Unit 0 = no drive selected; any other invalid value = more than
         * one drive-select bit set (e.g. 3 = bits 0+1). */
        return (cmd->unit == 0) ? FIF_C2_NO_DRIVE : FIF_C3_MULTI_DRIVE;
    }

    /* An unmounted (LOCAL) drive ignores the command — emulator-specific. */
    if (d->type == FIF_DT_LOCAL) {
        return FIF_IGNORED;
    }

    const fif_geom_t *g = d->geom;
    if (cmd->track >= g->tracks)                 return FIF_C5_BAD_TRACK;
    if (cmd->sector < 1 || cmd->sector > g->sectors) return FIF_C6_BAD_SECTOR;

    if (cmd->cmd == FIF_CMD_WRITE && d->write_protected)
        return FIF_A2_HW_WPROT;

    /* (timing model intentionally omitted in the embedded build) */

    if (cmd->cmd == FIF_CMD_WRITE) {
        return do_write(d, cmd->track, cmd->sector, cmd->data);
    } else if (cmd->cmd == FIF_CMD_READ) {
        return do_read(d, cmd->track, cmd->sector, resp, resp_len);
    }
    return FIF_C4_BAD_CMD;
}

const char *fif_result_name(fif_result_t r) {
    switch (r) {
    case FIF_OK:                 return "OK";
    case FIF_IGNORED:            return "IGNORED";
    case FIF_C1_RESULT_NOT_INIT: return "C1_RESULT_NOT_INIT";
    case FIF_C2_NO_DRIVE:        return "C2_NO_DRIVE";
    case FIF_C3_MULTI_DRIVE:     return "C3_MULTI_DRIVE";
    case FIF_C4_BAD_CMD:         return "C4_BAD_CMD";
    case FIF_C5_BAD_TRACK:       return "C5_BAD_TRACK";
    case FIF_C6_BAD_SECTOR:      return "C6_BAD_SECTOR";
    case FIF_C7_BAD_BUFFER:      return "C7_BAD_BUFFER";
    case FIF_C8_BAD_FORMAT:      return "C8_BAD_FORMAT";
    case FIF_A1_NOT_READY:       return "A1_NOT_READY";
    case FIF_A2_HW_WPROT:        return "A2_HW_WPROT";
    case FIF_A3_SW_WPROT:        return "A3_SW_WPROT";
    case FIF_A4_SEC_LEN:         return "A4_SEC_LEN";
    case FIF_H91_INOPERABLE:     return "H91_INOPERABLE";
    case FIF_H92_TRACK_ERR:      return "H92_TRACK_ERR";
    case FIF_H93_SYNC_ERR:       return "H93_SYNC_ERR";
    case FIF_H98_FMT_FAIL:       return "H98_FMT_FAIL";
    }
    return "??";
}
